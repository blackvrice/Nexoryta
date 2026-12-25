#pragma once
// 보안 통신 (TLS 1.2 / 1.3) 모듈 (Tls 모듈, v0.4.0).
//
// 설계 원칙:
//   - 자체 암호 알고리즘을 구현하지 않으며 OS 검증 백엔드(Windows SChannel)를 사용한다.
//   - 기본값은 엄격한 인증서 검증(CertificateVerifyMode::Strict) 및 TLS 1.2 이상이다.
//   - 모든 실패는 예외 없이 NetworkResult<T> 로 반환한다.
//
// 플랫폼 백엔드 현황 (v0.4.0):
//   - Windows: SChannel (secur32 + crypt32) — TLS 1.2 / 1.3, 인증서 검증, SNI, ALPN, Mutual TLS 지원
//   - Linux / macOS: 미구현 (isTlsSupported() == false, 호출 시 NetworkErrorCode::Unsupported 반환)
//
// 스레드 안전: 하나의 TlsStream 은 한 스레드가 사용한다 (이동 전용 RAII).

#include <chrono>
#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <nexoryta/base/Cancellation.hpp>
#include <nexoryta/base/Error.hpp>
#include <nexoryta/base/Types.hpp>
#include <nexoryta/tcp/Tcp.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

enum class TlsBackendKind : u8 {
    None = 0,
    SChannel,        // Windows 네이티브 SSPI/SChannel
    OpenSsl,         // [계획] Linux/크로스플랫폼
    SecureTransport, // [계획] macOS
};

[[nodiscard]] TlsBackendKind activeTlsBackend() noexcept;
[[nodiscard]] bool isTlsSupported() noexcept;
[[nodiscard]] std::string_view tlsBackendName(TlsBackendKind kind) noexcept;

enum class TlsVersion : u8 {
    Auto = 0, // 백엔드 안전한 기본값 (TLS 1.2 ~ 1.3)
    Tls12,
    Tls13,
};

[[nodiscard]] std::string_view tlsVersionName(TlsVersion ver) noexcept;

enum class TlsRole : u8 {
    Client = 0,
    Server,
};

enum class CertificateVerifyMode : u8 {
    Strict = 0,         // 기본: 신뢰 체인 + 유효기간 + 호스트명(SNI) 엄격 검증
    VerifyChainOnly,    // 신뢰 체인 + 유효기간만 검증 (호스트명 검증 생략)
    InsecureSkipVerify, // 테스트/개발 전용: 인증서 검증 생략 (운영 환경 금지)
};

struct TlsConfig {
    TlsRole role = TlsRole::Client;
    TlsVersion minVersion = TlsVersion::Tls12;
    TlsVersion maxVersion = TlsVersion::Tls13;
    CertificateVerifyMode verifyMode = CertificateVerifyMode::Strict;

    // 클라이언트: SNI 및 호스트명 검증 대상 (예: "localhost", "api.example.com")
    std::string serverName;
    // ALPN 프로토콜 우선순위 목록 (예: {"h2", "http/1.1"})
    std::vector<std::string> alpnProtocols;

    // 서버: 클라이언트 인증서 요구 여부 (Mutual TLS)
    bool requireClientCert = false;

    // 서버 또는 mTLS 클라이언트용 PKCS#12 (.pfx) 인증서 + 개인키 바이트열
    std::vector<std::byte> pkcs12Identity;
    std::string pkcs12Password;

    // 추가 신뢰 루트/피어 DER 인코딩 X.509 인증서 목록 (프라이빗 PKI / 로컬 테스트용)
    std::vector<std::vector<std::byte>> trustedDerCerts;

    // 핸드셰이크 타임아웃
    std::chrono::milliseconds handshakeTimeout{10000};
};

struct TlsSessionInfo {
    TlsBackendKind backend = TlsBackendKind::None;
    TlsVersion negotiatedVersion = TlsVersion::Auto;
    std::string cipherSuite;
    std::string alpnProtocol;
    std::string peerSubject;
    bool peerVerified = false;
    bool mutualTlsAuthenticated = false;
};

struct SelfSignedCertBundle {
    std::vector<std::byte> pkcs12; // 서버/클라이언트 신원용 PKCS#12 (.pfx)
    std::vector<std::byte> derCert; // 상대방 trustedDerCerts 에 넣을 X.509 DER 공개 인증서
};

// 로컬 테스트 · 개발용 자체 서명 RSA-2048 X.509 인증서 생성 (운영 환경 금지).
// Windows CryptoAPI/CNG 로 메모리에서 생성하며 디스크에 키를 남기지 않는다.
[[nodiscard]] NetworkResult<SelfSignedCertBundle> generateSelfSignedCert(std::string_view commonName,
                                                                         std::string_view password = {});

// TLS 암호화 스트림 (TcpSocket 위에서 동작, 이동 전용 RAII)
class TlsStream {
public:
    TlsStream() noexcept;
    ~TlsStream();
    TlsStream(TlsStream&& other) noexcept;
    TlsStream& operator=(TlsStream&& other) noexcept;
    TlsStream(const TlsStream&) = delete;
    TlsStream& operator=(const TlsStream&) = delete;

    // 연결된 TCP 소켓 위에서 클라이언트 TLS 핸드셰이크를 수행한다.
    [[nodiscard]] static NetworkResult<TlsStream> connect(TcpSocket socket, const TlsConfig& config,
                                                          CancellationToken cancel = {});

    // 수락된 TCP 소켓 위에서 서버 TLS 핸드셰이크를 수행한다.
    [[nodiscard]] static NetworkResult<TlsStream> accept(TcpSocket socket, const TlsConfig& config,
                                                         CancellationToken cancel = {});

    [[nodiscard]] bool isOpen() const noexcept;
    [[nodiscard]] bool handshakeCompleted() const noexcept;
    [[nodiscard]] TlsSessionInfo sessionInfo() const;

    // 암호화 송신 (부분 송신 가능)
    [[nodiscard]] NetworkResult<usize> send(std::span<const std::byte> data);
    // 전체 바이트 암호화 송신
    [[nodiscard]] NetworkStatus sendAll(std::span<const std::byte> data, CancellationToken cancel = {});

    // 복호화 수신 (0 = 상대방의 정상 TLS close_notify 또는 EOF)
    [[nodiscard]] NetworkResult<usize> receive(std::span<std::byte> buffer);
    // 정확히 buffer.size() 바이트 수신 (도중 종료 시 ConnectionClosed)
    [[nodiscard]] NetworkStatus receiveExact(std::span<std::byte> buffer, CancellationToken cancel = {});

    // TLS close_notify 전송 후 하위 소켓 정상 종료
    NetworkStatus shutdown() noexcept;
    NetworkStatus close() noexcept;

    [[nodiscard]] TcpSocket& underlyingSocket() noexcept;
    [[nodiscard]] const TcpSocket& underlyingSocket() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    explicit TlsStream(std::unique_ptr<Impl> impl) noexcept;
};

} // namespace nexoryta
