// 출처: Genesyra network/transport/LoopbackTransport.cpp — 이벤트 순서 · 통계 · 끊기 규칙은 그대로다.
// 바뀐 점: 채널 번호 검사 (레이아웃 밖 → InvalidArgument), 메시지 크기 상한, send 의 결과, remoteEndpoint.
#include <nexoryta/transport/LoopbackTransport.hpp>

#include <axiontela/diagnostics/Assert.hpp>

#include <chrono>
#include <format>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

LoopbackNetwork::~LoopbackNetwork() {
    AXIONTELA_ASSERT(m_transports == 0, "LoopbackNetwork destroyed before its LoopbackTransports");
}

LoopbackTransport::LoopbackTransport(LoopbackNetwork& network, LoopbackOptions options)
    : m_network(network), m_options(std::move(options)) {
    AXIONTELA_ASSERT(m_options.channels.validate().has_value(), "LoopbackTransport: invalid channel layout");
    const std::lock_guard lock(m_network.m_mutex);
    ++m_network.m_transports;
}

LoopbackTransport::~LoopbackTransport() {
    const std::lock_guard lock(m_network.m_mutex);
    if (m_listening) {
        m_network.m_listeners.erase(m_listenName);
    }
    for (auto& [id, link] : m_links) {
        link.peer->m_links.erase(link.peerConnection);
        TransportEvent ev;
        ev.type = TransportEvent::Type::Disconnected;
        ev.connection = link.peerConnection;
        ev.reason = DisconnectReason::Timeout;
        link.peer->pushLocked(std::move(ev));
    }
    m_links.clear();
    --m_network.m_transports;
}

NetworkStatus LoopbackTransport::listen(const TransportEndpoint& at, u32 maxConnections) {
    const std::lock_guard lock(m_network.m_mutex);
    if (m_listening) {
        return makeNetworkError(NetworkErrorCode::AlreadyExists, "already listening", m_listenName);
    }
    if (at.host.empty()) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "loopback listen name is empty");
    }
    if (!m_network.m_listeners.emplace(at.host, this).second) {
        return makeNetworkError(NetworkErrorCode::AddressInUse, "another loopback transport listens on this name", at.host);
    }
    m_listenName = at.host;
    m_port = at.port;
    m_listening = true;
    m_maxConnections = maxConnections;
    return {};
}

NetworkResult<ConnectionId> LoopbackTransport::connect(const TransportEndpoint& to) {
    const std::lock_guard lock(m_network.m_mutex);
    const ConnectionId mine = allocateLocked();
    const auto it = m_network.m_listeners.find(to.host);
    auto fail = [&](DisconnectReason reason) {
        TransportEvent ev;
        ev.type = TransportEvent::Type::Disconnected;
        ev.connection = mine;
        ev.reason = reason;
        pushLocked(std::move(ev));
    };
    if (it == m_network.m_listeners.end() || it->second == this) {
        fail(DisconnectReason::ConnectFailed);
        return mine;
    }
    LoopbackTransport& server = *it->second;
    if (server.m_links.size() >= server.m_maxConnections) {
        fail(DisconnectReason::ServerFull);
        return mine;
    }
    const ConnectionId theirs = server.allocateLocked();
    m_links[mine] = Link{&server, theirs, {}, server.m_listenName};
    server.m_links[theirs] = Link{this, mine, {}, m_listening ? m_listenName : std::string("loopback-client")};
    TransportEvent a;
    a.type = TransportEvent::Type::Connected;
    a.connection = mine;
    pushLocked(std::move(a));
    TransportEvent b;
    b.type = TransportEvent::Type::Connected;
    b.connection = theirs;
    server.pushLocked(std::move(b));
    return mine;
}

NetworkStatus LoopbackTransport::send(ConnectionId to, ChannelId channel, std::span<const std::byte> data) {
    if (!m_options.channels.contains(channel)) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument,
                                std::format("channel {} is outside the layout ({} channels)", channel, m_options.channels.size()));
    }
    if (data.size() > m_options.maxMessageSize) {
        return makeNetworkError(NetworkErrorCode::MessageTooLarge,
                                std::format("message of {} bytes exceeds {}", data.size(), m_options.maxMessageSize));
    }
    const std::lock_guard lock(m_network.m_mutex);
    const auto it = m_links.find(to);
    if (it == m_links.end()) {
        return makeNetworkError(NetworkErrorCode::NotConnected, "no such connection", std::to_string(to.value));
    }
    Link& link = it->second;
    link.stats.bytesSent += data.size();
    ++link.stats.packetsSent;
    auto& peerLink = link.peer->m_links.at(link.peerConnection);
    peerLink.stats.bytesReceived += data.size();
    ++peerLink.stats.packetsReceived;
    TransportEvent ev;
    ev.type = TransportEvent::Type::Received;
    ev.connection = link.peerConnection;
    ev.channel = channel;
    ev.data.assign(data.begin(), data.end());
    link.peer->pushLocked(std::move(ev));
    return {};
}

void LoopbackTransport::poll(std::vector<TransportEvent>& out) {
    const std::lock_guard lock(m_network.m_mutex);
    for (auto& ev : m_inbox) {
        out.push_back(std::move(ev));
    }
    m_inbox.clear();
}

void LoopbackTransport::wait(u32 maxMs) {
    std::unique_lock lock(m_network.m_mutex);
    m_inboxReady.wait_for(lock, std::chrono::milliseconds(maxMs), [&] { return !m_inbox.empty(); });
}

void LoopbackTransport::disconnect(ConnectionId connection, DisconnectReason reason) {
    const std::lock_guard lock(m_network.m_mutex);
    const auto it = m_links.find(connection);
    if (it == m_links.end()) {
        return;
    }
    const Link link = it->second;
    m_links.erase(it);
    link.peer->m_links.erase(link.peerConnection);
    TransportEvent ev;
    ev.type = TransportEvent::Type::Disconnected;
    ev.connection = link.peerConnection;
    ev.reason = reason;
    link.peer->pushLocked(std::move(ev));
}

void LoopbackTransport::severAll() {
    const std::lock_guard lock(m_network.m_mutex);
    for (const auto& [id, link] : m_links) {
        link.peer->m_links.erase(link.peerConnection);
        for (auto [who, conn] : {std::pair{link.peer, link.peerConnection}, std::pair{this, id}}) {
            TransportEvent ev;
            ev.type = TransportEvent::Type::Disconnected;
            ev.connection = conn;
            ev.reason = DisconnectReason::Timeout;
            who->pushLocked(std::move(ev));
        }
    }
    m_links.clear();
}

NetworkStatistics LoopbackTransport::stats(ConnectionId connection) const {
    const std::lock_guard lock(m_network.m_mutex);
    const auto it = m_links.find(connection);
    return it == m_links.end() ? NetworkStatistics{} : it->second.stats;
}

std::optional<TransportEndpoint> LoopbackTransport::remoteEndpoint(ConnectionId connection) const {
    const std::lock_guard lock(m_network.m_mutex);
    const auto it = m_links.find(connection);
    if (it == m_links.end()) {
        return std::nullopt;
    }
    return TransportEndpoint{it->second.peerName, 0};
}

TransportCapabilities LoopbackTransport::capabilities() const noexcept {
    TransportCapabilities c;
    c.reliable = true;
    c.unreliable = true; // 비신뢰 채널을 받아들이지만 잃지 않고 전달한다 (더 강한 보장)
    c.orderedDelivery = true;
    c.fragmentation = true;
    c.encryption = false;
    c.crossProcess = false;
    c.ipv6 = false;
    c.maxMessageSize = m_options.maxMessageSize;
    c.maxChannels = kMaxChannels;
    return c;
}

usize LoopbackTransport::openConnections() const {
    const std::lock_guard lock(m_network.m_mutex);
    return m_links.size();
}

void LoopbackTransport::pushLocked(TransportEvent event) {
    m_inbox.push_back(std::move(event));
    m_inboxReady.notify_one();
}

} // namespace nexoryta
