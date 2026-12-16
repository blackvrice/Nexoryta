#include <nexoryta/session/ConnectionPolicy.hpp>

#include <algorithm>
#include <cmath>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

NetworkStatus ReconnectPolicy::validate() const {
    if (initialDelay.count() <= 0) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "initialDelay must be positive");
    }
    if (maxDelay < initialDelay) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "maxDelay must be >= initialDelay");
    }
    if (backoffMultiplier < 1.0 || !std::isfinite(backoffMultiplier)) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "backoffMultiplier must be >= 1.0");
    }
    if (jitterRatio < 0.0 || jitterRatio > 1.0 || !std::isfinite(jitterRatio)) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "jitterRatio must be in [0.0, 1.0]");
    }
    return {};
}

std::optional<std::chrono::milliseconds> ReconnectPolicy::nextDelay(u32 attempt,
                                                                    axiontela::random::CounterRng& rng) const noexcept {
    if (!enabled) {
        return std::nullopt;
    }
    if (maxRetries > 0 && attempt >= maxRetries) {
        return std::nullopt;
    }
    const f64 base = static_cast<f64>(initialDelay.count()) * std::pow(backoffMultiplier, static_cast<f64>(attempt));
    const f64 capped = std::min(base, static_cast<f64>(maxDelay.count()));
    f64 result = capped;
    if (jitterRatio > 0.0) {
        // [-1, +1] 균등 난수
        const f64 unit = static_cast<f64>(rng.nextU64() >> 11) * (1.0 / 9007199254740992.0);
        const f64 factor = 1.0 + (unit * 2.0 - 1.0) * jitterRatio;
        result = std::max(1.0, capped * factor);
    }
    return std::chrono::milliseconds{static_cast<i64>(std::llround(result))};
}

HeartbeatTracker::HeartbeatTracker(std::chrono::milliseconds interval, std::chrono::milliseconds timeout,
                                   NetworkTimestamp now) noexcept
    : m_interval(interval), m_timeout(timeout), m_lastReceived(now), m_lastSent(now) {}

bool HeartbeatTracker::shouldSendHeartbeat(NetworkTimestamp now) const noexcept {
    if (m_interval.count() <= 0) {
        return false;
    }
    return (now.microseconds - m_lastSent.microseconds) >= m_interval.count() * 1000;
}

bool HeartbeatTracker::isTimedOut(NetworkTimestamp now) const noexcept {
    if (m_timeout.count() <= 0) {
        return false;
    }
    return (now.microseconds - m_lastReceived.microseconds) >= m_timeout.count() * 1000;
}

NetworkResult<ConnectionId> ConnectionRegistry::registerConnection(std::string remoteAddress, NetworkTimestamp now,
                                                                   ConnectionState initial) {
    if (m_records.size() >= m_maxConnections) {
        return makeNetworkError(NetworkErrorCode::ResourceLimitExceeded, "ConnectionRegistry limit exceeded");
    }
    const ConnectionId id{m_nextId++};
    ConnectionRecord rec;
    rec.id = id;
    rec.state = initial;
    rec.remoteAddress = std::move(remoteAddress);
    rec.createdAt = now;
    rec.lastActivityAt = now;
    m_records.emplace(id, std::move(rec));
    return id;
}

NetworkStatus ConnectionRegistry::setState(ConnectionId id, ConnectionState state, NetworkTimestamp now) {
    auto it = m_records.find(id);
    if (it == m_records.end()) {
        return makeNetworkError(NetworkErrorCode::NotFound, "connection not found in registry");
    }
    it->second.state = state;
    it->second.lastActivityAt = now;
    return {};
}

NetworkStatus ConnectionRegistry::touchActivity(ConnectionId id, NetworkTimestamp now) {
    auto it = m_records.find(id);
    if (it == m_records.end()) {
        return makeNetworkError(NetworkErrorCode::NotFound, "connection not found in registry");
    }
    it->second.lastActivityAt = now;
    return {};
}

NetworkStatus ConnectionRegistry::updateStats(ConnectionId id, const NetworkStatistics& stats) {
    auto it = m_records.find(id);
    if (it == m_records.end()) {
        return makeNetworkError(NetworkErrorCode::NotFound, "connection not found in registry");
    }
    it->second.stats = stats;
    return {};
}

bool ConnectionRegistry::unregister(ConnectionId id) {
    return m_records.erase(id) > 0;
}

const ConnectionRecord* ConnectionRegistry::find(ConnectionId id) const noexcept {
    auto it = m_records.find(id);
    return it == m_records.end() ? nullptr : &it->second;
}

std::vector<ConnectionId> ConnectionRegistry::findIdleConnections(NetworkTimestamp now,
                                                                  std::chrono::milliseconds idleTimeout) const {
    std::vector<ConnectionId> idle;
    if (idleTimeout.count() <= 0) {
        return idle;
    }
    const i64 thresholdUs = idleTimeout.count() * 1000;
    for (const auto& [id, rec] : m_records) {
        if ((now.microseconds - rec.lastActivityAt.microseconds) >= thresholdUs) {
            idle.push_back(id);
        }
    }
    return idle;
}

} // namespace nexoryta
