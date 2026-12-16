#pragma once
// TCP 스트림 통신 (Tcp 모듈).
//
// TCP 는 메시지 단위가 아닌 바이트 스트림이다:
//   - send() · receive() 는 요청한 길이보다 적은 바이트만 처리할 수 있다 (부분 송수신).
//   - sendAll() · receiveExact() 는 전체 바이트를 보내거나 받을 때까지 반복한다 (상대 정상 종료 시 ConnectionClosed).
//   - 메시지 경계가 필요하면 Framing 모듈을 사용한다.
//   - 암호화된 연결이 아니다 (TLS 는 [계획] v0.4).
//
// 스레드 안전: 하나의 TcpSocket / TcpListener 는 한 스레드가 사용한다 (동시 send/receive 는 OS 수준에서만 허용, close 금지).

#include <chrono>
#include <span>

#include <nexoryta/address/Endpoint.hpp>
#include <nexoryta/base/Cancellation.hpp>
#include <nexoryta/base/Error.hpp>
#include <nexoryta/base/Options.hpp>
#include <nexoryta/base/Statistics.hpp>
#include <nexoryta/socket/Socket.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

struct TcpOptions {
    bool noDelay = true;        // TCP_NODELAY (Nagle 비활성화 기본)
    bool keepAlive = false;     // SO_KEEPALIVE
    bool reuseAddress = true;   // SO_REUSEADDR (리스너 기본)
    bool dualStack = false;     // IPv6 리스너가 IPv4 연결도 수락 (IPV6_V6ONLY = 0)
    bool nonBlocking = false;
    usize receiveBufferSize = 0; // 0 = 운영체제 기본
    usize sendBufferSize = 0;
    NetworkTimeout timeouts{};
};

// 연결된 TCP 스트림 소켓 (RAII, 이동 전용)
class TcpSocket {
public:
    TcpSocket() noexcept = default;
    explicit TcpSocket(Socket socket, ConnectionState state = ConnectionState::Connected) noexcept
        : m_socket(std::move(socket)), m_state(state) {}

    // remote 로 연결한다. timeout > 0 이면 비블로킹 connect + poll 로 시간 제한을 지킨다.
    [[nodiscard]] static NetworkResult<TcpSocket> connect(const Endpoint& remote, const TcpOptions& options = {},
                                                          CancellationToken cancel = {});

    [[nodiscard]] bool isOpen() const noexcept { return m_socket.isOpen(); }
    [[nodiscard]] ConnectionState state() const noexcept { return m_state; }
    [[nodiscard]] SocketId id() const noexcept { return m_socket.id(); }

    // 부분 송신 가능: 실제로 보낸 바이트 수를 반환한다.
    [[nodiscard]] NetworkResult<usize> send(std::span<const std::byte> data);
    // 부분 수신 가능: 0 은 상대방의 정상 종료 (EOF).
    [[nodiscard]] NetworkResult<usize> receive(std::span<std::byte> buffer);
    // Scatter/Gather 송수신
    [[nodiscard]] NetworkResult<usize> sendBuffers(std::span<const std::span<const std::byte>> buffers);
    [[nodiscard]] NetworkResult<usize> receiveBuffers(std::span<const std::span<std::byte>> buffers);

    // 전체 바이트를 다 보낼 때까지 반복한다 (취소 · 타임아웃 지원).
    [[nodiscard]] NetworkStatus sendAll(std::span<const std::byte> data, CancellationToken cancel = {});
    // buffer.size() 만큼 정확히 채울 때까지 반복한다. 도중 EOF 면 ConnectionClosed.
    [[nodiscard]] NetworkStatus receiveExact(std::span<std::byte> buffer, CancellationToken cancel = {});

    // Half-close (예: ShutdownMode::Send 로 FIN 전송)
    [[nodiscard]] NetworkStatus shutdown(ShutdownMode mode);
    // 송신 방향 FIN 후 닫기 (우아한 종료)
    NetworkStatus gracefulClose() noexcept;
    NetworkStatus close() noexcept;

    [[nodiscard]] NetworkStatus setNoDelay(bool enable) { return m_socket.setNoDelay(enable); }
    [[nodiscard]] NetworkStatus setKeepAlive(bool enable) { return m_socket.setKeepAlive(enable); }
    [[nodiscard]] NetworkStatus setNonBlocking(bool enable) { return m_socket.setNonBlocking(enable); }
    [[nodiscard]] NetworkStatus setReadTimeout(std::chrono::milliseconds timeout) {
        return m_socket.setReceiveTimeout(timeout);
    }
    [[nodiscard]] NetworkStatus setWriteTimeout(std::chrono::milliseconds timeout) {
        return m_socket.setSendTimeout(timeout);
    }

    [[nodiscard]] NetworkResult<Endpoint> localEndpoint() const { return m_socket.localEndpoint(); }
    [[nodiscard]] NetworkResult<Endpoint> remoteEndpoint() const { return m_socket.remoteEndpoint(); }
    [[nodiscard]] const NetworkStatistics& statistics() const noexcept { return m_stats; }

    [[nodiscard]] Socket& socket() noexcept { return m_socket; }
    [[nodiscard]] const Socket& socket() const noexcept { return m_socket; }

private:
    Socket m_socket;
    ConnectionState m_state = ConnectionState::Disconnected;
    NetworkStatistics m_stats{};
};

// TcpConnection 별칭 (상위 API · 문서 호환)
using TcpConnection = TcpSocket;

struct TcpAcceptResult {
    TcpSocket connection;
    Endpoint remote{};
};

// TCP 수신 대기 리스너 (IPv4 · IPv6 · 듀얼 스택 지원)
class TcpListener {
public:
    TcpListener() noexcept = default;

    [[nodiscard]] static NetworkResult<TcpListener> bind(const Endpoint& local, int backlog = 128,
                                                         const TcpOptions& options = {});

    [[nodiscard]] bool isOpen() const noexcept { return m_socket.isOpen(); }
    [[nodiscard]] SocketId id() const noexcept { return m_socket.id(); }
    NetworkStatus close() noexcept { return m_socket.close(); }

    // 새 연결 수락. 리스너가 논블로킹이면 대기 연결이 없을 때 WouldBlock.
    [[nodiscard]] NetworkResult<TcpAcceptResult> accept();
    // 최대 timeout 동안 기다렸다가 수락 (시간 초과 시 Timeout, 취소 시 Cancelled).
    [[nodiscard]] NetworkResult<TcpAcceptResult> accept(std::chrono::milliseconds timeout,
                                                        CancellationToken cancel = {});

    [[nodiscard]] NetworkResult<Endpoint> localEndpoint() const { return m_socket.localEndpoint(); }
    [[nodiscard]] Socket& socket() noexcept { return m_socket; }
    [[nodiscard]] const Socket& socket() const noexcept { return m_socket; }

private:
    TcpListener(Socket socket, TcpOptions acceptedOptions) noexcept
        : m_socket(std::move(socket)), m_acceptedOptions(acceptedOptions) {}

    Socket m_socket;
    TcpOptions m_acceptedOptions{};
};

// 동기/경량 TCP 클라이언트 편의 래퍼
class TcpClient {
public:
    explicit TcpClient(TcpOptions options = {}) noexcept : m_options(options) {}

    [[nodiscard]] NetworkResult<TcpSocket> connect(const Endpoint& remote, CancellationToken cancel = {}) const {
        return TcpSocket::connect(remote, m_options, std::move(cancel));
    }

    [[nodiscard]] const TcpOptions& options() const noexcept { return m_options; }
    void setOptions(const TcpOptions& options) noexcept { m_options = options; }

private:
    TcpOptions m_options{};
};

// 기본 TCP 서버 인터페이스 (리스너 + 연결 수 상한)
class TcpServer {
public:
    TcpServer() = default;

    [[nodiscard]] NetworkStatus start(const Endpoint& local, u32 maxConnections = 1024, int backlog = 128,
                                      const TcpOptions& options = {});
    void stop() noexcept;

    [[nodiscard]] bool isRunning() const noexcept { return m_listener.isOpen(); }
    [[nodiscard]] u32 maxConnections() const noexcept { return m_maxConnections; }
    [[nodiscard]] NetworkResult<Endpoint> localEndpoint() const { return m_listener.localEndpoint(); }
    [[nodiscard]] NetworkResult<TcpAcceptResult> acceptOne(std::chrono::milliseconds timeout = std::chrono::milliseconds{0},
                                                           CancellationToken cancel = {});

    [[nodiscard]] TcpListener& listener() noexcept { return m_listener; }
    [[nodiscard]] const TcpListener& listener() const noexcept { return m_listener; }

private:
    TcpListener m_listener;
    u32 m_maxConnections = 1024;
};

} // namespace nexoryta
