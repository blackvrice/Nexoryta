// 출처: Genesyra network/transport/EnetTransport.cpp — 연결 · 이벤트 · 끊기 · 통계 규칙은 그대로다.
// 바뀐 점: 옵션 (채널 레이아웃 · 시간 초과 · 상한 · 체크섬), send 의 결과, remoteEndpoint, 메시지 크기 검사.
// ENet 심볼은 nexoryta_enet_ 접두사로 바뀌어 있다 (CMake 가 third_party/enet/nexoryta_enet_prefix.h 를 강제 include).
#include <nexoryta/enet/EnetTransport.hpp>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif
#include <enet/enet.h>

#include <chrono>
#include <cstdint>
#include <format>
#include <map>
#include <mutex>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

namespace {

std::mutex g_initMutex;
int g_initCount = 0;

ConnectionId peerId(const ENetPeer* peer) noexcept {
    return ConnectionId{static_cast<u32>(reinterpret_cast<std::uintptr_t>(peer->data))};
}

void setPeerId(ENetPeer* peer, ConnectionId id) noexcept {
    peer->data = reinterpret_cast<void*>(static_cast<std::uintptr_t>(id.value));
}

DisconnectReason reasonFromData(enet_uint32 data) noexcept {
    // 0 = ENet 이 스스로 끊음 (시간 초과)
    if (data == 0 || data > static_cast<enet_uint32>(kLastDisconnectReason)) {
        return DisconnectReason::Timeout;
    }
    return static_cast<DisconnectReason>(data);
}

NetworkResult<ENetAddress> resolve(const TransportEndpoint& ep, bool forListen) {
    ENetAddress addr{};
    addr.port = ep.port;
    if (forListen && (ep.host.empty() || ep.host == "*" || ep.host == "0.0.0.0")) {
        addr.host = ENET_HOST_ANY;
        return addr;
    }
    if (ep.host.find(':') != std::string::npos) {
        return makeNetworkError(NetworkErrorCode::AddressFamilyNotSupported, "ENet 1.3 supports IPv4 only", ep.describe());
    }
    if (enet_address_set_host(&addr, ep.host.c_str()) != 0) {
        return makeNetworkError(NetworkErrorCode::AddressResolutionFailed, "could not resolve host", ep.host);
    }
    return addr;
}

// Windows: UDP 소켓이 아직 아무도 bind 하지 않은 포트로 보내면, 돌아온 ICMP port-unreachable 이 그 소켓에 "연결 재설정"
// 상태를 남겨 서버가 뒤늦게 떠도 답을 받지 못한다 (Genesyra ADR-0261, 2026-12-02 측정). SIO_UDP_CONNRESET 을 끈다.
void ignoreUdpConnectionReset([[maybe_unused]] ENetHost* host) noexcept {
#if defined(_WIN32)
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12) // <mstcpip.h>
#endif
    BOOL enable = FALSE;
    DWORD returned = 0;
    // 실패해도 치명적이지 않다 — 서버가 먼저 뜬 경우는 그대로 된다
    (void)WSAIoctl(host->socket, SIO_UDP_CONNRESET, &enable, sizeof(enable), nullptr, 0, &returned, nullptr, nullptr);
#endif
}

enet_uint32 packetFlags(DeliveryMode mode) noexcept {
    switch (mode) {
    case DeliveryMode::ReliableOrdered: return ENET_PACKET_FLAG_RELIABLE;
    case DeliveryMode::Unreliable: return ENET_PACKET_FLAG_UNSEQUENCED;
    case DeliveryMode::UnreliableSequenced:
    case DeliveryMode::ReliableUnordered: return 0; // ReliableUnordered 는 validate 가 막는다
    }
    return 0;
}

} // namespace

NetworkStatus EnetTransportOptions::validate() const {
    if (auto ok = channels.validate(); !ok) {
        return ok;
    }
    if (channels.size() > ENET_PROTOCOL_MAXIMUM_CHANNEL_COUNT) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument,
                                std::format("ENet supports at most {} channels", static_cast<int>(ENET_PROTOCOL_MAXIMUM_CHANNEL_COUNT)));
    }
    for (const DeliveryMode m : channels.channels) {
        if (m == DeliveryMode::ReliableUnordered) {
            return makeNetworkError(NetworkErrorCode::Unsupported,
                                    "ENet has no reliable-unordered mode (reliable packets are ordered per channel)");
        }
    }
    if (timeoutMinimumMs == 0 || timeoutMaximumMs < timeoutMinimumMs) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "ENet timeouts need 0 < minimum <= maximum");
    }
    if (maxClientPeers == 0 || maxClientPeers > ENET_PROTOCOL_MAXIMUM_PEER_ID) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "maxClientPeers out of range");
    }
    if (maxPacketSize == 0 || maxWaitingData == 0) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "maxPacketSize and maxWaitingData must be positive");
    }
    return {};
}

struct EnetTransport::Impl {
    struct Conn {
        ENetPeer* peer = nullptr;
        bool connected = false;
        bool closing = false; // 이쪽이 끊는 중 — 이벤트를 위로 올리지 않는다
        NetworkStatistics stats;
    };

    const EnetTransportOptions* options = nullptr;
    ENetHost* host = nullptr;
    u32 next = 0;
    std::map<ConnectionId, Conn> conns;
    std::vector<TransportEvent> queued;

    void configureHost() const {
        host->maximumPacketSize = options->maxPacketSize;
        host->maximumWaitingData = options->maxWaitingData;
        if (options->checksum) {
            host->checksum = enet_crc32;
        }
        if (options->ignoreUdpConnectionReset) {
            ignoreUdpConnectionReset(host);
        }
    }

    void handle(const ENetEvent& ev) {
        switch (ev.type) {
        case ENET_EVENT_TYPE_CONNECT: {
            ConnectionId id = peerId(ev.peer);
            if (!id.isValid()) { // 들어온 연결
                id = ConnectionId{++next};
                setPeerId(ev.peer, id);
                conns[id] = Conn{ev.peer, true, false, {}};
            } else if (auto it = conns.find(id); it != conns.end()) {
                it->second.connected = true;
            } else {
                break;
            }
            enet_peer_timeout(ev.peer, options->timeoutLimit, options->timeoutMinimumMs, options->timeoutMaximumMs);
            TransportEvent e;
            e.type = TransportEvent::Type::Connected;
            e.connection = id;
            queued.push_back(std::move(e));
            break;
        }
        case ENET_EVENT_TYPE_RECEIVE: {
            const ConnectionId id = peerId(ev.peer);
            const auto it = conns.find(id);
            if (it != conns.end() && !it->second.closing && ev.channelID < options->channels.size()) {
                TransportEvent e;
                e.type = TransportEvent::Type::Received;
                e.connection = id;
                e.channel = ev.channelID;
                const auto* begin = reinterpret_cast<const std::byte*>(ev.packet->data);
                e.data.assign(begin, begin + ev.packet->dataLength);
                it->second.stats.bytesReceived += ev.packet->dataLength;
                ++it->second.stats.packetsReceived;
                queued.push_back(std::move(e));
            }
            enet_packet_destroy(ev.packet);
            break;
        }
        case ENET_EVENT_TYPE_DISCONNECT: {
            const ConnectionId id = peerId(ev.peer);
            const auto it = conns.find(id);
            if (it != conns.end()) {
                if (!it->second.closing) {
                    TransportEvent e;
                    e.type = TransportEvent::Type::Disconnected;
                    e.connection = id;
                    e.reason = it->second.connected ? reasonFromData(ev.data) : DisconnectReason::ConnectFailed;
                    queued.push_back(std::move(e));
                }
                conns.erase(it);
            }
            ev.peer->data = nullptr;
            break;
        }
        case ENET_EVENT_TYPE_NONE:
            break;
        }
    }

    void service(enet_uint32 timeoutMs) {
        if (host == nullptr) {
            return;
        }
        ENetEvent ev;
        // 첫 호출만 기다리고, 그 뒤는 쌓인 것만
        int r = enet_host_service(host, &ev, timeoutMs);
        while (r > 0) {
            handle(ev);
            r = enet_host_service(host, &ev, 0);
        }
    }
};

EnetTransport::EnetTransport(EnetTransportOptions options)
    : m_options(std::move(options)), m_impl(std::make_unique<Impl>()) {
    m_impl->options = &m_options;
}

u32 EnetTransport::enetVersion() noexcept {
    return static_cast<u32>(enet_linked_version());
}

NetworkResult<std::unique_ptr<EnetTransport>> EnetTransport::create(EnetTransportOptions options) {
    if (auto ok = options.validate(); !ok) {
        return std::unexpected(ok.error());
    }
    {
        const std::lock_guard lock(g_initMutex);
        if (g_initCount == 0 && enet_initialize() != 0) {
            return makeNetworkError(NetworkErrorCode::NotInitialized, "ENet initialization failed (socket library)");
        }
        ++g_initCount;
    }
    return std::unique_ptr<EnetTransport>(new EnetTransport(std::move(options)));
}

EnetTransport::~EnetTransport() {
    Impl& im = *m_impl;
    if (im.host != nullptr) {
        drain(300);                 // 끊는 중인 연결이 disconnect 를 실제로 보낼 시간
        enet_host_destroy(im.host); // 남은 peer 는 reset (상대는 시간 초과로 알게 된다)
        im.host = nullptr;
    }
    m_impl.reset();
    const std::lock_guard lock(g_initMutex);
    if (--g_initCount == 0) {
        enet_deinitialize();
    }
}

NetworkStatus EnetTransport::listen(const TransportEndpoint& at, u32 maxConnections) {
    Impl& im = *m_impl;
    if (im.host != nullptr) {
        return makeNetworkError(NetworkErrorCode::AlreadyExists, "this ENet transport already has a host");
    }
    if (maxConnections == 0 || maxConnections > ENET_PROTOCOL_MAXIMUM_PEER_ID) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "maxConnections out of range for ENet");
    }
    auto addr = resolve(at, true);
    if (!addr) {
        return std::unexpected(addr.error());
    }
    im.host = enet_host_create(&*addr, maxConnections, m_options.channels.size(), m_options.incomingBandwidth,
                               m_options.outgoingBandwidth);
    if (im.host == nullptr) {
        return makeNetworkError(NetworkErrorCode::AddressInUse, "could not open the UDP port (already in use?)", at.describe());
    }
    im.configureHost();
    m_boundPort = im.host->address.port;
    return {};
}

NetworkResult<ConnectionId> EnetTransport::connect(const TransportEndpoint& to) {
    Impl& im = *m_impl;
    auto addr = resolve(to, false);
    if (!addr) {
        return std::unexpected(addr.error());
    }
    if (addr->port == 0) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "port 0 is not a connect target", to.describe());
    }
    if (im.host == nullptr) {
        im.host = enet_host_create(nullptr, m_options.maxClientPeers, m_options.channels.size(),
                                   m_options.incomingBandwidth, m_options.outgoingBandwidth);
        if (im.host == nullptr) {
            return makeNetworkError(NetworkErrorCode::SystemError, "could not create the client UDP socket");
        }
        im.configureHost();
    }
    ENetPeer* peer = enet_host_connect(im.host, &*addr, m_options.channels.size(), 0);
    if (peer == nullptr) {
        return makeNetworkError(NetworkErrorCode::ResourceLimitExceeded, "no free ENet peer slot", to.describe());
    }
    if (m_options.connectTimeoutMs != 0) {
        enet_peer_timeout(peer, m_options.timeoutLimit, m_options.connectTimeoutMs, m_options.connectTimeoutMs);
    }
    const ConnectionId id{++im.next};
    setPeerId(peer, id);
    im.conns[id] = Impl::Conn{peer, false, false, {}};
    enet_host_flush(im.host);
    return id;
}

NetworkStatus EnetTransport::send(ConnectionId to, ChannelId channel, std::span<const std::byte> data) {
    if (!m_options.channels.contains(channel)) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument,
                                std::format("channel {} is outside the layout ({} channels)", channel, m_options.channels.size()));
    }
    if (data.size() > m_options.maxPacketSize) {
        return makeNetworkError(NetworkErrorCode::MessageTooLarge,
                                std::format("message of {} bytes exceeds maxPacketSize {}", data.size(), m_options.maxPacketSize));
    }
    Impl& im = *m_impl;
    const auto it = im.conns.find(to);
    if (it == im.conns.end() || it->second.closing || !it->second.connected) {
        return makeNetworkError(NetworkErrorCode::NotConnected, "connection is not established", std::to_string(to.value));
    }
    ENetPacket* packet = enet_packet_create(data.data(), data.size(), packetFlags(m_options.channels.mode(channel)));
    if (packet == nullptr) {
        return makeNetworkError(NetworkErrorCode::OutOfMemory, "enet_packet_create failed");
    }
    if (enet_peer_send(it->second.peer, channel, packet) < 0) {
        enet_packet_destroy(packet);
        return makeNetworkError(NetworkErrorCode::ResourceLimitExceeded, "enet_peer_send refused the packet");
    }
    it->second.stats.bytesSent += data.size();
    ++it->second.stats.packetsSent;
    return {};
}

void EnetTransport::drain(u32 maxMs) {
    Impl& im = *m_impl;
    if (im.host == nullptr) {
        return;
    }
    enet_host_flush(im.host);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(maxMs);
    while (std::chrono::steady_clock::now() < deadline) {
        bool anyClosing = false;
        for (const auto& [id, c] : im.conns) {
            anyClosing = anyClosing || c.closing;
        }
        if (!anyClosing) {
            break;
        }
        im.service(10);
    }
    // 끊는 중 받은 이벤트는 의미가 없다 (끊기가 끝난 연결 · 마지막 패킷)
    std::erase_if(im.queued, [&](const TransportEvent& e) { return !im.conns.contains(e.connection); });
}

void EnetTransport::flush() {
    if (m_impl->host != nullptr) {
        enet_host_flush(m_impl->host);
    }
}

void EnetTransport::poll(std::vector<TransportEvent>& out) {
    Impl& im = *m_impl;
    im.service(0);
    for (auto& e : im.queued) {
        out.push_back(std::move(e));
    }
    im.queued.clear();
}

void EnetTransport::wait(u32 maxMs) {
    Impl& im = *m_impl;
    if (!im.queued.empty()) {
        return;
    }
    if (im.host == nullptr) {
        ITransport::wait(maxMs);
        return;
    }
    im.service(maxMs);
}

void EnetTransport::disconnect(ConnectionId connection, DisconnectReason reason) {
    Impl& im = *m_impl;
    const auto it = im.conns.find(connection);
    if (it == im.conns.end() || it->second.closing) {
        return;
    }
    it->second.closing = true;
    ENetPeer* peer = it->second.peer;
    enet_peer_disconnect_later(peer, static_cast<enet_uint32>(reason));
    if (peer->state == ENET_PEER_STATE_DISCONNECTED) {
        // 아직 연결 전이었다 — ENet 이 바로 reset 했고 이벤트는 오지 않는다
        peer->data = nullptr;
        im.conns.erase(it);
    }
    enet_host_flush(im.host);
}

NetworkStatistics EnetTransport::stats(ConnectionId connection) const {
    const Impl& im = *m_impl;
    const auto it = im.conns.find(connection);
    if (it == im.conns.end()) {
        return {};
    }
    NetworkStatistics s = it->second.stats;
    const ENetPeer* peer = it->second.peer;
    s.rttMs = static_cast<f32>(peer->roundTripTime);
    s.rttVarianceMs = static_cast<f32>(peer->roundTripTimeVariance);
    s.packetLoss = static_cast<f32>(peer->packetLoss) / static_cast<f32>(ENET_PEER_PACKET_LOSS_SCALE);
    return s;
}

std::optional<TransportEndpoint> EnetTransport::remoteEndpoint(ConnectionId connection) const {
    const Impl& im = *m_impl;
    const auto it = im.conns.find(connection);
    if (it == im.conns.end()) {
        return std::nullopt;
    }
    char text[64] = {};
    if (enet_address_get_host_ip(&it->second.peer->address, text, sizeof(text)) != 0) {
        return std::nullopt;
    }
    return TransportEndpoint{text, it->second.peer->address.port};
}

TransportCapabilities EnetTransport::capabilities() const noexcept {
    TransportCapabilities c;
    c.reliable = true;
    c.unreliable = true;
    c.orderedDelivery = true;
    c.fragmentation = true;
    c.encryption = false;
    c.crossProcess = true;
    c.ipv6 = false;
    c.maxMessageSize = m_options.maxPacketSize;
    c.maxChannels = ENET_PROTOCOL_MAXIMUM_CHANNEL_COUNT;
    return c;
}

} // namespace nexoryta
