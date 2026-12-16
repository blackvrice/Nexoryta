// Socket 모듈 — Windows (Winsock2) 구현.
#include "socket/SocketPlatform.hpp"

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12) // <mstcpip.h> — Genesyra EnetTransport.cpp 와 같은 정의
#endif

#include <vector>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE::detail {

namespace {

// 프로세스에 한 번 WSAStartup, 정적 소멸 때 WSACleanup
struct WinsockRuntime {
    int startupError = 0;
    WinsockRuntime() {
        WSADATA data{};
        startupError = ::WSAStartup(MAKEWORD(2, 2), &data);
    }
    ~WinsockRuntime() {
        if (startupError == 0) {
            ::WSACleanup();
        }
    }
    WinsockRuntime(const WinsockRuntime&) = delete;
    WinsockRuntime& operator=(const WinsockRuntime&) = delete;
};

} // namespace

NetworkStatus ensureSocketRuntime() {
    static WinsockRuntime runtime;
    if (runtime.startupError != 0) {
        return makeNetworkError(NetworkErrorCode::NotInitialized, "WSAStartup failed", {}, runtime.startupError);
    }
    return {};
}

int lastSocketError() noexcept {
    return ::WSAGetLastError();
}

NetworkErrorCode mapSocketError(int code) noexcept {
    switch (code) {
    case 0: return NetworkErrorCode::None;
    case WSAEWOULDBLOCK: return NetworkErrorCode::WouldBlock;
    case WSAEINPROGRESS:
    case WSAEALREADY: return NetworkErrorCode::InProgress;
    case WSAEINTR: return NetworkErrorCode::Interrupted;
    case WSAECONNREFUSED: return NetworkErrorCode::ConnectionRefused;
    case WSAECONNRESET: return NetworkErrorCode::ConnectionReset;
    case WSAECONNABORTED: return NetworkErrorCode::ConnectionAborted;
    case WSAESHUTDOWN:
    case WSAEDISCON: return NetworkErrorCode::ConnectionClosed;
    case WSAENOTCONN: return NetworkErrorCode::NotConnected;
    case WSAEISCONN: return NetworkErrorCode::AlreadyConnected;
    case WSAETIMEDOUT: return NetworkErrorCode::Timeout;
    case WSAEADDRINUSE: return NetworkErrorCode::AddressInUse;
    case WSAEADDRNOTAVAIL: return NetworkErrorCode::AddressNotAvailable;
    case WSAEAFNOSUPPORT:
    case WSAEPFNOSUPPORT: return NetworkErrorCode::AddressFamilyNotSupported;
    case WSAEHOSTUNREACH:
    case WSAEHOSTDOWN: return NetworkErrorCode::HostUnreachable;
    case WSAENETUNREACH: return NetworkErrorCode::NetworkUnreachable;
    case WSAENETDOWN:
    case WSAENETRESET: return NetworkErrorCode::NetworkDown;
    case WSAEMSGSIZE: return NetworkErrorCode::MessageTooLarge;
    case WSAEACCES: return NetworkErrorCode::PermissionDenied;
    case WSAEINVAL:
    case WSAEFAULT:
    case WSAEDESTADDRREQ: return NetworkErrorCode::InvalidArgument;
    case WSAENOTSOCK:
    case WSAEBADF: return NetworkErrorCode::InvalidState;
    case WSAEPROTONOSUPPORT:
    case WSAESOCKTNOSUPPORT:
    case WSAEOPNOTSUPP:
    case WSAENOPROTOOPT:
    case WSAEPROTOTYPE: return NetworkErrorCode::Unsupported;
    case WSAENOBUFS:
    case WSAEMFILE: return NetworkErrorCode::ResourceLimitExceeded;
    case WSA_NOT_ENOUGH_MEMORY: return NetworkErrorCode::OutOfMemory;
    case WSANOTINITIALISED:
    case WSASYSNOTREADY:
    case WSAVERNOTSUPPORTED: return NetworkErrorCode::NotInitialized;
    case WSA_OPERATION_ABORTED:
    case WSAECANCELLED: return NetworkErrorCode::Cancelled;
    case WSAHOST_NOT_FOUND:
    case WSATRY_AGAIN:
    case WSANO_RECOVERY:
    case WSANO_DATA: return NetworkErrorCode::AddressResolutionFailed;
    default: return NetworkErrorCode::SystemError;
    }
}

bool isWouldBlockError(int code) noexcept {
    return code == WSAEWOULDBLOCK;
}
bool isInProgressError(int code) noexcept {
    return code == WSAEINPROGRESS || code == WSAEALREADY;
}
bool isMessageSizeError(int code) noexcept {
    return code == WSAEMSGSIZE;
}
bool isInterruptedError(int code) noexcept {
    return code == WSAEINTR;
}

int closeNative(NativeSocket s) noexcept {
    return ::closesocket(toHandle(s));
}

NetworkStatus setNativeNonBlocking(NativeSocket s, bool enable) {
    u_long mode = enable ? 1 : 0;
    if (::ioctlsocket(toHandle(s), FIONBIO, &mode) != 0) {
        return socketError("ioctlsocket(FIONBIO)", lastSocketError());
    }
    return {};
}

void configureNewSocket(NativeSocket s) noexcept {
    // 자식 프로세스가 소켓을 물려받지 않게 (POSIX 의 close-on-exec 와 같은 뜻)
    (void)::SetHandleInformation(reinterpret_cast<HANDLE>(toHandle(s)), HANDLE_FLAG_INHERIT, 0);
}

int sendFlags() noexcept {
    return 0;
}

NetworkResult<ReceiveFromResult> receiveFromNative(Socket& socket, std::span<std::byte> buffer, bool timeoutConfigured) {
    sockaddr_storage ss{};
    int len = static_cast<int>(sizeof(ss));
    const int n = ::recvfrom(toHandle(socket.native()), reinterpret_cast<char*>(buffer.data()),
                             static_cast<int>(buffer.size()), 0, reinterpret_cast<sockaddr*>(&ss), &len);
    ReceiveFromResult r;
    if (n == SOCKET_ERROR) {
        const int code = lastSocketError();
        if (code != WSAEMSGSIZE) {
            return ioError("receiveFrom", code, timeoutConfigured);
        }
        // Windows: 잘린 데이터그램 — buffer 는 가득 찼고 나머지는 버려졌다
        r.bytes = buffer.size();
        r.truncated = true;
    } else {
        r.bytes = static_cast<usize>(n);
    }
    auto from = fromSockaddr(ss, len);
    if (!from) {
        return std::unexpected(from.error());
    }
    r.from = *from;
    return r;
}

NetworkResult<usize> sendBuffersNative(Socket& socket, std::span<const std::span<const std::byte>> buffers,
                                       bool timeoutConfigured) {
    std::vector<WSABUF> wsabufs;
    wsabufs.reserve(buffers.size());
    for (const auto& b : buffers) {
        if (!b.empty()) {
            wsabufs.push_back(WSABUF{static_cast<ULONG>(b.size()),
                                     const_cast<CHAR*>(reinterpret_cast<const CHAR*>(b.data()))});
        }
    }
    if (wsabufs.empty()) {
        return usize{0};
    }
    DWORD sent = 0;
    if (::WSASend(toHandle(socket.native()), wsabufs.data(), static_cast<DWORD>(wsabufs.size()), &sent, 0, nullptr,
                  nullptr) == SOCKET_ERROR) {
        return ioError("WSASend", lastSocketError(), timeoutConfigured);
    }
    return static_cast<usize>(sent);
}

NetworkResult<usize> receiveBuffersNative(Socket& socket, std::span<const std::span<std::byte>> buffers,
                                          bool timeoutConfigured) {
    std::vector<WSABUF> wsabufs;
    wsabufs.reserve(buffers.size());
    for (const auto& b : buffers) {
        if (!b.empty()) {
            wsabufs.push_back(WSABUF{static_cast<ULONG>(b.size()), reinterpret_cast<CHAR*>(b.data())});
        }
    }
    if (wsabufs.empty()) {
        return usize{0};
    }
    DWORD received = 0;
    DWORD flags = 0;
    if (::WSARecv(toHandle(socket.native()), wsabufs.data(), static_cast<DWORD>(wsabufs.size()), &received, &flags,
                  nullptr, nullptr) == SOCKET_ERROR) {
        return ioError("WSARecv", lastSocketError(), timeoutConfigured);
    }
    return static_cast<usize>(received);
}

NetworkStatus setTimeoutOption(NativeSocket s, int option, std::chrono::milliseconds timeout) {
    if (timeout.count() < 0 || timeout.count() > 0x7FFFFFFF) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "timeout must be 0..2^31-1 ms");
    }
    const DWORD ms = static_cast<DWORD>(timeout.count());
    if (::setsockopt(toHandle(s), SOL_SOCKET, option, reinterpret_cast<const char*>(&ms), sizeof(ms)) != 0) {
        return socketError(option == SO_RCVTIMEO ? "SO_RCVTIMEO" : "SO_SNDTIMEO", lastSocketError());
    }
    return {};
}

NetworkStatus setUdpConnReset(NativeSocket s, bool ignore) {
    BOOL report = ignore ? FALSE : TRUE;
    DWORD returned = 0;
    if (::WSAIoctl(toHandle(s), SIO_UDP_CONNRESET, &report, sizeof(report), nullptr, 0, &returned, nullptr, nullptr) != 0) {
        return socketError("WSAIoctl(SIO_UDP_CONNRESET)", lastSocketError());
    }
    return {};
}

NetworkStatus setExclusiveAddr(NativeSocket s, bool enable) {
    const int v = enable ? 1 : 0;
    if (::setsockopt(toHandle(s), SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&v), sizeof(v)) != 0) {
        return socketError("SO_EXCLUSIVEADDRUSE", lastSocketError());
    }
    return {};
}

NetworkResult<usize> pollNative(std::span<PollEntry> entries, int timeoutMs) {
    std::vector<WSAPOLLFD> fds(entries.size());
    for (usize i = 0; i < entries.size(); ++i) {
        fds[i].fd = toHandle(entries[i].socket);
        SHORT ev = 0;
        if (hasEvent(entries[i].requested, PollEvents::Readable)) {
            ev = static_cast<SHORT>(ev | POLLRDNORM);
        }
        if (hasEvent(entries[i].requested, PollEvents::Writable)) {
            ev = static_cast<SHORT>(ev | POLLWRNORM);
        }
        fds[i].events = ev;
    }
    const int n = ::WSAPoll(fds.data(), static_cast<ULONG>(fds.size()), timeoutMs);
    if (n == SOCKET_ERROR) {
        return socketError("WSAPoll", lastSocketError());
    }
    for (usize i = 0; i < entries.size(); ++i) {
        PollEvents r = PollEvents::None;
        const SHORT re = fds[i].revents;
        if (re & (POLLRDNORM | POLLRDBAND)) {
            r = r | PollEvents::Readable;
        }
        if (re & POLLWRNORM) {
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
