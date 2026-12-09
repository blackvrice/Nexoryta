#pragma once
// 같은 프로세스 안의 Transport (Transport 모듈). 싱글플레이 · 테스트용 — 바이트는 그대로 복사되므로 직렬화 경로는 실제
// 네트워크와 같다. 출처: Genesyra network/transport/LoopbackTransport (동작 · 이벤트 순서 동일 — Oracle 테스트가 비교).
//
//   LoopbackNetwork hub;                       // 이름 → 받는 쪽. 모든 Loopback 보다 오래 살아야 한다 (어기면 단언)
//   LoopbackTransport server(hub), client(hub);
//   server.listen({"world", 0}, 16);
//   auto c = client.connect({"world", 0});     // 바로 양쪽 받은 편지함에 Connected
//
// 스레드: 서로 다른 스레드에서 각자의 Transport 를 써도 된다 (허브의 뮤텍스 하나로 잇는다). 한 Transport 를 두 스레드가
// 쓰는 것은 안 된다. 모든 채널을 신뢰 + 순서로 전달한다 (레이아웃이 비신뢰여도 잃지 않는다 — capabilities 가 밝힌다).

#include <condition_variable>
#include <map>
#include <mutex>
#include <string>

#include <nexoryta/transport/Transport.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

class LoopbackTransport;

class LoopbackNetwork {
public:
    LoopbackNetwork() = default;
    LoopbackNetwork(const LoopbackNetwork&) = delete;
    LoopbackNetwork& operator=(const LoopbackNetwork&) = delete;
    LoopbackNetwork(LoopbackNetwork&&) = delete;
    LoopbackNetwork& operator=(LoopbackNetwork&&) = delete;
    ~LoopbackNetwork(); // 남은 Transport 가 있으면 단언

private:
    friend class LoopbackTransport;
    std::mutex m_mutex;
    std::map<std::string, LoopbackTransport*, std::less<>> m_listeners;
    usize m_transports = 0;
};

struct LoopbackOptions {
    ChannelLayout channels = ChannelLayout::legacyThreeChannel();
    usize maxMessageSize = usize{32} << 20; // ENet 기본 최대 패킷과 같은 32 MiB
};

class LoopbackTransport final : public ITransport {
public:
    explicit LoopbackTransport(LoopbackNetwork& network, LoopbackOptions options = {});
    ~LoopbackTransport() override; // 열린 연결의 상대에게 Disconnected{Timeout} (프로세스가 사라진 것처럼)

    [[nodiscard]] NetworkStatus listen(const TransportEndpoint& at, u32 maxConnections) override;
    [[nodiscard]] u16 boundPort() const noexcept override { return m_listening ? m_port : 0; }
    [[nodiscard]] NetworkResult<ConnectionId> connect(const TransportEndpoint& to) override;
    [[nodiscard]] NetworkStatus send(ConnectionId to, ChannelId channel, std::span<const std::byte> data) override;
    void flush() override {}
    void poll(std::vector<TransportEvent>& out) override;
    void wait(u32 maxMs) override;
    void disconnect(ConnectionId connection, DisconnectReason reason) override;
    [[nodiscard]] NetworkStatistics stats(ConnectionId connection) const override;
    [[nodiscard]] std::optional<TransportEndpoint> remoteEndpoint(ConnectionId connection) const override;
    [[nodiscard]] std::string_view name() const noexcept override { return "Loopback"; }
    [[nodiscard]] TransportCapabilities capabilities() const noexcept override;
    [[nodiscard]] const ChannelLayout& channelLayout() const noexcept override { return m_options.channels; }

    // 네트워크가 끊긴 것처럼 (시험): 이 Transport 의 모든 연결에서 양쪽 모두 Disconnected{Timeout} 을 받는다
    void severAll();
    // 열린 연결 수 (테스트)
    [[nodiscard]] usize openConnections() const;

private:
    struct Link {
        LoopbackTransport* peer = nullptr;
        ConnectionId peerConnection{};
        NetworkStatistics stats;
        std::string peerName; // 상대 Transport 의 listen 이름 (없으면 "loopback-client")
    };

    // 허브 뮤텍스를 잡은 채로 부른다
    void pushLocked(TransportEvent event);
    ConnectionId allocateLocked() { return ConnectionId{++m_nextConnection}; }

    LoopbackNetwork& m_network;
    LoopbackOptions m_options;
    std::string m_listenName;
    bool m_listening = false;
    u16 m_port = 0; // 이름이 주소다 — 포트는 받은 값을 돌려줄 뿐
    u32 m_maxConnections = 0;
    u32 m_nextConnection = 0;
    std::map<ConnectionId, Link> m_links; // 허브 뮤텍스로 보호
    std::vector<TransportEvent> m_inbox;  // 허브 뮤텍스로 보호
    std::condition_variable m_inboxReady;
};

} // namespace nexoryta
