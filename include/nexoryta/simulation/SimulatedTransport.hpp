#pragma once
// 다른 Transport 를 감싸 나쁜 네트워크를 흉내 낸다 (Simulation 모듈). 출처: Genesyra network/transport/SimulatedTransport
// — 같은 desc · 같은 seed · 같은 입력이면 Genesyra 와 같은 결과 (tests/compatibility 의 Oracle 테스트가 비교한다).
//
// 보내는 쪽에서만 흉내 낸다 — 양방향을 보려면 양쪽 Transport 를 각각 감싼다.
//   지연      latencyMs ± jitterMs (균등). 대역폭 제한이 있으면 직렬화 시간이 더해진다
//   손실      비신뢰 채널은 lossRate 로 버린다. 신뢰 채널은 잃지 않고 재전송 시간 (지연 × 2, 최소 1 ms) 만큼 늦어진다
//   순서      ReliableOrdered 는 연결 · 채널별 순서를 지킨다. UnreliableSequenced 는 지터로 순서가 바뀔 수 있고 먼저 간 것보다
//             옛 패킷은 버린다. Unreliable · ReliableUnordered 는 순서를 맞추지 않는다
//   끊기      disconnect 는 그 연결에 쌓인 패킷이 다 나간 뒤에 안쪽 Transport 로 간다
// Nexoryta 확장 (켜지 않으면 난수를 쓰지 않는다 → Genesyra 결과와 같다)
//   중복      duplicateRate: 비신뢰 채널 패킷을 한 번 더 보낸다 (duplicateDelayMs 뒤). 순차 채널은 중복을 버린다
//   재정렬    reorderRate: 비신뢰 패킷을 reorderDelayMs 만큼 더 늦춰 뒤 패킷이 앞지르게 한다
//   몰린 손실 Gilbert–Elliott: burstEnterRate (좋음 → 나쁨), burstExitRate (나쁨 → 좋음), 나쁨 상태의 손실 burstLossRate
//   단절      addOutage(start, duration): 그 구간에 도착할 비신뢰 패킷은 사라지고, 신뢰 패킷은 단절 뒤 + 지연에 도착
// 시간은 now() 함수가 준다 (기본 steady_clock). 시험은 SimulatedClock 을 넘겨 결정적으로 돌린다.
// 난수는 seed 로 정해진다 (Axiontela CounterRng = SplitMix64 — 툴체인과 무관, Genesyra 와 같은 수열).
// 스레드 안전: ITransport 와 같다 (한 스레드).

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>

#include <axiontela/random/CounterRng.hpp>

#include <nexoryta/transport/Transport.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

struct SimulatedLinkDesc {
    f64 latencyMs = 0;
    f64 jitterMs = 0;
    f64 lossRate = 0;             // 0 ~ 1, 비신뢰 채널은 버림 · 신뢰 채널은 재전송 지연
    f64 bandwidthBytesPerSec = 0; // 0 = 제한 없음
    u64 seed = 1;
    // --- Nexoryta 확장 ---
    f64 duplicateRate = 0;  // 0 ~ 1
    f64 duplicateDelayMs = 0;
    f64 reorderRate = 0;    // 0 ~ 1
    f64 reorderDelayMs = 0;
    f64 burstEnterRate = 0; // 0 이면 몰린 손실 모델을 쓰지 않는다
    f64 burstExitRate = 0;
    f64 burstLossRate = 0;
};

struct SimulatedStats {
    u64 delayed = 0;
    u64 dropped = 0;       // 손실로 버림 (몰린 손실 포함)
    u64 droppedStale = 0;  // 순서가 바뀌어 옛것이라 버림 (UnreliableSequenced)
    u64 retransmitted = 0; // 신뢰 채널 손실 → 늦게 보냄
    // --- Nexoryta 확장 ---
    u64 duplicated = 0;
    u64 reordered = 0;
    u64 burstDropped = 0;  // dropped 중 나쁨 상태에서 버린 것
    u64 outageDropped = 0;
    u64 outageDelayed = 0;
};

// 손으로 움직이는 시계 (밀리초). SimulatedTransport 의 Clock 으로: [&clock] { return clock.nowMs(); }
class SimulatedClock {
public:
    explicit SimulatedClock(f64 startMs = 0) noexcept : m_now(startMs) {}
    [[nodiscard]] f64 nowMs() const noexcept { return m_now; }
    void advance(f64 ms) noexcept { m_now += ms; }
    void set(f64 ms) noexcept { m_now = ms; }

private:
    f64 m_now;
};

class SimulatedTransport final : public ITransport {
public:
    using Clock = std::function<f64()>; // 밀리초

    SimulatedTransport(ITransport& inner, SimulatedLinkDesc desc, Clock now = {});

    [[nodiscard]] NetworkStatus listen(const TransportEndpoint& at, u32 maxConnections) override {
        return m_inner.listen(at, maxConnections);
    }
    [[nodiscard]] u16 boundPort() const noexcept override { return m_inner.boundPort(); }
    [[nodiscard]] NetworkResult<ConnectionId> connect(const TransportEndpoint& to) override { return m_inner.connect(to); }
    // 채널 · 크기를 안쪽 규칙으로 먼저 검사한다. 지연된 패킷의 안쪽 send 실패 (그 사이 끊김) 는 버린다
    [[nodiscard]] NetworkStatus send(ConnectionId to, ChannelId channel, std::span<const std::byte> data) override;
    void flush() override;
    void poll(std::vector<TransportEvent>& out) override;
    void wait(u32 maxMs) override;
    void disconnect(ConnectionId connection, DisconnectReason reason) override;
    // 끝내기 전: 늦춘 패킷 (끊기 알림 포함) 이 나갈 때까지 maxMs 안에서 기다린 뒤 안쪽의 drain. 기한은 벽시계 —
    // 손으로 움직이는 시계의 시험에서도 끝난다
    void drain(u32 maxMs) override;
    [[nodiscard]] NetworkStatistics stats(ConnectionId connection) const override;
    [[nodiscard]] std::optional<TransportEndpoint> remoteEndpoint(ConnectionId connection) const override {
        return m_inner.remoteEndpoint(connection);
    }
    [[nodiscard]] std::string_view name() const noexcept override { return "Simulated"; }
    [[nodiscard]] TransportCapabilities capabilities() const noexcept override { return m_inner.capabilities(); }
    [[nodiscard]] const ChannelLayout& channelLayout() const noexcept override { return m_inner.channelLayout(); }

    void setDesc(const SimulatedLinkDesc& desc) { m_desc = desc; }
    [[nodiscard]] const SimulatedLinkDesc& desc() const noexcept { return m_desc; }
    // 단절 구간 (시계 기준 밀리초)
    void addOutage(f64 startMs, f64 durationMs);
    [[nodiscard]] const SimulatedStats& simulatedStats() const noexcept { return m_stats; }
    [[nodiscard]] usize inFlight() const noexcept { return m_queue.size(); }

private:
    struct Pending {
        f64 deliverAt = 0;
        u64 order = 0; // 같은 시각이면 보낸 순서
        ConnectionId connection{};
        ChannelId channel = 0;
        u64 sequence = 0; // UnreliableSequenced 채널의 보낸 순서
        bool disconnect = false;
        DisconnectReason reason = DisconnectReason::None;
        std::vector<std::byte> data;
    };
    struct LinkState {
        std::vector<f64> lastOrderedAt; // 채널별 (ReliableOrdered)
        f64 lastAnyAt = 0;
        std::vector<u64> nextSequence;      // 채널별 (UnreliableSequenced)
        std::vector<u64> lastForwarded;
    };
    struct Outage {
        f64 start = 0;
        f64 end = 0;
    };

    void pump();
    void enqueue(Pending p);
    [[nodiscard]] f64 random01();
    [[nodiscard]] LinkState& link(ConnectionId c);
    [[nodiscard]] const Outage* outageAt(f64 t) const noexcept;

    ITransport& m_inner;
    SimulatedLinkDesc m_desc;
    Clock m_now;
    axiontela::random::CounterRng m_rng;
    u64 m_order = 0;
    f64 m_linkBusyUntil = 0;
    bool m_burstBad = false;
    std::vector<Pending> m_queue; // deliverAt · order 기준 최소 힙 (O(log N) 삽입 · 추출)
    std::map<ConnectionId, LinkState> m_links;
    std::vector<Outage> m_outages;
    SimulatedStats m_stats;
};

// 링크 설명 글: "latency=80,jitter=10,loss=0.05,kbps=512" — 키는 모두 선택, 순서 무관.
//   latency · jitter 0 ~ 2000 ms, loss 0 ~ 0.5, kbps 0 ~ 1000000 (0 = 제한 없음)      (Genesyra --net-sim 과 같다)
//   dup · reorder 0 ~ 0.5, dup_ms · reorder_ms 0 ~ 2000, burst_enter · burst_exit · burst_loss 0 ~ 1, seed 정수  (확장)
// 빈 글 · 모르는 키 · 범위 밖은 InvalidArgument
[[nodiscard]] NetworkResult<SimulatedLinkDesc> parseSimulatedLink(std::string_view spec);
// 사람이 읽는 한 줄 ("latency 80±10 ms, loss 5.0%")
[[nodiscard]] std::string describeSimulatedLink(const SimulatedLinkDesc& desc);
// 안쪽 Transport 를 갖는 SimulatedTransport (진짜 전송 — Enet — 을 감쌀 때. SimulatedTransport 자체는 안쪽을 빌린다)
[[nodiscard]] std::unique_ptr<ITransport> wrapSimulated(std::unique_ptr<ITransport> inner, SimulatedLinkDesc desc,
                                                        SimulatedTransport::Clock now = {});

} // namespace nexoryta
