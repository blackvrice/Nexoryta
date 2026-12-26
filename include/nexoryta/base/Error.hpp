#pragma once
// 네트워크 오류 (Base 모듈). docs/API.md "Base".
//
// - 복구 가능한 실패 (외부 입력 · 운영체제 호출 · 상대의 행동) 는 NetworkResult<T> 로 돌려준다. 예외를 밖으로 던지지 않는다.
// - 프로그래머 오류 (불변식 위반) 는 AXIONTELA_ASSERT.
// - 운영체제 오류는 공통 코드 (NetworkErrorCode) 로 옮기고 원래 번호를 systemCode 에 남긴다 (WSAGetLastError · errno).
// - 지원하지 않는 기능은 성공처럼 처리하지 않고 NetworkErrorCode::Unsupported 를 돌려준다.
// - Axiontela 의 Result 체계와 잇는다: toAxiontelaError() · toAxiontelaResult().
//
// 스레드 안전: 값 타입.
//
//   nexoryta::NetworkResult<usize> r = socket.send(bytes);
//   if (!r) { log(r.error().describe()); if (r.error().code == NetworkErrorCode::WouldBlock) retryLater(); }

#include <expected>
#include <string>
#include <string_view>
#include <type_traits>

#include <axiontela/base/Error.hpp>

#include <nexoryta/base/Types.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

// ★ 값은 바꾸거나 재사용하지 않는다 — 끝에 추가만 한다 (진단 기록 · 로그가 숫자로 싣는다).
enum class NetworkErrorCode : u16 {
    None = 0,
    Unknown,
    InvalidArgument,
    InvalidState,            // 객체가 그 작업을 할 수 없는 상태 (닫힌 소켓, listen 전 accept 등)
    NotInitialized,          // 소켓 라이브러리 초기화 실패
    ConnectionFailed,        // 연결을 맺지 못함 (원인을 더 좁힐 수 없을 때)
    ConnectionRefused,       // 상대가 거절 (RST · ICMP port unreachable)
    ConnectionReset,         // 연결 중 상대가 재설정
    ConnectionAborted,       // 이쪽 스택이 연결을 끊음
    ConnectionClosed,        // 정상 종료 뒤의 작업 (EOF 이후 송신 등)
    NotConnected,
    AlreadyConnected,
    Timeout,
    Cancelled,
    AddressInUse,
    AddressNotAvailable,     // 이 호스트에 없는 주소로 bind
    AddressFamilyNotSupported,
    AddressResolutionFailed, // 이름 → 주소 실패
    HostUnreachable,
    NetworkUnreachable,
    NetworkDown,
    WouldBlock,              // 논블로킹 작업이 지금은 진행할 수 없음 (오류가 아니라 "나중에 다시")
    InProgress,              // 논블로킹 connect 진행 중
    PartialTransfer,         // 전부를 보내야 하는 작업 (데이터그램) 이 일부만 보냄
    MessageTooLarge,         // 데이터그램 · 메시지 상한 초과 (보내기 전 검사 또는 운영체제 EMSGSIZE)
    MalformedPacket,         // 해석할 수 없는 바이트
    ProtocolMismatch,        // 다른 프로토콜 · 버전
    ResourceLimitExceeded,   // 큐 · 연결 수 · 메모리 상한
    PermissionDenied,
    Unsupported,
    OutOfMemory,
    NotFound,
    AlreadyExists,
    Interrupted,             // 시그널 (EINTR) — 호출자가 다시 시도
    SystemError,             // 다른 코드로 옮길 수 없는 운영체제 오류 (systemCode 에 원래 값)
    ResourceExhausted,       // 시스템 · SDK 자원 고갈 (소켓 · 메모리 · 동시 작업 한도)
    TlsHandshakeFailed,      // TLS 핸드셰이크 실패 (프로토콜/암호군 불일치, 알림 등)
    CertificateVerificationFailed, // 인증서 체인 검증 실패 (신뢰되지 않은 발급자 등)
    CertificateExpired,      // 인증서 유효 기간 만료 또는 아직 유효하지 않음
    CertificateHostnameMismatch,   // 인증서 Subject/SAN 호스트명 불일치
};
// 마지막 값 (외부에서 받은 코드의 범위 검사용). 새 코드는 끝에 붙이고 이것을 바꾼다
inline constexpr NetworkErrorCode kLastNetworkErrorCode = NetworkErrorCode::CertificateHostnameMismatch;

[[nodiscard]] std::string_view networkErrorCodeName(NetworkErrorCode code) noexcept;

// 일시적 상태 (다시 시도하면 될 수 있다): WouldBlock · InProgress · Interrupted · Timeout
[[nodiscard]] constexpr bool isTransient(NetworkErrorCode code) noexcept {
    return code == NetworkErrorCode::WouldBlock || code == NetworkErrorCode::InProgress ||
           code == NetworkErrorCode::Interrupted || code == NetworkErrorCode::Timeout;
}

// 연결이 끝났음을 뜻하는 코드: Refused · Reset · Aborted · Closed · NotConnected
[[nodiscard]] constexpr bool isConnectionLoss(NetworkErrorCode code) noexcept {
    return code == NetworkErrorCode::ConnectionRefused || code == NetworkErrorCode::ConnectionReset ||
           code == NetworkErrorCode::ConnectionAborted || code == NetworkErrorCode::ConnectionClosed ||
           code == NetworkErrorCode::NotConnected;
}

// Axiontela ErrorCode 로 (가장 가까운 일반 범주)
[[nodiscard]] axiontela::ErrorCode toAxiontelaCode(NetworkErrorCode code) noexcept;

struct NetworkError {
    NetworkErrorCode code = NetworkErrorCode::Unknown;
    std::string message; // 사람이 읽는 원인 (영어)
    std::string context{}; // 대상: 주소 · 연결 · 옵션 이름 등. 없으면 빈 문자열
    i32 systemCode = 0;  // 운영체제 오류 번호 (WSAGetLastError · errno). 없으면 0

    // "ConnectionRefused: <message> [<context>] (system 10061)"
    [[nodiscard]] std::string describe() const;
    [[nodiscard]] axiontela::Error toAxiontelaError() const;
};

template <class T>
using NetworkResult = std::expected<T, NetworkError>;
using NetworkStatus = NetworkResult<void>;

[[nodiscard]] inline std::unexpected<NetworkError> makeNetworkError(NetworkErrorCode code, std::string message,
                                                                    std::string context = {}, i32 systemCode = 0) {
    return std::unexpected<NetworkError>(NetworkError{code, std::move(message), std::move(context), systemCode});
}

template <class T>
[[nodiscard]] axiontela::Result<T> toAxiontelaResult(NetworkResult<T>&& r) {
    if (r) {
        if constexpr (std::is_void_v<T>) {
            return {};
        } else {
            return std::move(*r);
        }
    }
    return std::unexpected<axiontela::Error>(r.error().toAxiontelaError());
}

} // namespace nexoryta
