#include <nexoryta/transport/Pacing.hpp>

#include <algorithm>
#include <cmath>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

// ---- TokenBucketPacer ----

TokenBucketPacer::TokenBucketPacer(PacingConfig config, NetworkTimestamp now) noexcept
    : m_config(config), m_tokens(config.burstBytes), m_lastRefill(now), m_initialized(now.microseconds != 0) {}

void TokenBucketPacer::setRate(f64 rateBytesPerSec, f64 burstBytes) noexcept {
    m_config.rateBytesPerSec = rateBytesPerSec;
    m_config.burstBytes = std::max(burstBytes, 1.0);
    m_tokens = std::min(m_tokens, m_config.burstBytes);
}

void TokenBucketPacer::refill(NetworkTimestamp now) noexcept {
    if (!m_initialized) {
        m_lastRefill = now;
        m_tokens = m_config.burstBytes;
        m_initialized = true;
        return;
    }
    if (now.microseconds <= m_lastRefill.microseconds) {
        return;
    }
    const f64 elapsedSec = static_cast<f64>(now.microseconds - m_lastRefill.microseconds) / 1'000'000.0;
    m_lastRefill = now;
    if (m_config.rateBytesPerSec > 0.0) {
        m_tokens = std::min(m_config.burstBytes, m_tokens + elapsedSec * m_config.rateBytesPerSec);
    } else {
        m_tokens = m_config.burstBytes;
    }
}

f64 TokenBucketPacer::availableTokens(NetworkTimestamp now) noexcept {
    refill(now);
    return m_tokens;
}

bool TokenBucketPacer::tryConsume(usize bytes, NetworkTimestamp now) noexcept {
    if (m_config.rateBytesPerSec <= 0.0) {
        return true; // 제한 없음
    }
    refill(now);
    const f64 need = static_cast<f64>(bytes);
    if (m_tokens >= need) {
        m_tokens -= need;
        return true;
    }
    return false;
}

NetworkTimestamp TokenBucketPacer::nextAvailableAt(usize bytes, NetworkTimestamp now) noexcept {
    if (m_config.rateBytesPerSec <= 0.0) {
        return now;
    }
    refill(now);
    const f64 need = static_cast<f64>(bytes);
    if (m_tokens >= need) {
        return now;
    }
    const f64 deficit = need - m_tokens;
    const i64 waitUs = static_cast<i64>(std::ceil((deficit / m_config.rateBytesPerSec) * 1'000'000.0));
    return NetworkTimestamp{now.microseconds + std::max<i64>(0, waitUs)};
}

// ---- CongestionEstimator ----

CongestionEstimator::CongestionEstimator(CongestionConfig config) noexcept
    : m_config(config),
      m_targetRateBps(std::clamp(config.initialRateBytesPerSec, config.minRateBytesPerSec, config.maxRateBytesPerSec)) {}

void CongestionEstimator::onRttSample(f64 rttMs) noexcept {
    if (rttMs < 0.0 || !std::isfinite(rttMs)) {
        return;
    }
    if (!m_hasRtt) {
        m_srttMs = rttMs;
        m_rttVarMs = rttMs * 0.5;
        m_hasRtt = true;
    } else {
        // RFC 6298: alpha = 1/8, beta = 1/4
        const f64 diff = std::abs(m_srttMs - rttMs);
        m_rttVarMs = 0.75 * m_rttVarMs + 0.25 * diff;
        m_srttMs = 0.875 * m_srttMs + 0.125 * rttMs;
    }
    m_rtoMs = std::clamp(m_srttMs + std::max(10.0, 4.0 * m_rttVarMs), 50.0, 60'000.0);
}

CongestionSignal CongestionEstimator::onFeedback(f64 packetLossRatio, usize ackedBytes, f64 intervalSec) noexcept {
    if (intervalSec > 0.0 && ackedBytes > 0) {
        const f64 sampleBps = static_cast<f64>(ackedBytes) / intervalSec;
        if (m_estBandwidthBps <= 0.0) {
            m_estBandwidthBps = sampleBps;
        } else {
            m_estBandwidthBps = 0.8 * m_estBandwidthBps + 0.2 * sampleBps;
        }
    }

    if (packetLossRatio >= m_config.lossCongestedThreshold) {
        m_signal = CongestionSignal::Congested;
        m_targetRateBps = std::max(m_config.minRateBytesPerSec, m_targetRateBps * m_config.decreaseFactor);
    } else if (packetLossRatio >= m_config.lossWarningThreshold) {
        m_signal = CongestionSignal::Warning;
        m_targetRateBps = std::max(m_config.minRateBytesPerSec, m_targetRateBps * 0.9);
    } else {
        m_signal = CongestionSignal::None;
        m_targetRateBps =
            std::min(m_config.maxRateBytesPerSec, m_targetRateBps * (1.0 + m_config.increaseStepRatio));
    }
    return m_signal;
}

void CongestionEstimator::applyTo(TokenBucketPacer& pacer, f64 burstMultiplier) const noexcept {
    const f64 burst = std::max(1500.0, m_targetRateBps * std::clamp(burstMultiplier, 0.01, 1.0));
    pacer.setRate(m_targetRateBps, burst);
}

} // namespace nexoryta
