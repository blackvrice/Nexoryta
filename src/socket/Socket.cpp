#include "socket/SocketPlatform.hpp"

#include <atomic>
#include <cstring>
#include <format>
#include <utility>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

namespace detail {

std::unexpected<NetworkError> socketError(std::string_view what, int code, std::string context) {
    const NetworkErrorCode mapped = mapSocketError(code);
    return makeNetworkError(mapped, std::format("{} failed", what), std::move(context), code);
}

std::unexpected<NetworkError> ioError(std::string_view what, int code, bool timeoutConfigured, std::string context) {
    if (isWouldBlockError(code) && timeoutConfigured) {
        return makeNetworkError(NetworkErrorCode::Timeout, std::format("{} timed out", what), std::move(context), code);
    }
    return socketError(what, code, std::move(context));
}

SockLen toSockaddr(const Endpoint& ep, sockaddr_storage& out) noexcept {
    std::memset(&out, 0, sizeof(out));
    if (ep.address.isV4()) {
        sockaddr_in sin{};
        sin.sin_family = AF_INET;
        sin.sin_port = htons(ep.port);
        std::memcpy(&sin.sin_addr, ep.address.v4().bytes().data(), 4);
        std::memcpy(&out, &sin, sizeof(sin));
        return static_cast<SockLen>(sizeof(sockaddr_in));
    }
    sockaddr_in6 sin6{};
    sin6.sin6_family = AF_INET6;
    sin6.sin6_port = htons(ep.port);
    std::memcpy(&sin6.sin6_addr, ep.address.v6().bytes().data(), 16);
    sin6.sin6_scope_id = ep.address.v6().scopeId();
    std::memcpy(&out, &sin6, sizeof(sin6));
    return static_cast<SockLen>(sizeof(sockaddr_in6));
}

NetworkResult<Endpoint> fromSockaddr(const sockaddr_storage& in, SockLen len) {
    if (in.ss_family == AF_INET && len >= static_cast<SockLen>(sizeof(sockaddr_in))) {
        sockaddr_in sin{};
        std::memcpy(&sin, &in, sizeof(sin));
        IPv4Address::Bytes b{};
        std::memcpy(b.data(), &sin.sin_addr, 4);
        return Endpoint{IPv4Address(b), ntohs(sin.sin_port)};
    }
    if (in.ss_family == AF_INET6 && len >= static_cast<SockLen>(sizeof(sockaddr_in6))) {
        sockaddr_in6 sin6{};
        std::memcpy(&sin6, &in, sizeof(sin6));
        IPv6Address::Bytes b{};
        std::memcpy(b.data(), &sin6.sin6_addr, 16);
        return Endpoint{IPv6Address(b, static_cast<u32>(sin6.sin6_scope_id)), ntohs(sin6.sin6_port)};
    }
    return makeNetworkError(NetworkErrorCode::AddressFamilyNotSupported, "unexpected socket address family",
                            std::to_string(static_cast<int>(in.ss_family)));
}

} // namespace detail

using namespace detail;

namespace {

int nativeFamily(AddressFamily f) noexcept {
    return f == AddressFamily::IPv6 ? AF_INET6 : AF_INET;
}

NetworkStatus requireOpen(const Socket& s, std::string_view op) {
    if (!s.isOpen()) {
        return makeNetworkError(NetworkErrorCode::InvalidState, std::format("{} on a closed socket", op));
    }
    return {};
}

NetworkStatus requireFamily(const Socket& s, const Endpoint& ep, std::string_view op) {
    if (ep.family() != s.family()) {
        return makeNetworkError(NetworkErrorCode::AddressFamilyNotSupported,
                                std::format("{}: endpoint family {} does not match socket family {}", op,
                                            addressFamilyName(ep.family()), addressFamilyName(s.family())),
                                ep.toString());
    }
    return {};
}

template <class T>
NetworkStatus setOpt(const Socket& s, int level, int name, const T& value, std::string_view what) {
    if (auto ok = requireOpen(s, what); !ok) {
        return ok;
    }
    if (::setsockopt(toHandle(s.native()), level, name, reinterpret_cast<const char*>(&value),
                     static_cast<SockLen>(sizeof(T))) != 0) {
        return socketError(what, lastSocketError());
    }
    return {};
}

NetworkStatus setBoolOpt(const Socket& s, int level, int name, bool enable, std::string_view what) {
    const int v = enable ? 1 : 0;
    return setOpt(s, level, name, v, what);
}

NetworkResult<usize> getIntOpt(const Socket& s, int level, int name, std::string_view what) {
    if (auto ok = requireOpen(s, what); !ok) {
        return std::unexpected(ok.error());
    }
    int v = 0;
    SockLen len = static_cast<SockLen>(sizeof(v));
    if (::getsockopt(toHandle(s.native()), level, name, reinterpret_cast<char*>(&v), &len) != 0) {
        return socketError(what, lastSocketError());
    }
    return static_cast<usize>(v < 0 ? 0 : v);
}

NetworkStatus requireType(const Socket& s, SocketType t, std::string_view what) {
    if (s.type() != t) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument,
                                std::format("{} applies only to {} sockets", what,
                                            t == SocketType::Stream ? "stream (TCP)" : "datagram (UDP)"));
    }
    return {};
}

} // namespace

Socket::Socket(NativeSocket handle, AddressFamily family, SocketType type) noexcept
    : m_handle(handle), m_family(family), m_type(type) {
    static std::atomic<u64> nextId{1};
    if (handle != kInvalidNativeSocket) {
        m_id = SocketId{nextId.fetch_add(1, std::memory_order_relaxed)};
    }
}

Socket::~Socket() {
    (void)close();
}

Socket::Socket(Socket&& other) noexcept
    : m_id(std::exchange(other.m_id, kInvalidSocket)), m_handle(std::exchange(other.m_handle, kInvalidNativeSocket)),
      m_family(other.m_family), m_type(other.m_type), m_nonBlocking(other.m_nonBlocking),
      m_hasReceiveTimeout(other.m_hasReceiveTimeout), m_hasSendTimeout(other.m_hasSendTimeout) {}

Socket& Socket::operator=(Socket&& other) noexcept {
    if (this != &other) {
        (void)close();
        m_id = std::exchange(other.m_id, kInvalidSocket);
        m_handle = std::exchange(other.m_handle, kInvalidNativeSocket);
        m_family = other.m_family;
        m_type = other.m_type;
        m_nonBlocking = other.m_nonBlocking;
        m_hasReceiveTimeout = other.m_hasReceiveTimeout;
        m_hasSendTimeout = other.m_hasSendTimeout;
    }
    return *this;
}

NetworkResult<Socket> Socket::open(AddressFamily family, SocketType type) {
    if (family != AddressFamily::IPv4 && family != AddressFamily::IPv6) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "socket family must be IPv4 or IPv6");
    }
    if (auto ok = ensureSocketRuntime(); !ok) {
        return std::unexpected(ok.error());
    }
    const int st = type == SocketType::Stream ? SOCK_STREAM : SOCK_DGRAM;
    const int proto = type == SocketType::Stream ? IPPROTO_TCP : IPPROTO_UDP;
    const NativeHandle h = ::socket(nativeFamily(family), st, proto);
#if defined(_WIN32)
    if (h == INVALID_SOCKET) {
#else
    if (h < 0) {
#endif
        return socketError("socket", lastSocketError(), std::string(addressFamilyName(family)));
    }
    configureNewSocket(fromHandle(h));
    return Socket(fromHandle(h), family, type);
}

Socket Socket::adopt(NativeSocket handle, AddressFamily family, SocketType type) noexcept {
    return Socket(handle, family, type);
}

NativeSocket Socket::release() noexcept {
    return std::exchange(m_handle, kInvalidNativeSocket);
}

NetworkStatus Socket::close() noexcept {
    if (!isOpen()) {
        return {};
    }
    const NativeSocket h = std::exchange(m_handle, kInvalidNativeSocket);
    if (closeNative(h) != 0) {
        const int code = lastSocketError();
        return makeNetworkError(mapSocketError(code), "close failed (handle released)", {}, code);
    }
    return {};
}

NetworkStatus Socket::bind(const Endpoint& local) {
    if (auto ok = requireOpen(*this, "bind"); !ok) {
        return ok;
    }
    if (auto ok = requireFamily(*this, local, "bind"); !ok) {
        return ok;
    }
    sockaddr_storage ss{};
    const SockLen len = toSockaddr(local, ss);
    if (::bind(toHandle(m_handle), reinterpret_cast<const sockaddr*>(&ss), len) != 0) {
        return socketError("bind", lastSocketError(), local.toString());
    }
    return {};
}

NetworkStatus Socket::listen(int backlog) {
    if (auto ok = requireOpen(*this, "listen"); !ok) {
        return ok;
    }
    if (auto ok = requireType(*this, SocketType::Stream, "listen"); !ok) {
        return ok;
    }
    if (::listen(toHandle(m_handle), backlog > 0 ? backlog : SOMAXCONN) != 0) {
        return socketError("listen", lastSocketError());
    }
    return {};
}

NetworkResult<AcceptResult> Socket::accept() {
    if (auto ok = requireOpen(*this, "accept"); !ok) {
        return std::unexpected(ok.error());
    }
    sockaddr_storage ss{};
    SockLen len = static_cast<SockLen>(sizeof(ss));
    const NativeHandle h = ::accept(toHandle(m_handle), reinterpret_cast<sockaddr*>(&ss), &len);
#if defined(_WIN32)
    if (h == INVALID_SOCKET) {
#else
    if (h < 0) {
#endif
        return ioError("accept", lastSocketError(), m_hasReceiveTimeout && !m_nonBlocking);
    }
    configureNewSocket(fromHandle(h));
    Socket accepted(fromHandle(h), m_family, m_type);
    auto remote = fromSockaddr(ss, len);
    if (!remote) {
        return std::unexpected(remote.error());
    }
    return AcceptResult{std::move(accepted), *remote};
}

NetworkStatus Socket::connect(const Endpoint& remote) {
    if (auto ok = requireOpen(*this, "connect"); !ok) {
        return ok;
    }
    if (auto ok = requireFamily(*this, remote, "connect"); !ok) {
        return ok;
    }
    sockaddr_storage ss{};
    const SockLen len = toSockaddr(remote, ss);
    if (::connect(toHandle(m_handle), reinterpret_cast<const sockaddr*>(&ss), len) != 0) {
        const int code = lastSocketError();
        if (m_nonBlocking && (isInProgressError(code) || isWouldBlockError(code))) {
            return makeNetworkError(NetworkErrorCode::InProgress, "connect in progress", remote.toString(), code);
        }
        return socketError("connect", code, remote.toString());
    }
    return {};
}

NetworkStatus Socket::shutdown(ShutdownMode mode) {
    if (auto ok = requireOpen(*this, "shutdown"); !ok) {
        return ok;
    }
#if defined(_WIN32)
    const int how = mode == ShutdownMode::Receive ? SD_RECEIVE : mode == ShutdownMode::Send ? SD_SEND : SD_BOTH;
#else
    const int how = mode == ShutdownMode::Receive ? SHUT_RD : mode == ShutdownMode::Send ? SHUT_WR : SHUT_RDWR;
#endif
    if (::shutdown(toHandle(m_handle), how) != 0) {
        return socketError("shutdown", lastSocketError());
    }
    return {};
}

NetworkResult<usize> Socket::send(std::span<const std::byte> data) {
    if (auto ok = requireOpen(*this, "send"); !ok) {
        return std::unexpected(ok.error());
    }
    const auto n = ::send(toHandle(m_handle), reinterpret_cast<const char*>(data.data()),
                          static_cast<IoSize>(data.size()), sendFlags());
    if (n < 0) {
        return ioError("send", lastSocketError(), m_hasSendTimeout && !m_nonBlocking);
    }
    return static_cast<usize>(n);
}

NetworkResult<usize> Socket::receive(std::span<std::byte> buffer) {
    if (auto ok = requireOpen(*this, "receive"); !ok) {
        return std::unexpected(ok.error());
    }
    const auto n = ::recv(toHandle(m_handle), reinterpret_cast<char*>(buffer.data()),
                          static_cast<IoSize>(buffer.size()), 0);
    if (n < 0) {
        const int code = lastSocketError();
        if (m_type == SocketType::Datagram && isMessageSizeError(code)) {
            return makeNetworkError(NetworkErrorCode::MessageTooLarge, "datagram larger than the buffer (truncated)",
                                    {}, code);
        }
        return ioError("receive", code, m_hasReceiveTimeout && !m_nonBlocking);
    }
    return static_cast<usize>(n);
}

NetworkResult<usize> Socket::sendBuffers(std::span<const std::span<const std::byte>> buffers) {
    if (auto ok = requireOpen(*this, "sendBuffers"); !ok) {
        return std::unexpected(ok.error());
    }
    if (buffers.empty()) {
        return usize{0};
    }
    return sendBuffersNative(*this, buffers, m_hasSendTimeout && !m_nonBlocking);
}

NetworkResult<usize> Socket::receiveBuffers(std::span<const std::span<std::byte>> buffers) {
    if (auto ok = requireOpen(*this, "receiveBuffers"); !ok) {
        return std::unexpected(ok.error());
    }
    if (buffers.empty()) {
        return usize{0};
    }
    return receiveBuffersNative(*this, buffers, m_hasReceiveTimeout && !m_nonBlocking);
}

NetworkResult<usize> Socket::sendTo(std::span<const std::byte> data, const Endpoint& to) {
    if (auto ok = requireOpen(*this, "sendTo"); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto ok = requireFamily(*this, to, "sendTo"); !ok) {
        return std::unexpected(ok.error());
    }
    sockaddr_storage ss{};
    const SockLen len = toSockaddr(to, ss);
    const auto n = ::sendto(toHandle(m_handle), reinterpret_cast<const char*>(data.data()),
                            static_cast<IoSize>(data.size()), sendFlags(), reinterpret_cast<const sockaddr*>(&ss), len);
    if (n < 0) {
        const int code = lastSocketError();
        if (isMessageSizeError(code)) {
            return makeNetworkError(NetworkErrorCode::MessageTooLarge, "datagram too large for the socket",
                                    to.toString(), code);
        }
        return ioError("sendTo", code, m_hasSendTimeout && !m_nonBlocking, to.toString());
    }
    return static_cast<usize>(n);
}

NetworkResult<ReceiveFromResult> Socket::receiveFrom(std::span<std::byte> buffer) {
    if (auto ok = requireOpen(*this, "receiveFrom"); !ok) {
        return std::unexpected(ok.error());
    }
    return receiveFromNative(*this, buffer, m_hasReceiveTimeout && !m_nonBlocking);
}

NetworkResult<Endpoint> Socket::localEndpoint() const {
    if (auto ok = requireOpen(*this, "localEndpoint"); !ok) {
        return std::unexpected(ok.error());
    }
    sockaddr_storage ss{};
    SockLen len = static_cast<SockLen>(sizeof(ss));
    if (::getsockname(toHandle(m_handle), reinterpret_cast<sockaddr*>(&ss), &len) != 0) {
        return socketError("getsockname", lastSocketError());
    }
    return fromSockaddr(ss, len);
}

NetworkResult<Endpoint> Socket::remoteEndpoint() const {
    if (auto ok = requireOpen(*this, "remoteEndpoint"); !ok) {
        return std::unexpected(ok.error());
    }
    sockaddr_storage ss{};
    SockLen len = static_cast<SockLen>(sizeof(ss));
    if (::getpeername(toHandle(m_handle), reinterpret_cast<sockaddr*>(&ss), &len) != 0) {
        return socketError("getpeername", lastSocketError());
    }
    return fromSockaddr(ss, len);
}

NetworkStatus Socket::setNonBlocking(bool enable) {
    if (auto ok = requireOpen(*this, "setNonBlocking"); !ok) {
        return ok;
    }
    if (auto ok = setNativeNonBlocking(m_handle, enable); !ok) {
        return ok;
    }
    m_nonBlocking = enable;
    return {};
}

NetworkStatus Socket::setReuseAddress(bool enable) {
    return setBoolOpt(*this, SOL_SOCKET, SO_REUSEADDR, enable, "SO_REUSEADDR");
}

NetworkStatus Socket::setExclusiveAddressUse(bool enable) {
    if (auto ok = requireOpen(*this, "SO_EXCLUSIVEADDRUSE"); !ok) {
        return ok;
    }
    return setExclusiveAddr(m_handle, enable);
}

NetworkStatus Socket::setNoDelay(bool enable) {
    if (auto ok = requireType(*this, SocketType::Stream, "TCP_NODELAY"); !ok) {
        return ok;
    }
    return setBoolOpt(*this, IPPROTO_TCP, TCP_NODELAY, enable, "TCP_NODELAY");
}

NetworkStatus Socket::setKeepAlive(bool enable) {
    if (auto ok = requireType(*this, SocketType::Stream, "SO_KEEPALIVE"); !ok) {
        return ok;
    }
    return setBoolOpt(*this, SOL_SOCKET, SO_KEEPALIVE, enable, "SO_KEEPALIVE");
}

NetworkStatus Socket::setBroadcast(bool enable) {
    if (auto ok = requireType(*this, SocketType::Datagram, "SO_BROADCAST"); !ok) {
        return ok;
    }
    return setBoolOpt(*this, SOL_SOCKET, SO_BROADCAST, enable, "SO_BROADCAST");
}

NetworkStatus Socket::setReceiveBufferSize(usize bytes) {
    if (bytes == 0 || bytes > 0x7FFFFFFF) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "buffer size must be in 1..2^31-1", "SO_RCVBUF");
    }
    return setOpt(*this, SOL_SOCKET, SO_RCVBUF, static_cast<int>(bytes), "SO_RCVBUF");
}

NetworkStatus Socket::setSendBufferSize(usize bytes) {
    if (bytes == 0 || bytes > 0x7FFFFFFF) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "buffer size must be in 1..2^31-1", "SO_SNDBUF");
    }
    return setOpt(*this, SOL_SOCKET, SO_SNDBUF, static_cast<int>(bytes), "SO_SNDBUF");
}

NetworkResult<usize> Socket::receiveBufferSize() const {
    return getIntOpt(*this, SOL_SOCKET, SO_RCVBUF, "SO_RCVBUF");
}

NetworkResult<usize> Socket::sendBufferSize() const {
    return getIntOpt(*this, SOL_SOCKET, SO_SNDBUF, "SO_SNDBUF");
}

NetworkStatus Socket::setIPv6Only(bool enable) {
    if (m_family != AddressFamily::IPv6) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "IPV6_V6ONLY applies only to IPv6 sockets");
    }
    return setBoolOpt(*this, IPPROTO_IPV6, IPV6_V6ONLY, enable, "IPV6_V6ONLY");
}

NetworkStatus Socket::setReceiveTimeout(std::chrono::milliseconds timeout) {
    if (auto ok = requireOpen(*this, "SO_RCVTIMEO"); !ok) {
        return ok;
    }
    if (auto ok = setTimeoutOption(m_handle, SO_RCVTIMEO, timeout); !ok) {
        return ok;
    }
    m_hasReceiveTimeout = timeout.count() > 0;
    return {};
}

NetworkStatus Socket::setSendTimeout(std::chrono::milliseconds timeout) {
    if (auto ok = requireOpen(*this, "SO_SNDTIMEO"); !ok) {
        return ok;
    }
    if (auto ok = setTimeoutOption(m_handle, SO_SNDTIMEO, timeout); !ok) {
        return ok;
    }
    m_hasSendTimeout = timeout.count() > 0;
    return {};
}

NetworkStatus Socket::setLinger(std::optional<std::chrono::seconds> duration) {
    if (duration && (duration->count() < 0 || duration->count() > 65535)) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "linger must be 0..65535 seconds", "SO_LINGER");
    }
    ::linger l{};
    l.l_onoff = duration ? 1 : 0;
#if defined(_WIN32)
    l.l_linger = static_cast<u_short>(duration ? duration->count() : 0);
#else
    l.l_linger = static_cast<int>(duration ? duration->count() : 0);
#endif
    return setOpt(*this, SOL_SOCKET, SO_LINGER, l, "SO_LINGER");
}

NetworkStatus Socket::joinMulticastGroup(const IpAddress& group, u32 interfaceIndex) {
    if (auto ok = requireType(*this, SocketType::Datagram, "multicast join"); !ok) {
        return ok;
    }
    if (!group.isMulticast()) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "not a multicast address", group.toString());
    }
    if (group.family() != m_family) {
        return makeNetworkError(NetworkErrorCode::AddressFamilyNotSupported, "group family differs from the socket",
                                group.toString());
    }
    if (group.isV4()) {
        ip_mreq m{};
        std::memcpy(&m.imr_multiaddr, group.v4().bytes().data(), 4);
        // IPv4 는 인터페이스를 주소로 고른다 — 인덱스는 0 (기본) 만 받는다
        if (interfaceIndex != 0) {
            return makeNetworkError(NetworkErrorCode::Unsupported,
                                    "IPv4 multicast join by interface index is not supported (use 0)", group.toString());
        }
        m.imr_interface.s_addr = htonl(INADDR_ANY);
        return setOpt(*this, IPPROTO_IP, IP_ADD_MEMBERSHIP, m, "IP_ADD_MEMBERSHIP");
    }
    ipv6_mreq m{};
    std::memcpy(&m.ipv6mr_multiaddr, group.v6().bytes().data(), 16);
    m.ipv6mr_interface = interfaceIndex;
    return setOpt(*this, IPPROTO_IPV6, IPV6_JOIN_GROUP, m, "IPV6_JOIN_GROUP");
}

NetworkStatus Socket::leaveMulticastGroup(const IpAddress& group, u32 interfaceIndex) {
    if (!group.isMulticast() || group.family() != m_family) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "not a multicast group of this socket's family",
                                group.toString());
    }
    if (group.isV4()) {
        if (interfaceIndex != 0) {
            return makeNetworkError(NetworkErrorCode::Unsupported,
                                    "IPv4 multicast leave by interface index is not supported (use 0)", group.toString());
        }
        ip_mreq m{};
        std::memcpy(&m.imr_multiaddr, group.v4().bytes().data(), 4);
        m.imr_interface.s_addr = htonl(INADDR_ANY);
        return setOpt(*this, IPPROTO_IP, IP_DROP_MEMBERSHIP, m, "IP_DROP_MEMBERSHIP");
    }
    ipv6_mreq m{};
    std::memcpy(&m.ipv6mr_multiaddr, group.v6().bytes().data(), 16);
    m.ipv6mr_interface = interfaceIndex;
    return setOpt(*this, IPPROTO_IPV6, IPV6_LEAVE_GROUP, m, "IPV6_LEAVE_GROUP");
}

NetworkStatus Socket::setMulticastTtl(u8 hops) {
    if (m_family == AddressFamily::IPv4) {
#if defined(_WIN32)
        const DWORD v = hops;
#else
        const unsigned char v = hops;
#endif
        return setOpt(*this, IPPROTO_IP, IP_MULTICAST_TTL, v, "IP_MULTICAST_TTL");
    }
    const int v = hops;
    return setOpt(*this, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, v, "IPV6_MULTICAST_HOPS");
}

NetworkStatus Socket::setMulticastLoopback(bool enable) {
    if (m_family == AddressFamily::IPv4) {
#if defined(_WIN32)
        const DWORD v = enable ? 1 : 0;
#else
        const unsigned char v = enable ? 1 : 0;
#endif
        return setOpt(*this, IPPROTO_IP, IP_MULTICAST_LOOP, v, "IP_MULTICAST_LOOP");
    }
#if defined(_WIN32)
    const DWORD v = enable ? 1 : 0;
#else
    const unsigned int v = enable ? 1u : 0u;
#endif
    return setOpt(*this, IPPROTO_IPV6, IPV6_MULTICAST_LOOP, v, "IPV6_MULTICAST_LOOP");
}

NetworkStatus Socket::setUdpIgnoreConnectionReset(bool ignore) {
    if (auto ok = requireType(*this, SocketType::Datagram, "UDP connection-reset suppression"); !ok) {
        return ok;
    }
    if (auto ok = requireOpen(*this, "UDP connection-reset suppression"); !ok) {
        return ok;
    }
    return setUdpConnReset(m_handle, ignore);
}

NetworkStatus Socket::pendingError() {
    if (auto ok = requireOpen(*this, "SO_ERROR"); !ok) {
        return ok;
    }
    int v = 0;
    SockLen len = static_cast<SockLen>(sizeof(v));
    if (::getsockopt(toHandle(m_handle), SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&v), &len) != 0) {
        return socketError("getsockopt(SO_ERROR)", lastSocketError());
    }
    if (v != 0) {
        return socketError("pending socket operation", v);
    }
    return {};
}

NetworkResult<usize> pollSockets(std::span<PollEntry> entries, std::chrono::milliseconds timeout) {
    for (auto& e : entries) {
        e.returned = PollEvents::None;
        if (e.socket == kInvalidNativeSocket) {
            return makeNetworkError(NetworkErrorCode::InvalidArgument, "poll entry has no socket");
        }
    }
    if (auto ok = ensureSocketRuntime(); !ok) {
        return std::unexpected(ok.error());
    }
    const auto ms = timeout.count();
    const int t = ms < 0 ? -1 : (ms > 0x7FFFFFFF ? 0x7FFFFFFF : static_cast<int>(ms));
    return pollNative(entries, t);
}

namespace {
NetworkResult<bool> waitFor(const Socket& socket, PollEvents ev, std::chrono::milliseconds timeout) {
    if (!socket.isOpen()) {
        return makeNetworkError(NetworkErrorCode::InvalidState, "wait on a closed socket");
    }
    PollEntry e{socket.native(), ev, PollEvents::None};
    auto n = pollSockets(std::span<PollEntry>(&e, 1), timeout);
    if (!n) {
        return std::unexpected(n.error());
    }
    // 오류 · 끊김도 "준비됨" — 다음 작업이 그 오류를 돌려준다
    return *n > 0;
}
} // namespace

NetworkResult<bool> waitReadable(const Socket& socket, std::chrono::milliseconds timeout) {
    return waitFor(socket, PollEvents::Readable, timeout);
}

NetworkResult<bool> waitWritable(const Socket& socket, std::chrono::milliseconds timeout) {
    return waitFor(socket, PollEvents::Writable, timeout);
}

} // namespace nexoryta
