// macOS / BSD kqueue EventLoop 백엔드 (src/eventloop/macos/KqueueBackend.cpp).
#include "eventloop/common/EventLoopBackend.hpp"

#include <cerrno>
#include <sys/event.h>
#include <sys/time.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <unordered_map>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE::detail {

namespace {

constexpr uintptr_t kKqueueWakeIdent = 1;

class KqueueBackend final : public IEventLoopBackend {
public:
    static NetworkResult<std::unique_ptr<IEventLoopBackend>> create() {
        const int kq = ::kqueue();
        if (kq < 0) {
            return makeNetworkError(NetworkErrorCode::SystemError, "kqueue failed", {}, errno);
        }
        struct kevent ev{};
        EV_SET(&ev, kKqueueWakeIdent, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, nullptr);
        if (::kevent(kq, &ev, 1, nullptr, 0, nullptr) < 0) {
            const int err = errno;
            ::close(kq);
            return makeNetworkError(NetworkErrorCode::SystemError, "kevent(EVFILT_USER) failed", {}, err);
        }
        return std::unique_ptr<IEventLoopBackend>(new KqueueBackend(kq));
    }

    ~KqueueBackend() override {
        if (m_kq >= 0) {
            ::close(m_kq);
        }
    }

    std::string_view name() const noexcept override { return "kqueue"; }
    EventLoopBackendKind kind() const noexcept override { return EventLoopBackendKind::Kqueue; }

    NetworkStatus add(NativeSocket socket, EventMask interest) override {
        return applyFilters(socket, EventMask::None, interest);
    }

    NetworkStatus update(NativeSocket socket, EventMask interest) override {
        const auto it = m_interests.find(socket);
        const EventMask prev = it == m_interests.end() ? EventMask::None : it->second;
        return applyFilters(socket, prev, interest);
    }

    NetworkStatus remove(NativeSocket socket) override {
        const auto it = m_interests.find(socket);
        if (it == m_interests.end()) {
            return {};
        }
        const EventMask prev = it->second;
        m_interests.erase(it);
        (void)applyFilters(socket, prev, EventMask::None, false);
        return {};
    }

    NetworkResult<usize> wait(std::chrono::milliseconds timeout, std::vector<ReadyEvent>& out) override {
        std::array<struct kevent, 64> events{};
        timespec ts{};
        timespec* tsPtr = nullptr;
        if (timeout.count() >= 0) {
            ts.tv_sec = static_cast<time_t>(timeout.count() / 1000);
            ts.tv_nsec = static_cast<long>((timeout.count() % 1000) * 1'000'000);
            tsPtr = &ts;
        }
        const int n = ::kevent(m_kq, nullptr, 0, events.data(), static_cast<int>(events.size()), tsPtr);
        if (n < 0) {
            if (errno == EINTR) {
                return usize{0};
            }
            return makeNetworkError(NetworkErrorCode::SystemError, "kevent wait failed", {}, errno);
        }
        usize emitted = 0;
        for (int i = 0; i < n; ++i) {
            const auto& e = events[static_cast<usize>(i)];
            if (e.filter == EVFILT_USER && e.ident == kKqueueWakeIdent) {
                m_wakePending.store(false, std::memory_order_release);
                continue;
            }
            EventMask mask = EventMask::None;
            if (e.filter == EVFILT_READ) {
                mask = mask | EventMask::Readable;
            } else if (e.filter == EVFILT_WRITE) {
                mask = mask | EventMask::Writable;
            }
            if ((e.flags & EV_EOF) != 0) {
                mask = mask | EventMask::HangUp;
            }
            if ((e.flags & EV_ERROR) != 0) {
                mask = mask | EventMask::Error;
            }
            out.push_back(ReadyEvent{static_cast<NativeSocket>(e.ident), mask});
            ++emitted;
        }
        return emitted;
    }

    void wakeUp() override {
        if (m_wakePending.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        struct kevent ev{};
        EV_SET(&ev, kKqueueWakeIdent, EVFILT_USER, 0, NOTE_TRIGGER, 0, nullptr);
        (void)::kevent(m_kq, &ev, 1, nullptr, 0, nullptr);
    }

private:
    explicit KqueueBackend(int kq) noexcept : m_kq(kq) {}

    NetworkStatus applyFilters(NativeSocket socket, EventMask prev, EventMask next, bool record = true) {
        std::array<struct kevent, 2> changes{};
        int count = 0;
        const bool hadRead = hasEventMask(prev, EventMask::Readable);
        const bool wantRead = hasEventMask(next, EventMask::Readable);
        if (wantRead && !hadRead) {
            EV_SET(&changes[static_cast<usize>(count++)], static_cast<uintptr_t>(socket), EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0, nullptr);
        } else if (!wantRead && hadRead) {
            EV_SET(&changes[static_cast<usize>(count++)], static_cast<uintptr_t>(socket), EVFILT_READ, EV_DELETE, 0, 0, nullptr);
        }
        const bool hadWrite = hasEventMask(prev, EventMask::Writable);
        const bool wantWrite = hasEventMask(next, EventMask::Writable);
        if (wantWrite && !hadWrite) {
            EV_SET(&changes[static_cast<usize>(count++)], static_cast<uintptr_t>(socket), EVFILT_WRITE, EV_ADD | EV_ENABLE, 0, 0, nullptr);
        } else if (!wantWrite && hadWrite) {
            EV_SET(&changes[static_cast<usize>(count++)], static_cast<uintptr_t>(socket), EVFILT_WRITE, EV_DELETE, 0, 0, nullptr);
        }
        if (count > 0 && ::kevent(m_kq, changes.data(), count, nullptr, 0, nullptr) < 0) {
            return makeNetworkError(NetworkErrorCode::SystemError, "kevent filter update failed", {}, errno);
        }
        if (record) {
            m_interests[socket] = next;
        }
        return {};
    }

    int m_kq = -1;
    std::atomic<bool> m_wakePending{false};
    std::unordered_map<NativeSocket, EventMask> m_interests;
};

} // namespace

NetworkResult<std::unique_ptr<IEventLoopBackend>> createKqueueBackend() {
    return KqueueBackend::create();
}

} // namespace nexoryta::detail
