#pragma once
// Packet Pacing & Congestion Control 기반 (Transport 모듈 확장, v0.3.0).
//
// - TokenBucketPacer: 송신 속도 제한(bytes/sec) 및 버스트 상한 제어 (피어별 · 전역 대역폭 예산).
// - CongestionEstimator: RTT (Smoothed RTT / RTT Variance, RFC 6298), 손실률, 대역폭 추정, 혼잡 신호 및 적응형 송신 속도.
// - 기존 ENet 호환 모드의 기본 설정과 혼잡 제어는 변경하지 않으며, UDP · 커스텀 실시간 전송에서 선택적으로 결합한다.

#include <chrono>

#include <nexoryta/base/Statistics.hpp>
#include <nexoryta/base/Types.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

struct PacingConfig {
    f64 rateBytesPerSec = 0.0; // 0 이하 = 무제한
    f64 burstBytes = 16384.0;  // 최대 버스트 크기
};

// 토큰 버킷 기반 패킷 페이서 (단조 시각 기반, 결정론적 테스트 가능)
class TokenBucketPacer {
public:
    explicit TokenBucketPacer(PacingConfig config = {}, NetworkTimestamp now = {}) noexcept;

    void setRate(f64 rateBytesPerSec, f64 burstBytes) noexcept;
    [[nodiscard]] f64 rateBytesPerSec() const noexcept { return m_config.rateBytesPerSec; }
    [[nodiscard]] f64 burstBytes() const noexcept { return m_config.burstBytes; }
    [[nodiscard]] f64 availableTokens(NetworkTimestamp now) noexcept;

    // bytes 만큼 송신할 토큰이 있으면 소비하고 true, 부족하면 false 반환
    [[nodiscard]] bool tryConsume(usize bytes, NetworkTimestamp now) noexcept;
    // bytes 를 보낼 수 있게 되는 가장 이른 시각
    [[nodiscard]] NetworkTimestamp nextAvailableAt(usize bytes, NetworkTimestamp now) noexcept;

private:
    void refill(NetworkTimestamp now) noexcept;

    PacingConfig m_config;
    f64 m_tokens = 0.0;
    NetworkTimestamp m_lastRefill{};
    bool m_initialized = false;
};

enum class CongestionSignal : u8 {
    None = 0,      // 정상
    Warning = 1,   // 지연 증가 또는 경미한 손실
    Congested = 2, // 높은 손실 또는 급격한 RTT 증가 → 송신 속도 감축 권고
};

struct CongestionConfig {
    f64 minRateBytesPerSec = 8192.0;            // 8 KB/s
    f64 maxRateBytesPerSec = 10.0 * 1024 * 1024; // 10 MB/s
    f64 initialRateBytesPerSec = 256.0 * 1024;  // 256 KB/s
    f64 lossWarningThreshold = 0.02;            // 2%
    f64 lossCongestedThreshold = 0.08;          // 8%
    f64 increaseStepRatio = 0.05;               // 정상 시 +5% 가산 증가
    f64 decreaseFactor = 0.7;                   // 혼잡 시 ×0.7 승산 감소 (AIMD)
};

// RTT · 손실률 기반 AIMD 혼잡 제어 추정기 (TokenBucketPacer 와 연동 가능)
class CongestionEstimator {
public:
    explicit CongestionEstimator(CongestionConfig config = {}) noexcept;

    // 왕복 지연 표본 반영 (RFC 6298 SRTT / RTTVAR / RTO)
    void onRttSample(f64 rttMs) noexcept;
    // 주기적 손실률 · 수신 확인 바이트 반영 → 혼잡 신호 및 적응형 송신 속도 갱신
    CongestionSignal onFeedback(f64 packetLossRatio, usize ackedBytes, f64 intervalSec) noexcept;

    [[nodiscard]] f64 smoothedRttMs() const noexcept { return m_srttMs; }
    [[nodiscard]] f64 rttVarianceMs() const noexcept { return m_rttVarMs; }
    [[nodiscard]] f64 retransmissionTimeoutMs() const noexcept { return m_rtoMs; }
    [[nodiscard]] f64 estimatedBandwidthBytesPerSec() const noexcept { return m_estBandwidthBps; }
    [[nodiscard]] f64 adaptiveRateBytesPerSec() const noexcept { return m_targetRateBps; }
    [[nodiscard]] CongestionSignal signal() const noexcept { return m_signal; }

    // 현재 적응형 송신 속도를 TokenBucketPacer 에 반영한다
    void applyTo(TokenBucketPacer& pacer, f64 burstMultiplier = 0.1) const noexcept;

private:
    CongestionConfig m_config;
    bool m_hasRtt = false;
    f64 m_srttMs = 0.0;
    f64 m_rttVarMs = 0.0;
    f64 m_rtoMs = 1000.0;
    f64 m_estBandwidthBps = 0.0;
    f64 m_targetRateBps = 0.0;
    CongestionSignal m_signal = CongestionSignal::None;
};

} // namespace nexoryta
