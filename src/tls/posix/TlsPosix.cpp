// POSIX (Linux / macOS) TLS 백엔드 스텁 (v0.4.0).
// OpenSSL / SecureTransport 백엔드 통합 전까지 모든 TLS 호출은 NetworkErrorCode::Unsupported 를 반환한다.

#include <nexoryta/tls/Tls.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

TlsBackendKind activeTlsBackend() noexcept { return TlsBackendKind::None; }
bool isTlsSupported() noexcept { return false; }

std::string_view tlsBackendName(TlsBackendKind kind) noexcept {
    switch (kind) {
    case TlsBackendKind::None: return "None";
    case TlsBackendKind::SChannel: return "SChannel";
    case TlsBackendKind::OpenSsl: return "OpenSSL";
    case TlsBackendKind::SecureTransport: return "SecureTransport";
    }
    return "None";
}

std::string_view tlsVersionName(TlsVersion ver) noexcept {
    switch (ver) {
    case TlsVersion::Auto: return "Auto";
    case TlsVersion::Tls12: return "TLS 1.2";
    case TlsVersion::Tls13: return "TLS 1.3";
    }
    return "Auto";
}

NetworkResult<SelfSignedCertBundle> generateSelfSignedCert(std::string_view, std::string_view) {
    return std::unexpected(NetworkError{NetworkErrorCode::Unsupported, "TLS backend not yet implemented on POSIX"});
}

struct TlsStream::Impl {
    TcpSocket socket;
};

TlsStream::TlsStream() noexcept = default;
TlsStream::TlsStream(std::unique_ptr<Impl> impl) noexcept : m_impl(std::move(impl)) {}
TlsStream::~TlsStream() = default;
TlsStream::TlsStream(TlsStream&&) noexcept = default;
TlsStream& TlsStream::operator=(TlsStream&&) noexcept = default;

NetworkResult<TlsStream> TlsStream::connect(TcpSocket, const TlsConfig&, CancellationToken) {
    return std::unexpected(NetworkError{NetworkErrorCode::Unsupported, "TLS backend not yet implemented on POSIX"});
}

NetworkResult<TlsStream> TlsStream::accept(TcpSocket, const TlsConfig&, CancellationToken) {
    return std::unexpected(NetworkError{NetworkErrorCode::Unsupported, "TLS backend not yet implemented on POSIX"});
}

bool TlsStream::isOpen() const noexcept { return false; }
bool TlsStream::handshakeCompleted() const noexcept { return false; }
TlsSessionInfo TlsStream::sessionInfo() const { return {}; }
NetworkResult<usize> TlsStream::send(std::span<const std::byte>) {
    return std::unexpected(NetworkError{NetworkErrorCode::Unsupported, "TLS backend not yet implemented on POSIX"});
}
NetworkStatus TlsStream::sendAll(std::span<const std::byte>, CancellationToken) {
    return std::unexpected(NetworkError{NetworkErrorCode::Unsupported, "TLS backend not yet implemented on POSIX"});
}
NetworkResult<usize> TlsStream::receive(std::span<std::byte>) {
    return std::unexpected(NetworkError{NetworkErrorCode::Unsupported, "TLS backend not yet implemented on POSIX"});
}
NetworkStatus TlsStream::receiveExact(std::span<std::byte>, CancellationToken) {
    return std::unexpected(NetworkError{NetworkErrorCode::Unsupported, "TLS backend not yet implemented on POSIX"});
}
NetworkStatus TlsStream::shutdown() noexcept { return {}; }
NetworkStatus TlsStream::close() noexcept { return {}; }
TcpSocket& TlsStream::underlyingSocket() noexcept { return m_impl->socket; }
const TcpSocket& TlsStream::underlyingSocket() const noexcept { return m_impl->socket; }

} // namespace nexoryta
