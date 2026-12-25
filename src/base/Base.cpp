#include <nexoryta/base/Cancellation.hpp>
#include <nexoryta/base/Error.hpp>
#include <nexoryta/base/Options.hpp>
#include <nexoryta/base/Statistics.hpp>

#include <algorithm>
#include <format>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

std::string_view networkErrorCodeName(NetworkErrorCode code) noexcept {
    switch (code) {
    case NetworkErrorCode::None: return "None";
    case NetworkErrorCode::Unknown: return "Unknown";
    case NetworkErrorCode::InvalidArgument: return "InvalidArgument";
    case NetworkErrorCode::InvalidState: return "InvalidState";
    case NetworkErrorCode::NotInitialized: return "NotInitialized";
    case NetworkErrorCode::ConnectionFailed: return "ConnectionFailed";
    case NetworkErrorCode::ConnectionRefused: return "ConnectionRefused";
    case NetworkErrorCode::ConnectionReset: return "ConnectionReset";
    case NetworkErrorCode::ConnectionAborted: return "ConnectionAborted";
    case NetworkErrorCode::ConnectionClosed: return "ConnectionClosed";
    case NetworkErrorCode::NotConnected: return "NotConnected";
    case NetworkErrorCode::AlreadyConnected: return "AlreadyConnected";
    case NetworkErrorCode::Timeout: return "Timeout";
    case NetworkErrorCode::Cancelled: return "Cancelled";
    case NetworkErrorCode::AddressInUse: return "AddressInUse";
    case NetworkErrorCode::AddressNotAvailable: return "AddressNotAvailable";
    case NetworkErrorCode::AddressFamilyNotSupported: return "AddressFamilyNotSupported";
    case NetworkErrorCode::AddressResolutionFailed: return "AddressResolutionFailed";
    case NetworkErrorCode::HostUnreachable: return "HostUnreachable";
    case NetworkErrorCode::NetworkUnreachable: return "NetworkUnreachable";
    case NetworkErrorCode::NetworkDown: return "NetworkDown";
    case NetworkErrorCode::WouldBlock: return "WouldBlock";
    case NetworkErrorCode::InProgress: return "InProgress";
    case NetworkErrorCode::PartialTransfer: return "PartialTransfer";
    case NetworkErrorCode::MessageTooLarge: return "MessageTooLarge";
    case NetworkErrorCode::MalformedPacket: return "MalformedPacket";
    case NetworkErrorCode::ProtocolMismatch: return "ProtocolMismatch";
    case NetworkErrorCode::ResourceLimitExceeded: return "ResourceLimitExceeded";
    case NetworkErrorCode::PermissionDenied: return "PermissionDenied";
    case NetworkErrorCode::Unsupported: return "Unsupported";
    case NetworkErrorCode::OutOfMemory: return "OutOfMemory";
    case NetworkErrorCode::NotFound: return "NotFound";
    case NetworkErrorCode::AlreadyExists: return "AlreadyExists";
    case NetworkErrorCode::Interrupted: return "Interrupted";
    case NetworkErrorCode::SystemError: return "SystemError";
    case NetworkErrorCode::ResourceExhausted: return "ResourceExhausted";
    case NetworkErrorCode::TlsHandshakeFailed: return "TlsHandshakeFailed";
    case NetworkErrorCode::CertificateVerificationFailed: return "CertificateVerificationFailed";
    case NetworkErrorCode::CertificateExpired: return "CertificateExpired";
    case NetworkErrorCode::CertificateHostnameMismatch: return "CertificateHostnameMismatch";
    }
    return "Unknown";
}

axiontela::ErrorCode toAxiontelaCode(NetworkErrorCode code) noexcept {
    using A = axiontela::ErrorCode;
    switch (code) {
    case NetworkErrorCode::None:
    case NetworkErrorCode::Unknown:
        return A::Unknown;
    case NetworkErrorCode::InvalidArgument:
    case NetworkErrorCode::AddressFamilyNotSupported:
        return A::InvalidArgument;
    case NetworkErrorCode::InvalidState:
    case NetworkErrorCode::AlreadyConnected:
        return A::ValidationFailed;
    case NetworkErrorCode::Timeout:
        return A::Timeout;
    case NetworkErrorCode::Cancelled:
        return A::Cancelled;
    case NetworkErrorCode::AddressResolutionFailed:
    case NetworkErrorCode::NotFound:
        return A::NotFound;
    case NetworkErrorCode::AddressInUse:
    case NetworkErrorCode::AlreadyExists:
        return A::AlreadyExists;
    case NetworkErrorCode::MalformedPacket:
        return A::ParseError;
    case NetworkErrorCode::ProtocolMismatch:
        return A::VersionMismatch;
    case NetworkErrorCode::ResourceLimitExceeded:
    case NetworkErrorCode::ResourceExhausted:
    case NetworkErrorCode::MessageTooLarge:
        return A::OutOfRange;
    case NetworkErrorCode::PermissionDenied:
    case NetworkErrorCode::CertificateVerificationFailed:
    case NetworkErrorCode::CertificateExpired:
    case NetworkErrorCode::CertificateHostnameMismatch:
        return A::PermissionDenied;
    case NetworkErrorCode::TlsHandshakeFailed:
        return A::ValidationFailed;
    case NetworkErrorCode::Unsupported:
        return A::Unsupported;
    case NetworkErrorCode::OutOfMemory:
        return A::OutOfMemory;
    case NetworkErrorCode::SystemError:
    case NetworkErrorCode::NotInitialized:
        return A::SystemError;
    default:
        return A::IoError; // 연결 · 주소 · 일시 상태 — 입출력 실패
    }
}

std::string NetworkError::describe() const {
    std::string s = std::format("{}: {}", networkErrorCodeName(code), message);
    if (!context.empty()) {
        s += std::format(" [{}]", context);
    }
    if (systemCode != 0) {
        s += std::format(" (system {})", systemCode);
    }
    return s;
}

axiontela::Error NetworkError::toAxiontelaError() const {
    axiontela::Error e;
    e.code = toAxiontelaCode(code);
    e.message = std::format("{}: {}", networkErrorCodeName(code), message);
    e.context = context;
    e.systemCode = systemCode;
    return e;
}

std::string_view addressFamilyName(AddressFamily family) noexcept {
    switch (family) {
    case AddressFamily::Unspecified: return "Unspecified";
    case AddressFamily::IPv4: return "IPv4";
    case AddressFamily::IPv6: return "IPv6";
    }
    return "Unknown";
}

std::string_view protocolTypeName(ProtocolType protocol) noexcept {
    switch (protocol) {
    case ProtocolType::Tcp: return "TCP";
    case ProtocolType::Udp: return "UDP";
    }
    return "Unknown";
}

std::string_view connectionStateName(ConnectionState state) noexcept {
    switch (state) {
    case ConnectionState::Disconnected: return "Disconnected";
    case ConnectionState::Connecting: return "Connecting";
    case ConnectionState::Connected: return "Connected";
    case ConnectionState::Disconnecting: return "Disconnecting";
    case ConnectionState::Failed: return "Failed";
    }
    return "Unknown";
}

NetworkStatus NetworkLimits::validate() const {
    auto bad = [](std::string field, std::string why) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, std::move(why), std::move(field));
    };
    if (maxConnections == 0) {
        return bad("maxConnections", "must be at least 1");
    }
    if (maxConnectionsPerAddress == 0 || maxConnectionsPerAddress > maxConnections) {
        return bad("maxConnectionsPerAddress", "must be in 1..maxConnections");
    }
    if (maxPacketSize < 16 || maxPacketSize > 65535) {
        return bad("maxPacketSize", "must be in 16..65535 bytes");
    }
    if (maxMessageSize < maxPacketSize) {
        return bad("maxMessageSize", "must be at least maxPacketSize");
    }
    if (maxSendQueueBytes < maxMessageSize || maxReceiveQueueBytes < maxMessageSize) {
        return bad("maxSendQueueBytes/maxReceiveQueueBytes", "must hold at least one message (maxMessageSize)");
    }
    if (maxTotalMemoryBytes < maxSendQueueBytes) {
        return bad("maxTotalMemoryBytes", "must be at least maxSendQueueBytes");
    }
    if (handshakeTimeout.count() <= 0) {
        return bad("handshakeTimeout", "must be positive");
    }
    if (idleTimeout.count() < 0) {
        return bad("idleTimeout", "must not be negative (0 disables idle checks)");
    }
    return {};
}

NetworkTimestamp networkNow() noexcept {
    using namespace std::chrono;
    return NetworkTimestamp{duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count()};
}

void CancellationRegistration::reset() noexcept {
    if (m_id == 0) {
        return;
    }
    if (auto state = m_state.lock()) {
        std::scoped_lock lock(state->mutex);
        std::erase_if(state->callbacks, [id = m_id](const auto& pair) { return pair.first == id; });
    }
    m_id = 0;
    m_state.reset();
}

CancellationRegistration CancellationToken::onCancel(std::function<void()> callback) const {
    if (!m_state || !callback) {
        return {};
    }
    bool invokeNow = false;
    u64 regId = 0;
    {
        std::scoped_lock lock(m_state->mutex);
        if (m_state->cancelled.load(std::memory_order_acquire)) {
            invokeNow = true;
        } else {
            regId = m_state->nextId++;
            m_state->callbacks.emplace_back(regId, std::move(callback));
        }
    }
    if (invokeNow) {
        callback();
        return {};
    }
    return CancellationRegistration(m_state, regId);
}

void CancellationSource::cancel() {
    if (!m_state) {
        return;
    }
    std::vector<std::pair<u64, std::function<void()>>> toRun;
    {
        std::scoped_lock lock(m_state->mutex);
        if (m_state->cancelled.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        toRun.swap(m_state->callbacks);
    }
    for (auto& [id, cb] : toRun) {
        if (cb) {
            cb();
        }
    }
}

} // namespace nexoryta
