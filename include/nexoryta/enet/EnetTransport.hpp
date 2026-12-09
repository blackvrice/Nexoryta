#pragma once
// ENet (UDP) 위의 Transport (Enet 모듈) — 실제 네트워크 + 신뢰 UDP. 출처: Genesyra network/transport/EnetTransport.
//
// 와이어 호환: 라이브러리 안의 ENet 은 Genesyra 와 바이트 단위로 같은 1.3.18 소스다 (third_party/enet/README.md). 기본
// 옵션 (EnetTransportOptions{}) 은 Genesyra 와 같은 채널 · 시간 초과 · peer 수 · 대역폭 · 체크섬 (없음) 을 쓴다 — 기존
// Genesyra 클라이언트 · 서버와 서로 접속된다 (tests/compatibility 의 상호운용 테스트).
//
//   채널    ChannelLayout 의 모드 → ENet 플래그: ReliableOrdered = RELIABLE, UnreliableSequenced = 플래그 없음 (옛 패킷은
//           ENet 이 버린다), Unreliable = UNSEQUENCED. ReliableUnordered 는 ENet 이 지원하지 않는다 → create 가 Unsupported
//   신뢰성  재전송 · 순서 · 중복 제거 · 조각화 (최대 maxPacketSize) · RTT 추정은 ENet 의 것이다 (docs/ARCHITECTURE.md 5장)
//   끊기    enet_peer_disconnect_later — 쌓인 송신을 다 보낸 뒤 끊는다. 이유 (DisconnectReason) 는 disconnect data 로
//   시간    무응답이면 끊김 (기본 enet_peer_timeout 32 · 5 s · 15 s — Genesyra 08 4장)
//   주소    IPv4 주소 또는 이름 (ENet 1.3 은 IPv6 를 지원하지 않는다 — capabilities().ipv6 = false). listen 의 빈 host ·
//           "*" · "0.0.0.0" = 모든 인터페이스
//   보안    암호화 · 인증이 없다 — 신뢰하는 네트워크 전용 (docs/SECURITY.md). 체크섬은 손상 검출일 뿐
// enet.h (와 Windows 의 winsock2.h) 는 src/ 에만 — 이 헤더를 쓰는 쪽은 ENet 을 모른다.
// 스레드 안전: ITransport 와 같다 (한 스레드). ENet 라이브러리 초기화는 참조 계수로 스레드 안전.

#include <memory>

#include <nexoryta/transport/Transport.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

struct EnetTransportOptions {
    ChannelLayout channels = ChannelLayout::legacyThreeChannel();
    u32 timeoutLimit = 32;          // enet_peer_timeout
    u32 timeoutMinimumMs = 5000;
    u32 timeoutMaximumMs = 15000;
    // 접속 시도 (Connected 전) 의 시간 초과 상한. 0 = ENet 기본 (32 · 5 s · 30 s — Genesyra 와 같다). 0 이 아니면 그
    // 시간 안에 응답이 없을 때 Disconnected{ConnectFailed}. 연결된 뒤에는 위의 세 값이 쓰인다
    u32 connectTimeoutMs = 0;
    u32 maxClientPeers = 8;         // connect 만 쓰는 (listen 하지 않은) 호스트의 peer 슬롯
    u32 incomingBandwidth = 0;      // 바이트/초, 0 = 제한 없음 (ENet 이 흐름 제어에 쓴다)
    u32 outgoingBandwidth = 0;
    usize maxPacketSize = usize{32} << 20;   // 한 메시지 (조각화 뒤 재조립) 상한 — ENet 기본 32 MiB
    usize maxWaitingData = usize{32} << 20;  // 연결별 아직 전달 안 된 수신 데이터 상한 — 넘으면 ENet 이 연결을 끊는다
    bool checksum = false;          // ENet CRC-32 체크섬. 양쪽이 같아야 한다 (Genesyra 는 끔)
    bool ignoreUdpConnectionReset = true; // Windows SIO_UDP_CONNRESET 끄기 (Genesyra ADR-0261)

    [[nodiscard]] NetworkStatus validate() const;
};

class EnetTransport final : public ITransport {
public:
    // ENet 라이브러리 초기화 (프로세스에 한 번, 참조 계수). 옵션이 틀리면 InvalidArgument · Unsupported
    [[nodiscard]] static NetworkResult<std::unique_ptr<EnetTransport>> create(EnetTransportOptions options = {});
    ~EnetTransport() override; // 끊는 중인 연결을 잠깐 (최대 0.3 초) 마무리한 뒤 호스트를 닫는다

    [[nodiscard]] NetworkStatus listen(const TransportEndpoint& at, u32 maxConnections) override;
    [[nodiscard]] u16 boundPort() const noexcept override { return m_boundPort; }
    [[nodiscard]] NetworkResult<ConnectionId> connect(const TransportEndpoint& to) override;
    [[nodiscard]] NetworkStatus send(ConnectionId to, ChannelId channel, std::span<const std::byte> data) override;
    void flush() override;
    void poll(std::vector<TransportEvent>& out) override;
    void wait(u32 maxMs) override;
    void disconnect(ConnectionId connection, DisconnectReason reason) override;
    void drain(u32 maxMs) override;
    [[nodiscard]] NetworkStatistics stats(ConnectionId connection) const override;
    [[nodiscard]] std::optional<TransportEndpoint> remoteEndpoint(ConnectionId connection) const override;
    [[nodiscard]] std::string_view name() const noexcept override { return "ENet"; }
    [[nodiscard]] TransportCapabilities capabilities() const noexcept override;
    [[nodiscard]] const ChannelLayout& channelLayout() const noexcept override { return m_options.channels; }

    [[nodiscard]] const EnetTransportOptions& options() const noexcept { return m_options; }
    // ENet 의 버전 (1.3.18 → 0x00010312)
    [[nodiscard]] static u32 enetVersion() noexcept;

private:
    struct Impl;
    explicit EnetTransport(EnetTransportOptions options);
    EnetTransportOptions m_options;
    std::unique_ptr<Impl> m_impl;
    u16 m_boundPort = 0;
};

} // namespace nexoryta
