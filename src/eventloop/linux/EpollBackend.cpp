// Linux epoll + eventfd EventLoop 백엔드 (src/eventloop/linux/EpollBackend.cpp).
#include "eventloop/common/EventLoopBackend.hpp"

#include <cerrno>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <array>
#include <atomic>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE::detail {

namespace {

uint32_t toEpollEvents(EventMask mask) noexcept {
    uint32_t ev = EPOLLERR | EPOLLHUP;
    if (hasEventMask(mask, EventMask::Readable)) {
        ev |= EPOLLIN;
    }
    if (hasEventMask(mask, EventMask::Writable)) {
        ev |= EPOLLOUT;
    }
    return ev;
}

EventMask fromEpollEvents(uint32_t ev) noexcept {
    EventMask mask = EventMask::None;
    if ((ev & EPOLLIN) != 0) {
        mask = mask | EventMask::Readable;
    }
    if ((ev & EPOLLOUT) != 0) {
        mask = mask | EventMask::Writable;
    }
    if ((ev & EPOLLERR) != 0) {
        mask = mask | EventMask::Error;
    }
    if ((ev & (EPOLLHUP | EPOLLRDHUP)) != 0) {
        mask = mask | EventMask::HangUp;
    }
    return mask;
}

class EpollBackend final : public IEventLoopBackend {
public:
    static NetworkResult<std::unique_ptr<IEventLoopBackend>> create() {
        const int epfd = ::epoll_create1(EPOLL_CLOEXEC);
        if (epfd < 0) {
            return makeNetworkError(NetworkErrorCode::SystemError, "epoll_create1 failed", {}, errno);
        }
        const int wakefd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if (wakefd < 0) {
            const int err = errno;
            ::close(epfd);
            return makeNetworkError(NetworkErrorCode::SystemError, "eventfd failed", {}, err);
        }
        epoll_event ev{};
        ev.events = EPOLLIN;
        ev.data.fd = wakefd;
        if (::epoll_ctl(epfd, EPOLL_CTL_ADD, wakefd, &ev) != 0) {
            const int err = errno;
            ::close(wakefd);
            ::close(epfd);
            return makeNetworkError(NetworkErrorCode::SystemError, "epoll_ctl(eventfd) failed", {}, err);
        }
        return std::unique_ptr<IEventLoopBackend>(new EpollBackend(epfd, wakefd));
    }

    ~EpollBackend() override {
        if (m_wakeFd >= 0) {
            ::close(m_wakeFd);
        }
        if (m_epFd >= 0) {
            ::close(m_epFd);
        }
    }

    std::string_view name() const noexcept override { return "epoll"; }
    EventLoopBackendKind kind() const noexcept override { return EventLoopBackendKind::Epoll; }

    NetworkStatus add(NativeSocket socket, EventMask interest) override {
        epoll_event ev{};
        ev.events = toEpollEvents(interest);
        ev.data.fd = static_cast<int>(socket);
        if (::epoll_ctl(m_epFd, EPOLL_CTL_ADD, static_cast<int>(socket), &ev) != 0) {
            return makeNetworkError(NetworkErrorCode::SystemError, "epoll_ctl(ADD) failed", {}, errno);
        }
        return {};
    }

    NetworkStatus update(NativeSocket socket, EventMask interest) override {
        epoll_event ev{};
        ev.events = toEpollEvents(interest);
        ev.data.fd = static_cast<int>(socket);
        if (::epoll_ctl(m_epFd, EPOLL_CTL_MOD, static_cast<int>(socket), &ev) != 0) {
            return makeNetworkError(NetworkErrorCode::SystemError, "epoll_ctl(MOD) failed", {}, errno);
        }
        return {};
    }

    NetworkStatus remove(NativeSocket socket) override {
        if (::epoll_ctl(m_epFd, EPOLL_CTL_DEL, static_cast<int>(socket), nullptr) != 0) {
            if (errno != ENOENT && errno != EBADF) {
                return makeNetworkError(NetworkErrorCode::SystemError, "epoll_ctl(DEL) failed", {}, errno);
            }
        }
        return {};
    }

    NetworkResult<usize> wait(std::chrono::milliseconds timeout, std::vector<ReadyEvent>& out) override {
        std::array<epoll_event, 64> events{};
        const int waitMs = timeout.count() < 0 ? -1 : static_cast<int>(timeout.count());
        const int n = ::epoll_wait(m_epFd, events.data(), static_cast<int>(events.size()), waitMs);
        if (n < 0) {
            if (errno == EINTR) {
                return usize{0};
            }
            return makeNetworkError(NetworkErrorCode::SystemError, "epoll_wait failed", {}, errno);
        }
        usize emitted = 0;
        for (int i = 0; i < n; ++i) {
            const int fd = events[static_cast<usize>(i)].data.fd;
            if (fd == m_wakeFd) {
                uint64_t val = 0;
                while (::read(m_wakeFd, &val, sizeof(val)) > 0) {}
                m_wakePending.store(false, std::memory_order_release);
                continue;
            }
            out.push_back(ReadyEvent{static_cast<NativeSocket>(fd),
                                     fromEpollEvents(events[static_cast<usize>(i)].events)});
            ++emitted;
        }
        return emitted;
    }

    void wakeUp() override {
        if (m_wakePending.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        const uint64_t one = 1;
        // 실패는 eventfd 카운터가 가득 찬 경우뿐이고, 그때는 이미 깨울 신호가 있다 (GCC 는 (void) 로 warn_unused_result 를 끄지 못한다)
        [[maybe_unused]] const auto written = ::write(m_wakeFd, &one, sizeof(one));
    }

private:
    EpollBackend(int epFd, int wakeFd) noexcept : m_epFd(epFd), m_wakeFd(wakeFd) {}

    int m_epFd = -1;
    int m_wakeFd = -1;
    std::atomic<bool> m_wakePending{false};
};

} // namespace

NetworkResult<std::unique_ptr<IEventLoopBackend>> createEpollBackend() {
    return EpollBackend::create();
}

} // namespace nexoryta::detail
