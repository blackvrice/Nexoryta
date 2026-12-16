#include <nexoryta/diagnostics/Metrics.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

// ---- JitterEstimator ----

void JitterEstimator::addSample(f64 sentMs, f64 receivedMs) noexcept {
    const f64 transit = receivedMs - sentMs;
    if (m_samples > 0) {
        const f64 d = std::abs(transit - m_lastTransit);
        m_jitter += (d - m_jitter) / 16.0;
    }
    m_lastTransit = transit;
    ++m_samples;
}

// ---- PacketLossEstimator ----

void PacketLossEstimator::onReceived(u16 sequence) noexcept {
    if (!m_started) {
        m_started = true;
        m_highest = sequence;
        m_first = sequence;
        m_window = 1;
        m_received = 1;
        return;
    }
    // 16 비트 번호를 최고 번호 근처의 64 비트로 펼친다
    const u16 hi16 = static_cast<u16>(m_highest);
    const i64 diff = static_cast<i64>(static_cast<i16>(static_cast<u16>(sequence - hi16)));
    const i64 unwrapped = static_cast<i64>(m_highest) + diff;
    if (unwrapped < static_cast<i64>(m_first)) {
        ++m_late; // 시작보다 앞 — 세지 않는다
        return;
    }
    const u64 seq = static_cast<u64>(unwrapped);
    if (seq > m_highest) {
        const u64 shift = seq - m_highest;
        m_window = shift >= 64 ? 0 : (m_window << shift);
        m_window |= 1;
        m_highest = seq;
        ++m_received;
        return;
    }
    const u64 back = m_highest - seq;
    if (back >= 64) {
        ++m_late;
        return;
    }
    const u64 bit = u64{1} << back;
    if ((m_window & bit) != 0) {
        ++m_duplicates;
        return;
    }
    m_window |= bit;
    ++m_received;
    ++m_reordered;
}

u64 PacketLossEstimator::expected() const noexcept {
    return m_started ? m_highest - m_first + 1 : 0;
}

f64 PacketLossEstimator::lossRatio() const noexcept {
    const u64 e = expected();
    if (e == 0 || m_received >= e) {
        return 0;
    }
    return static_cast<f64>(e - m_received) / static_cast<f64>(e);
}

// ---- ThroughputMeter ----

ThroughputMeter::ThroughputMeter(f64 windowMs) noexcept : m_bucketMs(std::max(windowMs, 16.0) / static_cast<f64>(kBuckets)) {}

void ThroughputMeter::advance(NetworkTimestamp now) noexcept {
    const i64 bucket = static_cast<i64>(std::floor(now.milliseconds() / m_bucketMs));
    if (m_currentBucket < 0) {
        m_currentBucket = bucket;
        return;
    }
    if (bucket <= m_currentBucket) {
        return; // 시간이 뒤로 가면 현재 버킷에 넣는다
    }
    const i64 steps = std::min<i64>(bucket - m_currentBucket, static_cast<i64>(kBuckets));
    for (i64 i = 1; i <= steps; ++i) {
        m_buckets[static_cast<usize>((m_currentBucket + i) % static_cast<i64>(kBuckets))] = 0;
    }
    m_currentBucket = bucket;
}

void ThroughputMeter::add(NetworkTimestamp now, u64 bytes) noexcept {
    advance(now);
    m_buckets[static_cast<usize>(m_currentBucket % static_cast<i64>(kBuckets))] += bytes;
    m_total += bytes;
}

f64 ThroughputMeter::bytesPerSecond(NetworkTimestamp now) noexcept {
    advance(now);
    u64 sum = 0;
    for (const u64 b : m_buckets) {
        sum += b;
    }
    return static_cast<f64>(sum) * 1000.0 / (m_bucketMs * static_cast<f64>(kBuckets));
}

// ---- LatencyHistogram ----
// 버킷 i 의 상한 = 0.01 ms × 1.05^i  (i = 0 .. 319 → 약 0.01 ms ~ 60 s), 마지막 버킷은 그 이상 모두

usize LatencyHistogram::bucketOf(f64 ms) noexcept {
    if (!(ms > 0.01)) {
        return 0;
    }
    const f64 i = std::ceil(std::log(ms / 0.01) / std::log(1.05));
    return i >= static_cast<f64>(kBuckets - 1) ? kBuckets - 1 : static_cast<usize>(i);
}

f64 LatencyHistogram::bucketUpper(usize index) noexcept {
    return 0.01 * std::pow(1.05, static_cast<f64>(index));
}

void LatencyHistogram::add(f64 ms) noexcept {
    if (!(ms >= 0) || !std::isfinite(ms)) {
        return; // 음수 · NaN 은 측정 오류 — 버린다
    }
    ++m_hist[bucketOf(ms)];
    if (m_count == 0) {
        m_min = ms;
        m_max = ms;
    } else {
        m_min = std::min(m_min, ms);
        m_max = std::max(m_max, ms);
    }
    ++m_count;
    m_sum += ms;
}

f64 LatencyHistogram::percentile(f64 p) const noexcept {
    if (m_count == 0) {
        return 0;
    }
    const f64 clamped = std::clamp(p, 0.0, 100.0);
    const u64 rank = std::max<u64>(1, static_cast<u64>(std::ceil(clamped / 100.0 * static_cast<f64>(m_count))));
    u64 seen = 0;
    for (usize i = 0; i < kBuckets; ++i) {
        seen += m_hist[i];
        if (seen >= rank) {
            return std::clamp(bucketUpper(i), m_min, m_max);
        }
    }
    return m_max;
}

// ---- 형식 ----

std::string formatMetricsLine(const ConnectionMetrics& m) {
    return std::format("rtt {:.1f}±{:.1f} ms, jitter {:.1f} ms, loss {:.1f}%, sent {} B/{} msg, recv {} B/{} msg, "
                       "throughput {:.0f} B/s, goodput {:.0f} B/s, retransmits {}, queues {}/{} B",
                       m.transport.rttMs, m.transport.rttVarianceMs, m.jitterMs, m.transport.packetLoss * 100.0f,
                       m.transport.bytesSent, m.transport.packetsSent, m.transport.bytesReceived,
                       m.transport.packetsReceived, m.throughputBytesPerSecond, m.goodputBytesPerSecond,
                       m.retransmissions, m.sendQueueBytes, m.receiveQueueBytes);
}

std::string formatMetricsJson(const ConnectionMetrics& m) {
    return std::format("{{\"rttMs\":{:.3f},\"rttVarianceMs\":{:.3f},\"jitterMs\":{:.3f},\"packetLoss\":{:.6f},"
                       "\"bytesSent\":{},\"bytesReceived\":{},\"packetsSent\":{},\"packetsReceived\":{},"
                       "\"throughputBytesPerSecond\":{:.3f},\"goodputBytesPerSecond\":{:.3f},\"retransmissions\":{},"
                       "\"sendQueueBytes\":{},\"receiveQueueBytes\":{}}}",
                       m.transport.rttMs, m.transport.rttVarianceMs, m.jitterMs, m.transport.packetLoss,
                       m.transport.bytesSent, m.transport.bytesReceived, m.transport.packetsSent,
                       m.transport.packetsReceived, m.throughputBytesPerSecond, m.goodputBytesPerSecond,
                       m.retransmissions, m.sendQueueBytes, m.receiveQueueBytes);
}

std::string formatRuntimeMetricsJson(const NetworkRuntimeMetrics& m) {
    return std::format(
        "{{\"activeConnections\":{},\"connectionErrors\":{},\"reconnectionCount\":{},\"queueDepth\":{},"
        "\"bufferPoolInUseBytes\":{},\"memoryUsageBytes\":{},\"allocationCount\":{},\"sendRateBps\":{:.1f},"
        "\"receiveRateBps\":{:.1f},\"workerUtilization\":{:.4f},"
        "\"ioLatencyMs\":{{\"p50\":{:.3f},\"p95\":{:.3f},\"p99\":{:.3f},\"p999\":{:.3f}}},"
        "\"eventLoopLatencyMs\":{{\"p50\":{:.3f},\"p95\":{:.3f},\"p99\":{:.3f},\"p999\":{:.3f}}}}}",
        m.activeConnections, m.connectionErrors, m.reconnectionCount, m.queueDepth, m.bufferPoolInUseBytes,
        m.memoryUsageBytes, m.allocationCount, m.sendRateBytesPerSec, m.receiveRateBytesPerSec, m.workerUtilization,
        m.ioCompletionLatency.p50Ms, m.ioCompletionLatency.p95Ms, m.ioCompletionLatency.p99Ms,
        m.ioCompletionLatency.p999Ms, m.eventLoopLatency.p50Ms, m.eventLoopLatency.p95Ms, m.eventLoopLatency.p99Ms,
        m.eventLoopLatency.p999Ms);
}

} // namespace nexoryta
