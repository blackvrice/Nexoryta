#include <nexoryta/transport/Transport.hpp>

#include <charconv>
#include <chrono>
#include <format>
#include <thread>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

std::string_view deliveryModeName(DeliveryMode m) noexcept {
    switch (m) {
    case DeliveryMode::Unreliable: return "Unreliable";
    case DeliveryMode::UnreliableSequenced: return "UnreliableSequenced";
    case DeliveryMode::ReliableOrdered: return "ReliableOrdered";
    case DeliveryMode::ReliableUnordered: return "ReliableUnordered";
    }
    return "Unknown";
}

NetworkStatus ChannelLayout::validate() const {
    if (channels.empty() || channels.size() > kMaxChannels) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument,
                                std::format("channel layout must have 1..{} channels (has {})", kMaxChannels, channels.size()));
    }
    for (const DeliveryMode m : channels) {
        if (static_cast<u8>(m) > static_cast<u8>(DeliveryMode::ReliableUnordered)) {
            return makeNetworkError(NetworkErrorCode::InvalidArgument, "unknown delivery mode in channel layout");
        }
    }
    return {};
}

ChannelLayout ChannelLayout::legacyThreeChannel() {
    return ChannelLayout{{DeliveryMode::ReliableOrdered, DeliveryMode::UnreliableSequenced, DeliveryMode::ReliableOrdered}};
}

std::string TransportEndpoint::describe() const {
    if (host.find(':') != std::string::npos) {
        return std::format("[{}]:{}", host, port);
    }
    return std::format("{}:{}", host, port);
}

NetworkResult<TransportEndpoint> TransportEndpoint::parse(std::string_view text, u16 defaultPort) {
    if (text.empty()) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "address is empty");
    }
    auto bad = [&] {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "address must be host:port", std::string(text));
    };
    auto parsePortText = [&](std::string_view portText) -> NetworkResult<u16> {
        unsigned value = 0;
        const auto [ptr, ec] = std::from_chars(portText.data(), portText.data() + portText.size(), value);
        if (portText.empty() || ec != std::errc{} || ptr != portText.data() + portText.size() || value > 65535) {
            return bad();
        }
        return static_cast<u16>(value);
    };
    TransportEndpoint ep;
    // IPv6 대괄호 형식 (Genesyra 에는 없던 확장): "[::1]:7777" · "[::1]"
    if (text.front() == '[') {
        const auto close = text.find(']');
        if (close == std::string_view::npos || close == 1) {
            return bad();
        }
        ep.host = std::string(text.substr(1, close - 1));
        const std::string_view rest = text.substr(close + 1);
        if (rest.empty()) {
            ep.port = defaultPort;
            return ep;
        }
        if (rest.front() != ':') {
            return bad();
        }
        auto port = parsePortText(rest.substr(1));
        if (!port) {
            return std::unexpected(port.error());
        }
        ep.port = *port;
        return ep;
    }
    // 대괄호가 없으면 Genesyra 와 같다: 마지막 ':' 뒤가 포트 ("x:80:90" → host "x:80", port 90). IPv6 주소는 대괄호로 쓴다
    const auto colon = text.rfind(':');
    if (colon == std::string_view::npos) {
        ep.host = std::string(text);
        ep.port = defaultPort;
        return ep;
    }
    ep.host = std::string(text.substr(0, colon));
    if (ep.host.empty()) {
        return bad();
    }
    auto port = parsePortText(text.substr(colon + 1));
    if (!port) {
        return std::unexpected(port.error());
    }
    ep.port = *port;
    return ep;
}

std::string_view disconnectReasonName(DisconnectReason r) noexcept {
    switch (r) {
    case DisconnectReason::None: return "None";
    case DisconnectReason::ClientQuit: return "ClientQuit";
    case DisconnectReason::ServerShutdown: return "ServerShutdown";
    case DisconnectReason::Timeout: return "Timeout";
    case DisconnectReason::Rejected: return "Rejected";
    case DisconnectReason::ProtocolError: return "ProtocolError";
    case DisconnectReason::ServerFull: return "ServerFull";
    case DisconnectReason::Kicked: return "Kicked";
    case DisconnectReason::ConnectFailed: return "ConnectFailed";
    }
    return "Unknown";
}

void ITransport::wait(u32 maxMs) {
    std::this_thread::sleep_for(std::chrono::milliseconds(maxMs));
}

} // namespace nexoryta
