#include <nexoryta/eventloop/EventLoopGroup.hpp>

#include <algorithm>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

EventLoopGroup::EventLoopGroup(std::vector<std::unique_ptr<EventLoop>> loops,
                               std::unique_ptr<axiontela::JobSystem> ownedCpuJobs,
                               axiontela::JobSystem* externalCpuJobs) noexcept
    : m_loops(std::move(loops)),
      m_ownedCpuJobs(std::move(ownedCpuJobs)),
      m_cpuJobs(externalCpuJobs ? externalCpuJobs : m_ownedCpuJobs.get()) {}

EventLoopGroup::~EventLoopGroup() {
    stop();
}

NetworkResult<std::unique_ptr<EventLoopGroup>> EventLoopGroup::create(EventLoopGroupOptions options) {
    u32 count = options.ioWorkerCount;
    if (count == 0) {
        count = std::max(1u, std::thread::hardware_concurrency());
    }
    count = std::clamp(count, 1u, 32u);

    std::vector<std::unique_ptr<EventLoop>> loops;
    loops.reserve(count);
    for (u32 i = 0; i < count; ++i) {
        auto loop = EventLoop::create(options.loopOptions);
        if (!loop) {
            return std::unexpected(loop.error());
        }
        loops.push_back(std::move(*loop));
    }

    std::unique_ptr<axiontela::JobSystem> ownedCpuJobs;
    if (options.externalCpuJobs == nullptr && options.cpuWorkerCount > 0) {
        ownedCpuJobs = std::make_unique<axiontela::JobSystem>(options.cpuWorkerCount);
    }

    return std::unique_ptr<EventLoopGroup>(
        new EventLoopGroup(std::move(loops), std::move(ownedCpuJobs), options.externalCpuJobs));
}

NetworkStatus EventLoopGroup::start() {
    if (m_running.exchange(true, std::memory_order_acq_rel)) {
        return makeNetworkError(NetworkErrorCode::InvalidState, "EventLoopGroup is already running");
    }
    m_threads.reserve(m_loops.size());
    for (auto& loop : m_loops) {
        m_threads.emplace_back([ptr = loop.get()] { ptr->run(); });
    }
    return {};
}

void EventLoopGroup::stop() {
    if (m_running.exchange(false, std::memory_order_acq_rel)) {
        for (auto& loop : m_loops) {
            loop->stop();
        }
        for (auto& t : m_threads) {
            if (t.joinable()) {
                t.join();
            }
        }
        m_threads.clear();
    }
    if (m_ownedCpuJobs) {
        m_ownedCpuJobs->shutdown();
    }
}

EventLoop& EventLoopGroup::nextLoop() noexcept {
    const u64 idx = m_rrIndex.fetch_add(1, std::memory_order_relaxed);
    return *m_loops[static_cast<usize>(idx % m_loops.size())];
}

EventLoop& EventLoopGroup::loopFor(ConnectionId id) noexcept {
    return *m_loops[static_cast<usize>(id.value % m_loops.size())];
}

void EventLoopGroup::dispatchCpuTask(std::function<void()> task, axiontela::TaskPriority priority) {
    if (!task) {
        return;
    }
    if (m_cpuJobs) {
        m_cpuJobs->submitDetached(std::move(task), priority);
    } else {
        task();
    }
}

} // namespace nexoryta
