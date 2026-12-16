#pragma once
// 연결 수명 · 재접속 백오프 · 하트비트 · 연결 레지스트리 (Session 모듈 확장).
//
// - 기존 SessionManager (ITransport 위 핸드셰이크/세션 관리) 와 역할을 분리하여 중복을 피한다.
// - 재접속은 정책 (ReconnectPolicy) 으로 제공하며, 기본값은 비활성화 (enabled = false) 이다.
// - 게임 로그인 · 사용자 인증 · 매치메이킹은 상위 애플리케이션에서 담당한다.

#include <chrono>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <axiontela/random/CounterRng.hpp>

#include <nexoryta/base/Error.hpp>
#include <nexoryta/base/Ids.hpp>
#include <nexoryta/base/Options.hpp>
#include <nexoryta/base/Statistics.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

// 지수 백오프 + 지터 기반 재접속 정책
struct ReconnectPolicy {
    bool enabled = false; // 기본 비활성: 상위 애플리케이션이 명시적으로 켠다
    std::chrono::milliseconds initialDelay{500};
    std::chrono::milliseconds maxDelay{30'000};
    f64 backoffMultiplier = 2.0;
    f64 jitterRatio = 0.2; // ±20% 지터 (0..1)
    u32 maxRetries = 5;    // 0 = 무제한 재시도

    [[nodiscard]] NetworkStatus validate() const;
    // attempt = 0, 1, 2, ... 에 대한 다음 대기 시간. maxRetries 초과 또는 비활성이면 nullopt
    [[nodiscard]] std::optional<std::chrono::milliseconds> nextDelay(u32 attempt,
                                                                     axiontela::random::CounterRng& rng) const noexcept;
};

// 하트비트 · 유휴 시간 초과 추적기 (단조 시각 기반, 결정론적 테스트 가능)
class HeartbeatTracker {
public:
    HeartbeatTracker(std::chrono::milliseconds interval, std::chrono::milliseconds timeout,
                     NetworkTimestamp now) noexcept;

    void onActivityReceived(NetworkTimestamp now) noexcept { m_lastReceived = now; }
    void onHeartbeatSent(NetworkTimestamp now) noexcept { m_lastSent = now; }

    [[nodiscard]] bool shouldSendHeartbeat(NetworkTimestamp now) const noexcept;
    [[nodiscard]] bool isTimedOut(NetworkTimestamp now) const noexcept;
    [[nodiscard]] NetworkTimestamp lastReceived() const noexcept { return m_lastReceived; }

private:
    std::chrono::milliseconds m_interval;
    std::chrono::milliseconds m_timeout;
    NetworkTimestamp m_lastReceived;
    NetworkTimestamp m_lastSent;
};

struct ConnectionRecord {
    ConnectionId id{};
    ConnectionState state = ConnectionState::Disconnected;
    std::string remoteAddress;
    NetworkTimestamp createdAt{};
    NetworkTimestamp lastActivityAt{};
    u32 reconnectAttempts = 0;
    NetworkStatistics stats{};
};

// 범용 연결 레지스트리 (최대 연결 수 상한 · 유휴 연결 스캔 · 상태 추적)
class ConnectionRegistry {
public:
    explicit ConnectionRegistry(u32 maxConnections = 1024) noexcept : m_maxConnections(maxConnections) {}

    [[nodiscard]] NetworkResult<ConnectionId> registerConnection(std::string remoteAddress, NetworkTimestamp now,
                                                                 ConnectionState initial = ConnectionState::Connecting);
    [[nodiscard]] NetworkStatus setState(ConnectionId id, ConnectionState state, NetworkTimestamp now);
    [[nodiscard]] NetworkStatus touchActivity(ConnectionId id, NetworkTimestamp now);
    [[nodiscard]] NetworkStatus updateStats(ConnectionId id, const NetworkStatistics& stats);
    bool unregister(ConnectionId id);

    [[nodiscard]] const ConnectionRecord* find(ConnectionId id) const noexcept;
    // idleTimeout 이상 활동이 없는 연결 ID 목록을 반환한다
    [[nodiscard]] std::vector<ConnectionId> findIdleConnections(NetworkTimestamp now,
                                                                std::chrono::milliseconds idleTimeout) const;

    [[nodiscard]] usize count() const noexcept { return m_records.size(); }
    [[nodiscard]] u32 maxConnections() const noexcept { return m_maxConnections; }
    void clear() noexcept { m_records.clear(); }

private:
    u32 m_maxConnections = 1024;
    u32 m_nextId = 1;
    std::unordered_map<ConnectionId, ConnectionRecord> m_records;
};

} // namespace nexoryta
