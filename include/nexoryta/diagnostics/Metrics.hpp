#pragma once
// 네트워크 측정 (Diagnostics 모듈): 지터 · 손실 · 처리량 · 지연 분포 · 연결 통계 묶음.
//
// 시간은 호출자가 준다 (NetworkTimestamp) — 시험 · 시뮬레이션에서 결정적이다. 모든 측정기는 고정 크기 메모리를 쓴다
// (표본 수에 비례해 자라지 않는다). 개인 정보 · 메시지 본문은 다루지 않는다 — 크기 · 시각 · 순서 번호만.
// 스레드 안전: 없음 (측정기 하나를 한 스레드가).

#include <array>
#include <string>
#include <vector>

#include <nexoryta/base/Statistics.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

// RFC 3550 6.4.1 도착 간격 지터: D = (Rj − Ri) − (Sj − Si), J += (|D| − J) / 16
class JitterEstimator {
public:
    // sentMs = 보낸 쪽 시각 (상대 기준 그대로), receivedMs = 받은 시각
    void addSample(f64 sentMs, f64 receivedMs) noexcept;
    [[nodiscard]] f64 jitterMs() const noexcept { return m_jitter; }
    [[nodiscard]] u64 samples() const noexcept { return m_samples; }
    void reset() noexcept { *this = {}; }

private:
    f64 m_jitter = 0;
    f64 m_lastTransit = 0;
    u64 m_samples = 0;
};

// 16 비트 순서 번호로 받은 패킷에서 손실 · 중복 · 순서 바뀜을 센다 (감김 처리). 창 (64) 보다 오래된 것은 "늦음"
class PacketLossEstimator {
public:
    void onReceived(u16 sequence) noexcept;
    [[nodiscard]] u64 expected() const noexcept;   // 첫 번호부터 최고 번호까지의 개수
    [[nodiscard]] u64 received() const noexcept { return m_received; }
    [[nodiscard]] u64 duplicates() const noexcept { return m_duplicates; }
    [[nodiscard]] u64 reordered() const noexcept { return m_reordered; }
    [[nodiscard]] u64 late() const noexcept { return m_late; } // 창 밖의 옛 번호
    // 0 ~ 1. 아직 아무것도 받지 않았으면 0
    [[nodiscard]] f64 lossRatio() const noexcept;
    void reset() noexcept { *this = {}; }

private:
    bool m_started = false;
    u64 m_highest = 0;   // 감김을 펼친 64 비트 번호
    u64 m_first = 0;
    u64 m_window = 0;    // 최고 번호에서 뒤로 64 개, bit i = (highest − i) 를 받았다
    u64 m_received = 0;  // 서로 다른 번호
    u64 m_duplicates = 0;
    u64 m_reordered = 0;
    u64 m_late = 0;
};

// 최근 windowMs 동안의 바이트 수로 초당 바이트를 낸다. 버킷 (windowMs / 16) 단위로 모은다
class ThroughputMeter {
public:
    explicit ThroughputMeter(f64 windowMs = 1000.0) noexcept;
    void add(NetworkTimestamp now, u64 bytes) noexcept;
    [[nodiscard]] f64 bytesPerSecond(NetworkTimestamp now) noexcept;
    [[nodiscard]] u64 totalBytes() const noexcept { return m_total; }

private:
    void advance(NetworkTimestamp now) noexcept;
    static constexpr usize kBuckets = 16;
    std::array<u64, kBuckets> m_buckets{};
    f64 m_bucketMs;
    i64 m_currentBucket = -1; // 절대 버킷 번호
    u64 m_total = 0;
};

// 지연 (ms) 분포: 로그 간격 버킷 히스토그램 (0.01 ms ~ 100 s, 버킷마다 상대 오차 약 5%) — 백분위 근사
class LatencyHistogram {
public:
    void add(f64 ms) noexcept;
    [[nodiscard]] u64 count() const noexcept { return m_count; }
    [[nodiscard]] f64 min() const noexcept { return m_count == 0 ? 0 : m_min; }
    [[nodiscard]] f64 max() const noexcept { return m_count == 0 ? 0 : m_max; }
    [[nodiscard]] f64 mean() const noexcept { return m_count == 0 ? 0 : m_sum / static_cast<f64>(m_count); }
    // p 는 0 ~ 100. 해당 버킷의 대표값 (버킷 상한) 을 돌려준다
    [[nodiscard]] f64 percentile(f64 p) const noexcept;
    void reset() noexcept { *this = {}; }

private:
    static constexpr usize kBuckets = 320;
    [[nodiscard]] static usize bucketOf(f64 ms) noexcept;
    [[nodiscard]] static f64 bucketUpper(usize index) noexcept;
    std::array<u32, kBuckets> m_hist{};
    u64 m_count = 0;
    f64 m_sum = 0;
    f64 m_min = 0;
    f64 m_max = 0;
};

// 연결 하나의 측정 묶음
struct ConnectionMetrics {
    NetworkStatistics transport;  // Transport::stats()
    f64 jitterMs = 0;
    f64 throughputBytesPerSecond = 0; // 송수신 전체 (헤더 포함 가능 — 측정한 쪽의 정의)
    f64 goodputBytesPerSecond = 0;    // 응용 페이로드만
    u64 retransmissions = 0;
    usize sendQueueBytes = 0;
    usize receiveQueueBytes = 0;
};

// 지연 백분위 요약 (P50 / P95 / P99 / P99.9)
struct LatencySummary {
    f64 p50Ms = 0;
    f64 p95Ms = 0;
    f64 p99Ms = 0;
    f64 p999Ms = 0;
    f64 maxMs = 0;
    u64 samples = 0;

    [[nodiscard]] static LatencySummary fromHistogram(const LatencyHistogram& h) noexcept {
        return LatencySummary{
            .p50Ms = h.percentile(50.0),
            .p95Ms = h.percentile(95.0),
            .p99Ms = h.percentile(99.0),
            .p999Ms = h.percentile(99.9),
            .maxMs = h.max(),
            .samples = h.count(),
        };
    }
};

// 런타임 전체 네트워크 진단 스냅샷 (v0.3.0 — 민감 정보 · 메시지 본문 포함 금지)
struct NetworkRuntimeMetrics {
    u64 activeConnections = 0;
    u64 connectionErrors = 0;
    u64 reconnectionCount = 0;
    usize queueDepth = 0;
    usize bufferPoolInUseBytes = 0;
    usize memoryUsageBytes = 0;
    u64 allocationCount = 0;
    f64 sendRateBytesPerSec = 0;
    f64 receiveRateBytesPerSec = 0;
    f64 workerUtilization = 0; // 0 ~ 1
    LatencySummary ioCompletionLatency{};
    LatencySummary eventLoopLatency{};
};

// 사람이 읽는 한 줄 · 기계가 읽는 JSON 한 객체 (Serivexa 없이 — Diagnostics 는 직렬화 SDK 에 의존하지 않는다)
[[nodiscard]] std::string formatMetricsLine(const ConnectionMetrics& m);
[[nodiscard]] std::string formatMetricsJson(const ConnectionMetrics& m);
[[nodiscard]] std::string formatRuntimeMetricsJson(const NetworkRuntimeMetrics& m);

} // namespace nexoryta
