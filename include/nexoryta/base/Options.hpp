#pragma once
// 공통 열거 · 자원 상한 (Base 모듈).
//
// NetworkLimits 는 외부 입력이 자원을 다 쓰지 못하게 하는 상한의 모음이다. 각 모듈 · Transport 의 옵션이 이 값을 받는다.
// 0 은 "상한 없음" 이 아니다 — 상한을 끄려면 명시적으로 큰 값을 준다 (기본값은 보수적이다). validate() 가 모순을 잡는다.

#include <chrono>

#include <nexoryta/base/Error.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

enum class AddressFamily : u8 { Unspecified = 0, IPv4 = 1, IPv6 = 2 };
enum class ProtocolType : u8 { Tcp = 1, Udp = 2 };

// 범용 연결 상태 (TCP · 세션 · 비동기 연결 공통)
enum class ConnectionState : u8 {
    Disconnected = 0,
    Connecting = 1,
    Connected = 2,
    Disconnecting = 3,
    Failed = 4,
};

[[nodiscard]] std::string_view addressFamilyName(AddressFamily family) noexcept;
[[nodiscard]] std::string_view protocolTypeName(ProtocolType protocol) noexcept;
[[nodiscard]] std::string_view connectionStateName(ConnectionState state) noexcept;

// 연결 · 읽기 · 쓰기 · 유휴 시간 초과 묶음 (0 이하 = 제한 없음)
struct NetworkTimeout {
    std::chrono::milliseconds connect{10'000};
    std::chrono::milliseconds read{0};
    std::chrono::milliseconds write{0};
    std::chrono::milliseconds idle{0};

    [[nodiscard]] static constexpr NetworkTimeout none() noexcept { return {std::chrono::milliseconds{0}, {}, {}, {}}; }
};

struct NetworkLimits {
    u32 maxConnections = 1024;           // 동시 연결 (세션) 수
    u32 maxConnectionsPerAddress = 16;   // 한 원격 주소에서의 동시 연결
    u32 maxPendingHandshakes = 64;       // 핸드셰이크 중인 연결
    usize maxPacketSize = 1400;          // 한 데이터그램 (UDP 페이로드)
    usize maxMessageSize = 1u << 20;     // 조립된 한 메시지 (1 MiB)
    usize maxSendQueueBytes = 4u << 20;  // 연결별 송신 대기 바이트
    usize maxReceiveQueueBytes = 4u << 20;
    usize maxTotalMemoryBytes = 256u << 20; // 전체 (버퍼 풀 등)
    u32 maxPacketsPerSecond = 0;         // 연결별 수신 패킷 속도 상한, 0 = 검사하지 않음 (Session 이 쓴다)
    std::chrono::milliseconds handshakeTimeout{10'000};
    std::chrono::milliseconds idleTimeout{15'000};

    // 모순 (0 인 필수 상한, per-address > total, packet > message 등) 이면 InvalidArgument
    [[nodiscard]] NetworkStatus validate() const;
};

} // namespace nexoryta
