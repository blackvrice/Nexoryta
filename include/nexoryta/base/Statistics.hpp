#pragma once
// 연결 통계 · 시각 (Base 모듈).
//
// NetworkStatistics 는 Genesyra TransportStats 와 같은 필드 · 같은 의미다 (Transport::stats 가 돌려준다).
// NetworkTimestamp 는 단조 시계의 마이크로초 — 벽시계가 아니다. 시험은 손으로 만든 값을 넘겨 결정적으로 돈다.

#include <chrono>
#include <compare>

#include <nexoryta/base/Types.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

struct NetworkStatistics {
    f32 rttMs = 0;          // 왕복 지연 추정
    f32 rttVarianceMs = 0;  // 왕복 지연 변동
    f32 packetLoss = 0;     // 0 ~ 1
    u64 bytesSent = 0;      // 응용 페이로드 바이트 (프로토콜 헤더 제외)
    u64 bytesReceived = 0;
    u64 packetsSent = 0;    // 응용 메시지 수
    u64 packetsReceived = 0;
};

struct NetworkTimestamp {
    i64 microseconds = 0;

    [[nodiscard]] static NetworkTimestamp fromMilliseconds(f64 ms) noexcept {
        return NetworkTimestamp{static_cast<i64>(ms * 1000.0)};
    }
    [[nodiscard]] constexpr f64 milliseconds() const noexcept { return static_cast<f64>(microseconds) / 1000.0; }
    [[nodiscard]] constexpr f64 seconds() const noexcept { return static_cast<f64>(microseconds) / 1'000'000.0; }
    friend constexpr auto operator<=>(const NetworkTimestamp&, const NetworkTimestamp&) noexcept = default;
};

// steady_clock 기준 지금
[[nodiscard]] NetworkTimestamp networkNow() noexcept;

} // namespace nexoryta
