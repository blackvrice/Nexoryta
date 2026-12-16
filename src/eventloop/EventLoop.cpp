#include <nexoryta/eventloop/EventLoop.hpp>

#include "eventloop/common/EventLoopBackend.hpp"

#include <axiontela/profiling/Profiler.hpp>
#include <axiontela/threading/ConcurrentQueue.hpp>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <queue>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

struct EventLoop::Impl {
    struct TimerEntry {
        NetworkTimestamp fireAt;
        u64 id = 0;
        TimerCallback callback;

        bool operator>(const TimerEntry& other) const noexcept {
            if (fireAt != other.fireAt) {
                return fireAt > other.fireAt;
            }
            return id > other.id;
        }
    };

    EventLoopOptions options;
    std::unique_ptr<detail::IEventLoopBackend> backend;
    std::atomic<bool> running{false};
    std::atomic<bool> stopRequested{false};
    std::atomic<std::thread::id> loopThreadId{};

    // 소켓 콜백 표 (루프 스레드 전용)
    std::unordered_map<NativeSocket, SocketCallback> socketCallbacks;
    std::vector<detail::ReadyEvent> readyBuffer;

    // 스레드 안전 작업 큐 (Axiontela MpscQueue)
    axiontela::threading::MpscQueue<Task> postedTasks;

    // 타이머 (스레드 안전 — cancelTimer / scheduleAfter 를 다른 스레드에서도 부를 수 있음)
    mutable std::mutex timerMutex;
    std::priority_queue<TimerEntry, std::vector<TimerEntry>, std::greater<TimerEntry>> timers;
    std::unordered_set<u64> cancelledTimers;
    u64 nextTimerId = 1;

    mutable std::mutex statsMutex;
    EventLoopStats stats{};

    Impl(EventLoopOptions opt, std::unique_ptr<detail::IEventLoopBackend> b)
        : options(opt), backend(std::move(b)) {
        readyBuffer.reserve(options.maxEventsPerTick);
    }

    std::chrono::milliseconds computeWaitTimeout(std::chrono::milliseconds requestedMax) {
        std::scoped_lock lock(timerMutex);
        // 취소된 상단 타이머 정리
        while (!timers.empty() && cancelledTimers.contains(timers.top().id)) {
            cancelledTimers.erase(timers.top().id);
            timers.pop();
        }
        if (timers.empty()) {
            return requestedMax;
        }
        const NetworkTimestamp now = networkNow();
        const i64 diffUs = timers.top().fireAt.microseconds - now.microseconds;
        if (diffUs <= 0) {
            return std::chrono::milliseconds{0};
        }
        const auto timerMs = std::chrono::milliseconds{(diffUs + 999) / 1000};
        if (requestedMax.count() < 0) {
            return timerMs;
        }
        return std::min(requestedMax, timerMs);
    }

    usize processTimers() {
        std::vector<TimerCallback> due;
        const NetworkTimestamp now = networkNow();
        {
            std::scoped_lock lock(timerMutex);
            while (!timers.empty()) {
                const auto& top = timers.top();
                if (cancelledTimers.contains(top.id)) {
                    cancelledTimers.erase(top.id);
                    timers.pop();
                    continue;
                }
                if (top.fireAt.microseconds > now.microseconds) {
                    break;
                }
                due.push_back(std::move(const_cast<TimerEntry&>(top).callback));
                timers.pop();
            }
        }
        for (auto& cb : due) {
            if (cb) {
                cb();
            }
        }
        if (!due.empty()) {
            std::scoped_lock lock(statsMutex);
            stats.timersFired += due.size();
        }
        return due.size();
    }

    usize processPostedTasks() {
        usize count = 0;
        // 무한 루프 방지: 한 틱에 게시된 작업이 계속 자기 자신을 post 해도 유한 개수로 끊는다
        const usize limit = std::max<usize>(options.maxEventsPerTick * 4, 1024);
        while (count < limit) {
            auto task = postedTasks.tryPop();
            if (!task) {
                break;
            }
            if (*task) {
                (*task)();
            }
            ++count;
        }
        if (count > 0) {
            std::scoped_lock lock(statsMutex);
            stats.tasksExecuted += count;
        }
        return count;
    }
};

EventLoop::EventLoop(std::unique_ptr<Impl> impl) noexcept : m_impl(std::move(impl)) {}

EventLoop::~EventLoop() {
    stop();
}

NetworkResult<std::unique_ptr<EventLoop>> EventLoop::create(EventLoopOptions options) {
    std::unique_ptr<detail::IEventLoopBackend> backend;
    EventLoopBackendKind chosen = options.backend;
    if (chosen == EventLoopBackendKind::Auto) {
#if defined(_WIN32)
        chosen = EventLoopBackendKind::Iocp;
#elif defined(__linux__)
        chosen = EventLoopBackendKind::Epoll;
#elif defined(__APPLE__)
        chosen = EventLoopBackendKind::Kqueue;
#else
        chosen = EventLoopBackendKind::Poll;
#endif
    }

    switch (chosen) {
    case EventLoopBackendKind::Poll: {
        auto r = detail::createPollBackend();
        if (!r) {
            return std::unexpected(r.error());
        }
        backend = std::move(*r);
        break;
    }
    case EventLoopBackendKind::Iocp:
#if defined(_WIN32)
    {
        auto r = detail::createIocpBackend();
        if (!r) {
            return std::unexpected(r.error());
        }
        backend = std::move(*r);
        break;
    }
#else
        return makeNetworkError(NetworkErrorCode::Unsupported, "IOCP backend is only available on Windows");
#endif
    case EventLoopBackendKind::Epoll:
#if defined(__linux__)
    {
        auto r = detail::createEpollBackend();
        if (!r) {
            return std::unexpected(r.error());
        }
        backend = std::move(*r);
        break;
    }
#else
        return makeNetworkError(NetworkErrorCode::Unsupported, "epoll backend is only available on Linux");
#endif
    case EventLoopBackendKind::Kqueue:
#if defined(__APPLE__)
    {
        auto r = detail::createKqueueBackend();
        if (!r) {
            return std::unexpected(r.error());
        }
        backend = std::move(*r);
        break;
    }
#else
        return makeNetworkError(NetworkErrorCode::Unsupported, "kqueue backend is only available on macOS/BSD");
#endif
    case EventLoopBackendKind::Auto:
        break;
    }

    auto impl = std::make_unique<Impl>(options, std::move(backend));
    return std::unique_ptr<EventLoop>(new EventLoop(std::move(impl)));
}

NetworkStatus EventLoop::registerSocket(NativeSocket socket, EventMask interest, SocketCallback callback) {
    if (socket == kInvalidNativeSocket) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "cannot register invalid socket");
    }
    if (auto ok = m_impl->backend->add(socket, interest); !ok) {
        return ok;
    }
    m_impl->socketCallbacks[socket] = std::move(callback);
    return {};
}

NetworkStatus EventLoop::updateSocket(NativeSocket socket, EventMask interest) {
    return m_impl->backend->update(socket, interest);
}

NetworkStatus EventLoop::unregisterSocket(NativeSocket socket) {
    m_impl->socketCallbacks.erase(socket);
    return m_impl->backend->remove(socket);
}

TimerId EventLoop::scheduleAfter(std::chrono::milliseconds delay, TimerCallback callback) {
    const auto now = networkNow();
    const i64 addUs = std::max<i64>(0, delay.count()) * 1000;
    return scheduleAt(NetworkTimestamp{now.microseconds + addUs}, std::move(callback));
}

TimerId EventLoop::scheduleAt(NetworkTimestamp when, TimerCallback callback) {
    u64 id = 0;
    {
        std::scoped_lock lock(m_impl->timerMutex);
        id = m_impl->nextTimerId++;
        m_impl->timers.push(Impl::TimerEntry{when, id, std::move(callback)});
    }
    wakeUp();
    return TimerId{id};
}

bool EventLoop::cancelTimer(TimerId id) {
    if (!id.isValid()) {
        return false;
    }
    std::scoped_lock lock(m_impl->timerMutex);
    m_impl->cancelledTimers.insert(id.value);
    return true;
}

void EventLoop::post(Task task) {
    if (!task) {
        return;
    }
    m_impl->postedTasks.push(std::move(task));
    wakeUp();
}

void EventLoop::dispatch(Task task) {
    if (!task) {
        return;
    }
    if (isInLoopThread()) {
        task();
    } else {
        post(std::move(task));
    }
}

void EventLoop::wakeUp() {
    {
        std::scoped_lock lock(m_impl->statsMutex);
        ++m_impl->stats.wakeUps;
    }
    m_impl->backend->wakeUp();
}

NetworkResult<usize> EventLoop::runOnce(std::chrono::milliseconds timeout) {
    const auto prevThread = m_impl->loopThreadId.exchange(std::this_thread::get_id(), std::memory_order_acq_rel);
    struct ThreadGuard {
        std::atomic<std::thread::id>& slot;
        std::thread::id prev;
        ~ThreadGuard() { slot.store(prev, std::memory_order_release); }
    } guard{m_impl->loopThreadId, prevThread};

    usize processed = 0;
    processed += m_impl->processPostedTasks();
    processed += m_impl->processTimers();

    std::chrono::milliseconds waitMs = timeout;
    if (processed > 0 || !m_impl->postedTasks.emptyApprox() || m_impl->stopRequested.load(std::memory_order_acquire)) {
        waitMs = std::chrono::milliseconds{0};
    } else {
        waitMs = m_impl->computeWaitTimeout(timeout);
    }

    m_impl->readyBuffer.clear();
    auto waitRes = m_impl->backend->wait(waitMs, m_impl->readyBuffer);
    if (!waitRes) {
        return std::unexpected(waitRes.error());
    }

    // 콜백 도중 unregisterSocket 이 호출될 수 있으므로 매번 맵에서 조회한다
    for (const auto& ev : m_impl->readyBuffer) {
        auto it = m_impl->socketCallbacks.find(ev.socket);
        if (it != m_impl->socketCallbacks.end() && it->second) {
            auto cb = it->second;
            cb(ev.socket, ev.events);
            ++processed;
        }
    }
    if (!m_impl->readyBuffer.empty()) {
        std::scoped_lock lock(m_impl->statsMutex);
        m_impl->stats.socketEventsDispatched += m_impl->readyBuffer.size();
    }

    processed += m_impl->processTimers();
    processed += m_impl->processPostedTasks();

    {
        std::scoped_lock lock(m_impl->statsMutex);
        ++m_impl->stats.ticks;
    }
    return processed;
}

void EventLoop::run() {
    m_impl->stopRequested.store(false, std::memory_order_release);
    m_impl->running.store(true, std::memory_order_release);
    m_impl->loopThreadId.store(std::this_thread::get_id(), std::memory_order_release);

    while (!m_impl->stopRequested.load(std::memory_order_acquire)) {
        auto res = runOnce(m_impl->options.maxPollInterval);
        if (!res) {
            break;
        }
    }

    m_impl->running.store(false, std::memory_order_release);
    m_impl->loopThreadId.store(std::thread::id{}, std::memory_order_release);
}

void EventLoop::stop() {
    m_impl->stopRequested.store(true, std::memory_order_release);
    if (m_impl->backend) {
        m_impl->backend->wakeUp();
    }
}

bool EventLoop::isRunning() const noexcept {
    return m_impl->running.load(std::memory_order_acquire);
}

bool EventLoop::isStopped() const noexcept {
    return m_impl->stopRequested.load(std::memory_order_acquire);
}

bool EventLoop::isInLoopThread() const noexcept {
    return m_impl->loopThreadId.load(std::memory_order_acquire) == std::this_thread::get_id();
}

std::string_view EventLoop::backendName() const noexcept {
    return m_impl->backend->name();
}

EventLoopBackendKind EventLoop::backendKind() const noexcept {
    return m_impl->backend->kind();
}

EventLoopStats EventLoop::stats() const noexcept {
    std::scoped_lock lock(m_impl->statsMutex);
    return m_impl->stats;
}

} // namespace nexoryta
