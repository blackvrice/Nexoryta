#include <nexoryta/session/SessionManager.hpp>

#include <algorithm>
#include <chrono>
#include <iterator>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

namespace {

i64 toMicros(std::chrono::milliseconds ms) noexcept {
    return static_cast<i64>(ms.count()) * 1000;
}

} // namespace

std::string_view sessionStateName(SessionState s) noexcept {
    switch (s) {
    case SessionState::Connecting: return "connecting";
    case SessionState::Handshaking: return "handshaking";
    case SessionState::Active: return "active";
    }
    return "unknown";
}

NetworkStatus SessionManagerOptions::validate() const {
    if (auto ok = limits.validate(); !ok) {
        return ok;
    }
    if (limits.handshakeTimeout.count() <= 0 || limits.idleTimeout.count() <= 0) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "session timeouts must be positive");
    }
    if (extraTransportSlots > 4096) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "extraTransportSlots is unreasonably large");
    }
    return {};
}

SessionManager::SessionManager(ITransport& transport, SessionManagerOptions options)
    : m_transport(&transport), m_options(std::move(options)) {}

NetworkResult<SessionManager> SessionManager::create(ITransport& transport, SessionManagerOptions options) {
    if (auto ok = options.validate(); !ok) {
        return std::unexpected(ok.error());
    }
    return SessionManager(transport, std::move(options));
}

NetworkStatus SessionManager::listen(const TransportEndpoint& at) {
    const u64 slots = u64{m_options.limits.maxConnections} + m_options.extraTransportSlots;
    return m_transport->listen(at, static_cast<u32>(std::min<u64>(slots, 0xFFFF'FFFFu)));
}

NetworkResult<SessionId> SessionManager::connect(const TransportEndpoint& to, NetworkTimestamp now) {
    auto conn = m_transport->connect(to);
    if (!conn) {
        return std::unexpected(conn.error());
    }
    const SessionId id{m_nextSession++};
    Entry e;
    e.info.id = id;
    e.info.connection = *conn;
    e.info.state = SessionState::Connecting;
    e.info.incoming = false;
    e.info.remoteHost = to.host;
    e.info.createdAt = now;
    e.info.connectedAt = now;
    e.info.lastReceivedAt = now;
    e.windowStart = now;
    m_byConnection[*conn] = id;
    m_sessions.emplace(id, std::move(e));
    return id;
}

usize SessionManager::countState(SessionState s) const noexcept {
    usize n = 0;
    for (const auto& [id, e] : m_sessions) {
        n += e.info.state == s ? 1 : 0;
    }
    return n;
}

usize SessionManager::countHost(const std::string& host) const noexcept {
    usize n = 0;
    for (const auto& [id, e] : m_sessions) {
        n += (e.info.state != SessionState::Connecting && e.info.remoteHost == host) ? 1u : 0u;
    }
    return n;
}

void SessionManager::onConnected(ConnectionId connection, NetworkTimestamp now, std::vector<SessionEvent>& out) {
    if (const auto known = m_byConnection.find(connection); known != m_byConnection.end()) {
        // 이쪽이 건 연결
        auto it = m_sessions.find(known->second);
        if (it == m_sessions.end() || it->second.info.state != SessionState::Connecting) {
            return;
        }
        Entry& e = it->second;
        e.info.state = SessionState::Handshaking;
        e.info.connectedAt = now;
        e.info.lastReceivedAt = now;
        e.windowStart = now;
        ++m_stats.opened;
        SessionEvent ev;
        ev.type = SessionEvent::Type::Opened;
        ev.session = e.info.id;
        ev.state = SessionState::Handshaking;
        out.push_back(std::move(ev));
        return;
    }

    // 들어온 연결 — 상한 검사
    const NetworkLimits& lim = m_options.limits;
    const usize live = countState(SessionState::Handshaking) + countState(SessionState::Active);
    if (live >= lim.maxConnections || countState(SessionState::Handshaking) >= lim.maxPendingHandshakes) {
        ++m_stats.rejectedFull;
        m_transport->disconnect(connection, DisconnectReason::ServerFull);
        return;
    }
    std::string host;
    if (auto ep = m_transport->remoteEndpoint(connection)) {
        host = std::move(ep->host);
    }
    if (!host.empty() && countHost(host) >= lim.maxConnectionsPerAddress) {
        ++m_stats.rejectedPerAddress;
        m_transport->disconnect(connection, DisconnectReason::Rejected);
        return;
    }

    const SessionId id{m_nextSession++};
    Entry e;
    e.info.id = id;
    e.info.connection = connection;
    e.info.state = SessionState::Handshaking;
    e.info.incoming = true;
    e.info.remoteHost = std::move(host);
    e.info.createdAt = now;
    e.info.connectedAt = now;
    e.info.lastReceivedAt = now;
    e.windowStart = now;
    m_byConnection[connection] = id;
    m_sessions.emplace(id, std::move(e));
    ++m_stats.opened;
    SessionEvent ev;
    ev.type = SessionEvent::Type::Opened;
    ev.session = id;
    ev.state = SessionState::Handshaking;
    out.push_back(std::move(ev));
}

void SessionManager::onReceived(TransportEvent& tev, NetworkTimestamp now, std::vector<SessionEvent>& out) {
    const auto known = m_byConnection.find(tev.connection);
    if (known == m_byConnection.end()) {
        return; // 이미 끊은 연결의 늦은 메시지
    }
    auto it = m_sessions.find(known->second);
    if (it == m_sessions.end() || it->second.info.state == SessionState::Connecting) {
        return;
    }
    Entry& e = it->second;
    const NetworkLimits& lim = m_options.limits;
    if (tev.data.size() > lim.maxMessageSize) {
        ++m_stats.protocolViolations;
        closeWithEvent(it, DisconnectReason::ProtocolError, out);
        return;
    }
    if (lim.maxPacketsPerSecond != 0) {
        if (now.microseconds - e.windowStart.microseconds >= 1'000'000) {
            e.windowStart = now;
            e.windowCount = 0;
        }
        if (++e.windowCount > lim.maxPacketsPerSecond) {
            ++m_stats.protocolViolations;
            closeWithEvent(it, DisconnectReason::ProtocolError, out);
            return;
        }
    }
    e.info.lastReceivedAt = now;
    ++e.info.messagesReceived;
    e.info.bytesReceived += tev.data.size();
    SessionEvent ev;
    ev.type = SessionEvent::Type::Message;
    ev.session = e.info.id;
    ev.state = e.info.state;
    ev.channel = tev.channel;
    ev.data = std::move(tev.data);
    out.push_back(std::move(ev));
}

void SessionManager::onDisconnected(const TransportEvent& tev, std::vector<SessionEvent>& out) {
    const auto known = m_byConnection.find(tev.connection);
    if (known == m_byConnection.end()) {
        return;
    }
    const auto it = m_sessions.find(known->second);
    m_byConnection.erase(known);
    if (it == m_sessions.end()) {
        return;
    }
    ++m_stats.closedByPeer;
    SessionEvent ev;
    ev.type = SessionEvent::Type::Closed;
    ev.session = it->first;
    ev.state = it->second.info.state;
    ev.reason = tev.reason;
    ev.closedLocally = false;
    out.push_back(std::move(ev));
    m_sessions.erase(it);
}

void SessionManager::closeWithEvent(std::map<SessionId, Entry>::iterator it, DisconnectReason reason,
                                    std::vector<SessionEvent>& out) {
    SessionEvent ev;
    ev.type = SessionEvent::Type::Closed;
    ev.session = it->first;
    ev.state = it->second.info.state;
    ev.reason = reason;
    ev.closedLocally = true;
    out.push_back(std::move(ev));
    const ConnectionId conn = it->second.info.connection;
    m_byConnection.erase(conn);
    m_sessions.erase(it);
    m_transport->disconnect(conn, reason);
}

void SessionManager::checkTimeouts(NetworkTimestamp now, std::vector<SessionEvent>& out) {
    const i64 handshake = toMicros(m_options.limits.handshakeTimeout);
    const i64 idle = toMicros(m_options.limits.idleTimeout);
    for (auto it = m_sessions.begin(); it != m_sessions.end();) {
        const auto next = std::next(it);
        const SessionInfo& info = it->second.info;
        switch (info.state) {
        case SessionState::Connecting:
            if (now.microseconds - info.createdAt.microseconds > handshake) {
                ++m_stats.handshakeTimeouts;
                closeWithEvent(it, DisconnectReason::ConnectFailed, out);
            }
            break;
        case SessionState::Handshaking:
            if (now.microseconds - info.connectedAt.microseconds > handshake) {
                ++m_stats.handshakeTimeouts;
                closeWithEvent(it, DisconnectReason::Rejected, out);
            }
            break;
        case SessionState::Active:
            if (now.microseconds - info.lastReceivedAt.microseconds > idle) {
                ++m_stats.idleTimeouts;
                closeWithEvent(it, DisconnectReason::Timeout, out);
            }
            break;
        }
        it = next;
    }
}

void SessionManager::update(NetworkTimestamp now, std::vector<SessionEvent>& out) {
    m_events.clear();
    m_transport->poll(m_events);
    for (TransportEvent& tev : m_events) {
        switch (tev.type) {
        case TransportEvent::Type::Connected: onConnected(tev.connection, now, out); break;
        case TransportEvent::Type::Received: onReceived(tev, now, out); break;
        case TransportEvent::Type::Disconnected: onDisconnected(tev, out); break;
        }
    }
    m_events.clear();
    checkTimeouts(now, out);
}

NetworkStatus SessionManager::accept(SessionId session) {
    const auto it = m_sessions.find(session);
    if (it == m_sessions.end()) {
        return makeNetworkError(NetworkErrorCode::NotFound, "unknown session", std::to_string(session.value));
    }
    if (it->second.info.state != SessionState::Handshaking) {
        return makeNetworkError(NetworkErrorCode::InvalidState, "only a handshaking session can be accepted",
                                std::string(sessionStateName(it->second.info.state)));
    }
    it->second.info.state = SessionState::Active;
    ++m_stats.accepted;
    return {};
}

void SessionManager::close(SessionId session, DisconnectReason reason) {
    const auto it = m_sessions.find(session);
    if (it == m_sessions.end()) {
        return;
    }
    const ConnectionId conn = it->second.info.connection;
    m_byConnection.erase(conn);
    m_sessions.erase(it);
    m_transport->disconnect(conn, reason);
}

void SessionManager::closeAll(DisconnectReason reason) {
    for (const auto& [id, e] : m_sessions) {
        m_transport->disconnect(e.info.connection, reason);
    }
    m_sessions.clear();
    m_byConnection.clear();
}

NetworkStatus SessionManager::send(SessionId session, ChannelId channel, std::span<const std::byte> data) {
    const auto it = m_sessions.find(session);
    if (it == m_sessions.end()) {
        return makeNetworkError(NetworkErrorCode::NotFound, "unknown session", std::to_string(session.value));
    }
    if (it->second.info.state == SessionState::Connecting) {
        return makeNetworkError(NetworkErrorCode::NotConnected, "session is still connecting");
    }
    return m_transport->send(it->second.info.connection, channel, data);
}

usize SessionManager::broadcast(ChannelId channel, std::span<const std::byte> data) {
    usize failed = 0;
    for (const auto& [id, e] : m_sessions) {
        if (e.info.state == SessionState::Active && !m_transport->send(e.info.connection, channel, data)) {
            ++failed;
        }
    }
    return failed;
}

const SessionInfo* SessionManager::find(SessionId session) const noexcept {
    const auto it = m_sessions.find(session);
    return it == m_sessions.end() ? nullptr : &it->second.info;
}

std::optional<SessionId> SessionManager::sessionOf(ConnectionId connection) const noexcept {
    const auto it = m_byConnection.find(connection);
    if (it == m_byConnection.end()) {
        return std::nullopt;
    }
    return it->second;
}

std::vector<SessionId> SessionManager::sessions() const {
    std::vector<SessionId> ids;
    ids.reserve(m_sessions.size());
    for (const auto& [id, e] : m_sessions) {
        ids.push_back(id);
    }
    return ids;
}

SessionManagerStats SessionManager::stats() const noexcept {
    SessionManagerStats s = m_stats;
    s.connecting = countState(SessionState::Connecting);
    s.handshaking = countState(SessionState::Handshaking);
    s.active = countState(SessionState::Active);
    return s;
}

} // namespace nexoryta
