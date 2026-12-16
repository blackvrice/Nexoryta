#pragma once
// 운영체제 소켓 추상화 (Socket 모듈). Windows = Winsock2, Linux · macOS = BSD/POSIX 소켓. 운영체제 헤더는 src/ 에만 있다.
//
//   auto s = nexoryta::Socket::open(nexoryta::AddressFamily::IPv4, nexoryta::SocketType::Datagram);
//   if (!s) { ... s.error().describe() ... }
//   s->bind(nexoryta::Endpoint::loopbackIPv4(0));
//   auto local = s->localEndpoint();             // 운영체제가 고른 포트
//
// 수명: Socket 은 이동 전용 RAII 객체다. 소멸 · close() 때 운영체제 핸들을 닫는다. 이동한 뒤의 객체는 닫힌 상태다.
// 스레드 안전: 한 Socket 을 여러 스레드가 동시에 쓰지 않는다 (예외: 한 스레드가 send, 다른 스레드가 receive 하는 것은
//   운영체제가 허용하므로 된다. close 는 다른 작업과 겹치면 안 된다). 서로 다른 Socket 은 독립.
// 블로킹: 기본은 블로킹이다. setNonBlocking(true) 이면 진행할 수 없는 작업은 WouldBlock (connect 는 InProgress) 을 돌려준다.
//   블로킹 소켓에 setReceiveTimeout 을 주면 시간이 지난 receive 는 Timeout 을 돌려준다.
// 부분 송수신: send · receive 는 운영체제처럼 일부만 처리할 수 있다 (돌려준 바이트 수를 본다). 스트림 receive 의 0 은
//   상대의 정상 종료다. 데이터그램은 경계가 유지된다 — Udp 모듈이 그 의미를 더한다.
// 초기화: Windows 의 WSAStartup 은 첫 open 때 한 번, 프로세스 종료 때 WSACleanup (참조 계수 없음 — 소켓이 남아 있어도 안전).
// 소켓 옵션의 플랫폼 차이는 docs/API.md "Socket options" 표에 있다.

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>

#include <nexoryta/address/Endpoint.hpp>
#include <nexoryta/base/Error.hpp>
#include <nexoryta/base/Ids.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

// 운영체제 핸들 (Windows SOCKET · POSIX fd). 불투명 값 — 직접 해석하지 않는다
using NativeSocket = std::uintptr_t;
inline constexpr NativeSocket kInvalidNativeSocket = ~NativeSocket{0};

enum class SocketType : u8 { Stream = 1, Datagram = 2 };
enum class ShutdownMode : u8 { Receive, Send, Both };

struct ReceiveFromResult {
    usize bytes = 0;        // buffer 에 쓴 바이트
    Endpoint from{};        // 보낸 쪽
    bool truncated = false; // 데이터그램이 buffer 보다 커서 잘렸다 (남은 바이트는 버려졌다)
};

class Socket;

struct AcceptResult;

class Socket {
public:
    Socket() noexcept = default;
    ~Socket();
    Socket(Socket&& other) noexcept;
    Socket& operator=(Socket&& other) noexcept;
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    // family 는 IPv4 또는 IPv6. Stream = TCP, Datagram = UDP
    [[nodiscard]] static NetworkResult<Socket> open(AddressFamily family, SocketType type);
    // 이미 열린 운영체제 핸들의 소유권을 넘겨받는다 (다른 라이브러리와 잇기). 상태 (논블로킹 등) 는 모른다고 가정한다
    [[nodiscard]] static Socket adopt(NativeSocket handle, AddressFamily family, SocketType type) noexcept;

    [[nodiscard]] bool isOpen() const noexcept { return m_handle != kInvalidNativeSocket; }
    [[nodiscard]] SocketId id() const noexcept { return m_id; }
    [[nodiscard]] NativeSocket native() const noexcept { return m_handle; }
    // 소유권을 돌려준다 (이후 이 객체는 닫힌 상태, 핸들을 닫지 않는다)
    [[nodiscard]] NativeSocket release() noexcept;
    [[nodiscard]] AddressFamily family() const noexcept { return m_family; }
    [[nodiscard]] SocketType type() const noexcept { return m_type; }
    [[nodiscard]] bool isNonBlocking() const noexcept { return m_nonBlocking; }

    // 닫는다. 이미 닫혔으면 아무것도 하지 않는다 (성공). 운영체제가 실패를 알려도 핸들은 놓는다
    NetworkStatus close() noexcept;

    [[nodiscard]] NetworkStatus bind(const Endpoint& local);
    [[nodiscard]] NetworkStatus listen(int backlog = 128);
    [[nodiscard]] NetworkResult<AcceptResult> accept();
    // 블로킹: 연결될 때까지. 논블로킹: InProgress → 쓰기 가능을 기다린 뒤 pendingError() 로 결과 확인
    [[nodiscard]] NetworkStatus connect(const Endpoint& remote);
    [[nodiscard]] NetworkStatus shutdown(ShutdownMode mode);

    [[nodiscard]] NetworkResult<usize> send(std::span<const std::byte> data);
    // 0 = 스트림의 정상 종료 (데이터그램이면 길이 0 데이터그램)
    [[nodiscard]] NetworkResult<usize> receive(std::span<std::byte> buffer);
    // Scatter/Gather 송수신 (Windows WSASend/WSARecv · POSIX sendmsg/recvmsg)
    [[nodiscard]] NetworkResult<usize> sendBuffers(std::span<const std::span<const std::byte>> buffers);
    [[nodiscard]] NetworkResult<usize> receiveBuffers(std::span<const std::span<std::byte>> buffers);
    [[nodiscard]] NetworkResult<usize> sendTo(std::span<const std::byte> data, const Endpoint& to);
    [[nodiscard]] NetworkResult<ReceiveFromResult> receiveFrom(std::span<std::byte> buffer);

    [[nodiscard]] NetworkResult<Endpoint> localEndpoint() const;
    [[nodiscard]] NetworkResult<Endpoint> remoteEndpoint() const;

    // ---- 옵션 ----
    [[nodiscard]] NetworkStatus setNonBlocking(bool enable);
    [[nodiscard]] NetworkStatus setReuseAddress(bool enable);   // SO_REUSEADDR (Windows: TIME_WAIT 재사용만 — docs/API.md)
    [[nodiscard]] NetworkStatus setExclusiveAddressUse(bool enable); // Windows SO_EXCLUSIVEADDRUSE, 그 밖 Unsupported
    [[nodiscard]] NetworkStatus setNoDelay(bool enable);         // TCP_NODELAY (Stream 만)
    [[nodiscard]] NetworkStatus setKeepAlive(bool enable);       // SO_KEEPALIVE (Stream 만)
    [[nodiscard]] NetworkStatus setBroadcast(bool enable);       // SO_BROADCAST (Datagram 만)
    [[nodiscard]] NetworkStatus setReceiveBufferSize(usize bytes);
    [[nodiscard]] NetworkStatus setSendBufferSize(usize bytes);
    [[nodiscard]] NetworkResult<usize> receiveBufferSize() const; // 운영체제가 실제로 잡은 값 (Linux 는 요청의 2 배)
    [[nodiscard]] NetworkResult<usize> sendBufferSize() const;
    [[nodiscard]] NetworkStatus setIPv6Only(bool enable);        // IPV6_V6ONLY (IPv6 소켓, bind 전). false = 듀얼 스택
    // 0 = 끄기. 블로킹 소켓의 receive · send 가 이 시간 뒤 Timeout
    [[nodiscard]] NetworkStatus setReceiveTimeout(std::chrono::milliseconds timeout);
    [[nodiscard]] NetworkStatus setSendTimeout(std::chrono::milliseconds timeout);
    [[nodiscard]] NetworkStatus setLinger(std::optional<std::chrono::seconds> duration); // nullopt = 끄기
    // 멀티캐스트 (Datagram). group 은 멀티캐스트 주소, interfaceIndex 0 = 운영체제 기본
    [[nodiscard]] NetworkStatus joinMulticastGroup(const IpAddress& group, u32 interfaceIndex = 0);
    [[nodiscard]] NetworkStatus leaveMulticastGroup(const IpAddress& group, u32 interfaceIndex = 0);
    [[nodiscard]] NetworkStatus setMulticastTtl(u8 hops);        // IPv4 IP_MULTICAST_TTL · IPv6 IPV6_MULTICAST_HOPS
    [[nodiscard]] NetworkStatus setMulticastLoopback(bool enable);
    // Windows: SIO_UDP_CONNRESET 을 끈다 — 받는 사람이 없는 포트로 보낸 뒤 온 ICMP port-unreachable 이 이 UDP 소켓의
    //   다음 recvfrom 을 WSAECONNRESET 으로 실패시키지 않게 (Genesyra ADR-0261: 서버보다 먼저 뜬 클라이언트가 영원히 접속
    //   못하던 문제). Linux · macOS: 연결하지 않은 UDP 소켓은 원래 ICMP 오류를 보고하지 않으므로 바꿀 것이 없다 — 성공.
    [[nodiscard]] NetworkStatus setUdpIgnoreConnectionReset(bool ignore);
    // SO_ERROR: 논블로킹 connect 의 결과 등 소켓에 쌓인 오류 (없으면 성공) — 읽으면 지워진다
    [[nodiscard]] NetworkStatus pendingError();

private:
    Socket(NativeSocket handle, AddressFamily family, SocketType type) noexcept;

    SocketId m_id{};
    NativeSocket m_handle = kInvalidNativeSocket;
    AddressFamily m_family = AddressFamily::Unspecified;
    SocketType m_type = SocketType::Datagram;
    bool m_nonBlocking = false;
    bool m_hasReceiveTimeout = false;
    bool m_hasSendTimeout = false;
};

struct AcceptResult {
    Socket socket;
    Endpoint remote{};
};

// ---- 준비 상태 대기 (poll) ----

enum class PollEvents : u8 { None = 0, Readable = 1, Writable = 2, Error = 4, HangUp = 8 };
[[nodiscard]] constexpr PollEvents operator|(PollEvents a, PollEvents b) noexcept {
    return static_cast<PollEvents>(static_cast<u8>(a) | static_cast<u8>(b));
}
[[nodiscard]] constexpr PollEvents operator&(PollEvents a, PollEvents b) noexcept {
    return static_cast<PollEvents>(static_cast<u8>(a) & static_cast<u8>(b));
}
[[nodiscard]] constexpr bool hasEvent(PollEvents set, PollEvents e) noexcept { return (set & e) != PollEvents::None; }

struct PollEntry {
    NativeSocket socket = kInvalidNativeSocket;
    PollEvents requested = PollEvents::Readable;
    PollEvents returned = PollEvents::None; // 결과 (Error · HangUp 은 요청하지 않아도 돌아온다)
};

// Windows WSAPoll · POSIX poll. 준비된 항목 수를 돌려준다 (0 = 시간 초과). timeout 음수 = 무한.
// 대량 연결용 백엔드 (IOCP · epoll · kqueue) 는 [계획] v0.2/v0.3 EventLoop — 이 함수는 소수 소켓용이다.
[[nodiscard]] NetworkResult<usize> pollSockets(std::span<PollEntry> entries, std::chrono::milliseconds timeout);

// 한 소켓이 읽기 가능해질 때까지 기다린다. true = 준비됨, false = 시간 초과
[[nodiscard]] NetworkResult<bool> waitReadable(const Socket& socket, std::chrono::milliseconds timeout);
[[nodiscard]] NetworkResult<bool> waitWritable(const Socket& socket, std::chrono::milliseconds timeout);

} // namespace nexoryta
