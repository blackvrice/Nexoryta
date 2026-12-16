// Socket 모듈 — Linux · macOS (POSIX/BSD 소켓) 구현.
#include "socket/SocketPlatform.hpp"

#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/time.h>
#include <unistd.h>

#include <vector>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE::detail {

NetworkStatus ensureSocketRuntime() {
    return {};
}

int lastSocketError() noexcept {
    return errno;
}

NetworkErrorCode mapSocketError(int code) noexcept {
    switch (code) {
    case 0: return NetworkErrorCode::None;
#if EAGAIN != EWOULDBLOCK
    case EAGAIN:
#endif
    case EWOULDBLOCK: return NetworkErrorCode::WouldBlock;
    case EINPROGRESS:
    case EALREADY: return NetworkErrorCode::InProgress;
    case EINTR: return NetworkErrorCode::Interrupted;
    case ECONNREFUSED: return NetworkErrorCode::ConnectionRefused;
    case ECONNRESET: return NetworkErrorCode::ConnectionReset;
    case ECONNABORTED: return NetworkErrorCode::ConnectionAborted;
    case EPIPE:
    case ESHUTDOWN: return NetworkErrorCode::ConnectionClosed;
    case ENOTCONN: return NetworkErrorCode::NotConnected;
    case EISCONN: return NetworkErrorCode::AlreadyConnected;
    case ETIMEDOUT: return NetworkErrorCode::Timeout;
    case EADDRINUSE: return NetworkErrorCode::AddressInUse;
    case EADDRNOTAVAIL: return NetworkErrorCode::AddressNotAvailable;
    case EAFNOSUPPORT:
    case EPFNOSUPPORT: return NetworkErrorCode::AddressFamilyNotSupported;
    case EHOSTUNREACH:
    case EHOSTDOWN: return NetworkErrorCode::HostUnreachable;
    case ENETUNREACH: return NetworkErrorCode::NetworkUnreachable;
    case ENETDOWN:
    case ENETRESET: return NetworkErrorCode::NetworkDown;
    case EMSGSIZE: return NetworkErrorCode::MessageTooLarge;
    case EACCES:
    case EPERM: return NetworkErrorCode::PermissionDenied;
    case EINVAL:
    case EFAULT:
    case EDESTADDRREQ: return NetworkErrorCode::InvalidArgument;
    case ENOTSOCK:
    case EBADF: return NetworkErrorCode::InvalidState;
    case EPROTONOSUPPORT:
    case ESOCKTNOSUPPORT:
    case EOPNOTSUPP:
    case ENOPROTOOPT:
    case EPROTOTYPE: return NetworkErrorCode::Unsupported;
    case ENOBUFS:
    case EMFILE:
    case ENFILE: return NetworkErrorCode::ResourceLimitExceeded;
    case ENOMEM: return NetworkErrorCode::OutOfMemory;
    case ECANCELED: return NetworkErrorCode::Cancelled;
    default: return NetworkErrorCode::SystemError;
    }
}

bool isWouldBlockError(int code) noexcept {
    return code == EAGAIN || code == EWOULDBLOCK;
}
bool isInProgressError(int code) noexcept {
    return code == EINPROGRESS || code == EALREADY;
}
bool isMessageSizeError(int code) noexcept {
    return code == EMSGSIZE;
}
bool isInterruptedError(int code) noexcept {
    return code == EINTR;
}

int closeNative(NativeSocket s) noexcept {
    return ::close(toHandle(s));
}

NetworkStatus setNativeNonBlocking(NativeSocket s, bool enable) {
    const int fd = toHandle(s);
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return socketError("fcntl(F_GETFL)", lastSocketError());
    }
    const int next = enable ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
    if (::fcntl(fd, F_SETFL, next) != 0) {
        return socketError("fcntl(F_SETFL)", lastSocketError());
    }
    return {};
}

void configureNewSocket(NativeSocket s) noexcept {
    const int fd = toHandle(s);
    const int fdFlags = ::fcntl(fd, F_GETFD, 0);
    if (fdFlags >= 0) {
        (void)::fcntl(fd, F_SETFD, fdFlags | FD_CLOEXEC);
    }
#if defined(SO_NOSIGPIPE)
    // macOS: MSG_NOSIGNAL 이 없다 — 끊긴 소켓에 써도 SIGPIPE 로 프로세스가 죽지 않게
    const int one = 1;
    (void)::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
}

int sendFlags() noexcept {
#if defined(MSG_NOSIGNAL)
    return MSG_NOSIGNAL;
#else
    return 0;
#endif
}

NetworkResult<ReceiveFromResult> receiveFromNative(Socket& socket, std::span<std::byte> buffer, bool timeoutConfigured) {
    sockaddr_storage ss{};
    iovec iov{};
    iov.iov_base = buffer.data();
    iov.iov_len = buffer.size();
    msghdr msg{};
    msg.msg_name = &ss;
    msg.msg_namelen = sizeof(ss);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    const ssize_t n = ::recvmsg(toHandle(socket.native()), &msg, 0);
    if (n < 0) {
        return ioError("receiveFrom", lastSocketError(), timeoutConfigured);
    }
    ReceiveFromResult r;
    r.bytes = static_cast<usize>(n);
    r.truncated = (msg.msg_flags & MSG_TRUNC) != 0;
    auto from = fromSockaddr(ss, msg.msg_namelen);
    if (!from) {
        return std::unexpected(from.error());
    }
    r.from = *from;
    return r;
}

NetworkResult<usize> sendBuffersNative(Socket& socket, std::span<const std::span<const std::byte>> buffers,
                                       bool timeoutConfigured) {
    std::vector<iovec> iovs;
    iovs.reserve(buffers.size());
    for (const auto& b : buffers) {
        if (!b.empty()) {
            iovs.push_back(iovec{const_cast<std::byte*>(b.data()), b.size()});
        }
    }
    if (iovs.empty()) {
        return usize{0};
    }
    msghdr msg{};
    msg.msg_iov = iovs.data();
    msg.msg_iovlen = static_cast<decltype(msg.msg_iovlen)>(iovs.size());
    const ssize_t n = ::sendmsg(toHandle(socket.native()), &msg, sendFlags());
    if (n < 0) {
        return ioError("sendmsg", lastSocketError(), timeoutConfigured);
    }
    return static_cast<usize>(n);
}

NetworkResult<usize> receiveBuffersNative(Socket& socket, std::span<const std::span<std::byte>> buffers,
                                          bool timeoutConfigured) {
    std::vector<iovec> iovs;
    iovs.reserve(buffers.size());
    for (const auto& b : buffers) {
        if (!b.empty()) {
            iovs.push_back(iovec{b.data(), b.size()});
        }
    }
    if (iovs.empty()) {
        return usize{0};
    }
    msghdr msg{};
    msg.msg_iov = iovs.data();
    msg.msg_iovlen = static_cast<decltype(msg.msg_iovlen)>(iovs.size());
    const ssize_t n = ::recvmsg(toHandle(socket.native()), &msg, 0);
    if (n < 0) {
        return ioError("recvmsg", lastSocketError(), timeoutConfigured);
    }
    return static_cast<usize>(n);
}

NetworkStatus setTimeoutOption(NativeSocket s, int option, std::chrono::milliseconds timeout) {
    if (timeout.count() < 0) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "timeout must not be negative");
    }
    timeval tv{};
    tv.tv_sec = static_cast<decltype(tv.tv_sec)>(timeout.count() / 1000);
    tv.tv_usec = static_cast<decltype(tv.tv_usec)>((timeout.count() % 1000) * 1000);
    if (::setsockopt(toHandle(s), SOL_SOCKET, option, &tv, sizeof(tv)) != 0) {
        return socketError(option == SO_RCVTIMEO ? "SO_RCVTIMEO" : "SO_SNDTIMEO", lastSocketError());
    }
    return {};
}

NetworkStatus setUdpConnReset(NativeSocket, bool) {
    // 연결하지 않은 UDP 소켓은 ICMP port-unreachable 을 recvfrom 오류로 보고하지 않는다 — 바꿀 동작이 없다 (Socket.hpp)
    return {};
}

NetworkStatus setExclusiveAddr(NativeSocket, bool) {
    return makeNetworkError(NetworkErrorCode::Unsupported, "SO_EXCLUSIVEADDRUSE exists only on Windows");
}

NetworkResult<usize> pollNative(std::span<PollEntry> entries, int timeoutMs) {
    std::vector<pollfd> fds(entries.size());
    for (usize i = 0; i < entries.size(); ++i) {
        fds[i].fd = toHandle(entries[i].socket);
        short ev = 0;
        if (hasEvent(entries[i].requested, PollEvents::Readable)) {
            ev = static_cast<short>(ev | POLLIN);
        }
        if (hasEvent(entries[i].requested, PollEvents::Writable)) {
            ev = static_cast<short>(ev | POLLOUT);
        }
        fds[i].events = ev;
    }
    int n = 0;
    do {
        n = ::poll(fds.data(), static_cast<nfds_t>(fds.size()), timeoutMs);
    } while (n < 0 && errno == EINTR);
    if (n < 0) {
        return socketError("poll", lastSocketError());
    }
    for (usize i = 0; i < entries.size(); ++i) {
        PollEvents r = PollEvents::None;
        const short re = fds[i].revents;
        if (re & POLLIN) {
            r = r | PollEvents::Readable;
        }
        if (re & POLLOUT) {
            r = r | PollEvents::Writable;
        }
        if (re & (POLLERR | POLLNVAL)) {
            r = r | PollEvents::Error;
        }
        if (re & POLLHUP) {
            r = r | PollEvents::HangUp;
        }
        entries[i].returned = r;
    }
    return static_cast<usize>(n);
}

} // namespace nexoryta::detail
