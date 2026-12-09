#pragma once
// 전송 추상화 (Transport 모듈). 위 (세션 · 메시지 · 게임) 는 메시지 의미를, 이 층은 연결 · 채널 · 전달 보장만 안다.
// 출처: Genesyra network/transport/Transport.hpp (INetworkTransport) — 계약 · 이벤트 순서 · 끊기 이유 값을 그대로 옮기고,
// 채널을 Genesyra 고정 3 개에서 ChannelLayout 으로 일반화했다 (docs/MIGRATION.md 의 대응표).
//
// 계약 (모든 구현이 지킨다 — tests/unit/test_transport_contract.cpp)
//   - 한 Transport 객체는 한 스레드가 쓴다. 스레드 안전하지 않다 (LoopbackNetwork 허브만 스레드 사이를 잇는다).
//   - poll 은 쌓인 이벤트를 out 끝에 붙인다. 한 연결의 순서는 Connected → (Received …) → Disconnected. Disconnected 뒤
//     그 id 는 다시 쓰이지 않는다 (ConnectionId 재사용 없음 — 늦은 이벤트가 새 연결로 잘못 가지 않게).
//   - send 는 데이터를 복사한다 (호출 뒤 버퍼를 바로 다시 써도 된다). 연결이 없거나 끊긴 id 면 보내지 않고 NotConnected 를
//     돌려준다 — 끊김 자체는 poll 의 Disconnected 로 알게 된다 (Genesyra 는 조용히 버렸다: 결과를 무시하면 같다).
//   - 채널 보장은 ChannelLayout 의 DeliveryMode 가 정한다. 구현이 지원하지 않는 모드는 생성 때 Unsupported.
//   - flush 는 쌓인 송신을 지금 내보낸다 (ENet 은 다음 service 까지 모은다).
//   - disconnect 는 보낸 것을 먼저 다 보내고 끊는다 (상대는 Disconnected{reason}). 이쪽에는 Disconnected 가 오지 않는다.
//   - 연결 실패는 connect 의 오류가 아니라 poll 의 Disconnected{ConnectFailed · ServerFull} 로 온다 (비동기 접속).
//
// 전달 의미를 숨기지 않는다: capabilities() 로 신뢰 · 순서 · 조각화 · 암호화 · 최대 메시지 크기를 밝힌다.

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <nexoryta/base/Error.hpp>
#include <nexoryta/base/Ids.hpp>
#include <nexoryta/base/Statistics.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

// 채널 하나의 전달 보장
enum class DeliveryMode : u8 {
    Unreliable = 0,          // 잃을 수 있음 · 중복 가능 · 순서 없음
    UnreliableSequenced = 1, // 잃을 수 있음 · 먼저 간 것보다 옛 패킷은 버린다 (ENet 기본 비신뢰, Genesyra Snapshot)
    ReliableOrdered = 2,     // 잃지 않음 · 채널 안 순서 유지 (Genesyra Control · Bulk)
    ReliableUnordered = 3,   // 잃지 않음 · 순서 없음 (도착 즉시 전달)
};
[[nodiscard]] constexpr bool isReliable(DeliveryMode m) noexcept {
    return m == DeliveryMode::ReliableOrdered || m == DeliveryMode::ReliableUnordered;
}
[[nodiscard]] std::string_view deliveryModeName(DeliveryMode m) noexcept;

inline constexpr usize kMaxChannels = 255;

struct ChannelLayout {
    std::vector<DeliveryMode> channels;

    [[nodiscard]] usize size() const noexcept { return channels.size(); }
    [[nodiscard]] bool contains(ChannelId c) const noexcept { return c < channels.size(); }
    [[nodiscard]] DeliveryMode mode(ChannelId c) const noexcept { return channels[c]; }
    [[nodiscard]] NetworkStatus validate() const;

    // Genesyra 3 채널: 0 Control = ReliableOrdered, 1 Snapshot = UnreliableSequenced, 2 Bulk = ReliableOrdered
    [[nodiscard]] static ChannelLayout legacyThreeChannel();
    [[nodiscard]] static ChannelLayout single(DeliveryMode mode) { return ChannelLayout{{mode}}; }

    friend bool operator==(const ChannelLayout&, const ChannelLayout&) = default;
};

// Genesyra 채널 번호 (legacyThreeChannel)
namespace legacy {
inline constexpr ChannelId kControlChannel = 0;
inline constexpr ChannelId kSnapshotChannel = 1;
inline constexpr ChannelId kBulkChannel = 2;
} // namespace legacy

// host = 이름 또는 IP 주소 (해석은 구현이 한다 — Loopback 은 이름만 본다). port 0 = (listen) 아무 빈 포트
struct TransportEndpoint {
    std::string host;
    u16 port = 0;

    // "host:port" (IPv6 는 "[::1]:port"). Genesyra 형식 · 오류 규칙과 같다 — "host" 만 있으면 defaultPort
    [[nodiscard]] static NetworkResult<TransportEndpoint> parse(std::string_view text, u16 defaultPort);
    [[nodiscard]] std::string describe() const;

    friend bool operator==(const TransportEndpoint&, const TransportEndpoint&) = default;
};

// 연결이 끊긴 이유. 와이어 (Genesyra Disconnect 메시지 · ENet disconnect data) 에 이 값이 실린다 — ★ 값을 바꾸지 않는다
enum class DisconnectReason : u8 {
    None = 0,
    ClientQuit = 1,     // 상대가 스스로 끊음
    ServerShutdown = 2,
    Timeout = 3,        // 응답 없음 (Transport) 또는 핸드셰이크 시간 초과
    Rejected = 4,       // 핸드셰이크 거절
    ProtocolError = 5,  // 해석할 수 없는 메시지 · 상한 초과
    ServerFull = 6,
    Kicked = 7,
    ConnectFailed = 8,  // 접속 시도 실패 (상대 없음)
};
inline constexpr DisconnectReason kLastDisconnectReason = DisconnectReason::ConnectFailed;
[[nodiscard]] std::string_view disconnectReasonName(DisconnectReason r) noexcept;

struct TransportEvent {
    enum class Type : u8 { Connected, Disconnected, Received };
    Type type = Type::Received;
    ConnectionId connection{};
    ChannelId channel = 0;                            // Received
    DisconnectReason reason = DisconnectReason::None; // Disconnected
    std::vector<std::byte> data;                      // Received
};

struct TransportCapabilities {
    bool reliable = false;           // 신뢰 모드 채널을 지원한다
    bool unreliable = false;         // 비신뢰 모드 채널을 지원한다
    bool orderedDelivery = false;
    bool fragmentation = false;      // maxMessageSize 까지 큰 메시지를 나눠 보낸다
    bool encryption = false;         // 기밀성 · 무결성 (ENet · Loopback 은 없다)
    bool crossProcess = false;       // 프로세스 · 기계 사이 (Loopback 은 같은 프로세스만)
    bool ipv6 = false;
    usize maxMessageSize = 0;        // 한 send 의 최대 바이트
    usize maxChannels = 0;
};

class ITransport {
public:
    ITransport() = default;
    ITransport(const ITransport&) = delete;
    ITransport& operator=(const ITransport&) = delete;
    ITransport(ITransport&&) = delete;
    ITransport& operator=(ITransport&&) = delete;
    virtual ~ITransport() = default;

    // 서버: 들어오는 연결을 받는다. maxConnections 를 넘는 접속은 Transport 가 거절한다 (상대는 ServerFull)
    [[nodiscard]] virtual NetworkStatus listen(const TransportEndpoint& at, u32 maxConnections) = 0;
    // 실제로 받고 있는 포트 (listen 에서 port 0 을 줬을 때 확인용). listen 전이면 0
    [[nodiscard]] virtual u16 boundPort() const noexcept = 0;
    // 클라이언트: 접속을 시작한다. 성공하면 poll 이 Connected, 실패하면 Disconnected{ConnectFailed}
    [[nodiscard]] virtual NetworkResult<ConnectionId> connect(const TransportEndpoint& to) = 0;
    [[nodiscard]] virtual NetworkStatus send(ConnectionId to, ChannelId channel, std::span<const std::byte> data) = 0;
    virtual void flush() = 0;
    virtual void poll(std::vector<TransportEvent>& out) = 0;
    // 이벤트가 생기거나 maxMs 가 지날 때까지 기다린다 (I/O 스레드의 대기). 기본은 잠깐 잔다
    virtual void wait(u32 maxMs);
    virtual void disconnect(ConnectionId connection, DisconnectReason reason) = 0;
    // 끊는 중인 연결이 상대에게 실제로 닿을 시간을 준다 (최대 maxMs). 쌓인 이벤트는 버린다
    virtual void drain(u32 maxMs) { (void)maxMs; }
    [[nodiscard]] virtual NetworkStatistics stats(ConnectionId connection) const = 0;
    // 상대 주소 ("1.2.3.4:5000" · Loopback 이름). 모르면 nullopt
    [[nodiscard]] virtual std::optional<TransportEndpoint> remoteEndpoint(ConnectionId connection) const = 0;
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual TransportCapabilities capabilities() const noexcept = 0;
    [[nodiscard]] virtual const ChannelLayout& channelLayout() const noexcept = 0;
};

} // namespace nexoryta
