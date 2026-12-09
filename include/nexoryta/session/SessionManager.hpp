#pragma once
// 세션 관리 (Session 모듈) — ITransport 위에서 연결의 수명 · 상한 · 시간 초과를 지킨다.
// 출처: Genesyra network/server/ServerHost 의 Net 절반 중 게임과 무관한 부분 (연결 표 · 가득 참 거절 · 핸드셰이크 시간
// 초과 · 여분 슬롯 "maxClients + 4") 을 일반화했다. 메시지의 의미 (Hello · Auth · Welcome) 는 응용이 정한다.
//
// 상태
//   Connecting   connect() 뒤, 전송 계층의 Connected 전 (클라이언트 쪽). handshakeTimeout 이 지나면 ConnectFailed
//   Handshaking  전송 계층이 연결됨 — 응용이 accept() 하거나 reject() 할 때까지. handshakeTimeout 이 지나면 Rejected 로 끊김
//   Active       accept() 뒤. idleTimeout 동안 아무것도 받지 못하면 Timeout 으로 끊김
// 상한 (NetworkLimits)
//   maxConnections            Handshaking + Active 수. 넘친 접속은 ServerFull 로 끊는다
//   maxPendingHandshakes      Handshaking 수. 넘친 접속은 ServerFull
//   maxConnectionsPerAddress  같은 원격 host 의 Handshaking + Active 수. 넘치면 Rejected
//   maxMessageSize            받은 메시지 하나. 넘치면 ProtocolError 로 끊는다
//   maxPacketsPerSecond       연결별 1 초 창의 받은 메시지 수 (0 = 검사 안 함). 넘치면 ProtocolError
// listen 은 전송 계층에 maxConnections + extraTransportSlots 를 준다 — 넘친 접속도 일단 받아 ServerFull 을 이유로 알려 준다
// (Genesyra 와 같다). 시간은 update(now) 로 넣는다 — 시험은 손으로 만든 시각으로 결정적으로 돈다.
//
// 이벤트: 상대가 끊었거나 이 관리자가 상한 · 시간 초과로 끊으면 Closed 를 낸다. 응용이 close() · reject() 로 끊은 것은
// 이벤트를 내지 않는다 (응용이 이미 안다).
// 스레드 안전: 없음 — 한 스레드 (보통 I/O 스레드) 가 update · send · accept 를 모두 부른다. transport 도 그 스레드 것.

#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <nexoryta/base/Ids.hpp>
#include <nexoryta/base/Options.hpp>
#include <nexoryta/base/Statistics.hpp>
#include <nexoryta/transport/Transport.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

enum class SessionState : u8 { Connecting, Handshaking, Active };
[[nodiscard]] std::string_view sessionStateName(SessionState s) noexcept;

struct SessionManagerOptions {
    NetworkLimits limits;
    u32 extraTransportSlots = 4; // listen 에 더 주는 슬롯 (ServerFull 을 알려 줄 자리)

    [[nodiscard]] NetworkStatus validate() const;
};

struct SessionInfo {
    SessionId id;
    ConnectionId connection;
    SessionState state = SessionState::Connecting;
    bool incoming = false;        // listen 으로 들어온 연결
    std::string remoteHost;       // 전송 계층이 아는 상대 host (모르면 빈 문자열)
    NetworkTimestamp createdAt;   // connect · 들어온 시각
    NetworkTimestamp connectedAt; // 전송 계층이 연결된 시각 (Connecting 이면 createdAt)
    NetworkTimestamp lastReceivedAt;
    u64 messagesReceived = 0;
    u64 bytesReceived = 0;
};

struct SessionEvent {
    enum class Type : u8 {
        Opened,  // 전송 계층이 연결됨 → Handshaking. 응용이 핸드셰이크를 시작한다
        Message, // 받은 메시지 (Handshaking · Active)
        Closed,  // 끊김 — reason 이 이유, closedLocally = 이 관리자가 끊었다 (상한 · 시간 초과)
    };
    Type type = Type::Message;
    SessionId session;
    SessionState state = SessionState::Handshaking; // 이벤트 때의 상태 (Closed 는 끊기 전 상태)
    ChannelId channel = 0;
    DisconnectReason reason = DisconnectReason::None;
    bool closedLocally = false;
    std::vector<std::byte> data;
};

struct SessionManagerStats {
    usize connecting = 0;
    usize handshaking = 0;
    usize active = 0;
    u64 opened = 0;              // Opened 이벤트 수
    u64 accepted = 0;            // accept() 수
    u64 rejectedFull = 0;        // maxConnections · maxPendingHandshakes
    u64 rejectedPerAddress = 0;
    u64 handshakeTimeouts = 0;   // Handshaking · Connecting 시간 초과
    u64 idleTimeouts = 0;
    u64 protocolViolations = 0;  // maxMessageSize · maxPacketsPerSecond
    u64 closedByPeer = 0;
};

class SessionManager {
public:
    // transport 는 SessionManager 보다 오래 살아야 한다. 옵션이 틀리면 create 가 InvalidArgument
    [[nodiscard]] static NetworkResult<SessionManager> create(ITransport& transport, SessionManagerOptions options = {});

    [[nodiscard]] NetworkStatus listen(const TransportEndpoint& at);
    // 접속 시작 — Connecting 세션. 전송 계층이 연결되면 Opened
    [[nodiscard]] NetworkResult<SessionId> connect(const TransportEndpoint& to, NetworkTimestamp now);

    // 전송 계층의 이벤트를 받아 세션 이벤트로 바꾸고 상한 · 시간 초과를 검사한다. 이벤트는 out 뒤에 붙는다
    void update(NetworkTimestamp now, std::vector<SessionEvent>& out);

    // Handshaking → Active. 다른 상태 · 모르는 세션이면 InvalidState · NotFound
    [[nodiscard]] NetworkStatus accept(SessionId session);
    // 끊는다 (이벤트 없음). reject 는 reason = Rejected 인 close. 모르는 세션이면 아무것도 하지 않는다
    void reject(SessionId session) { close(session, DisconnectReason::Rejected); }
    void close(SessionId session, DisconnectReason reason);
    // 모든 세션을 끊는다 (이벤트 없음) — 서버 종료
    void closeAll(DisconnectReason reason = DisconnectReason::ServerShutdown);

    // Handshaking · Active 에만 보낸다 (Connecting 이면 NotConnected, 모르면 NotFound)
    [[nodiscard]] NetworkStatus send(SessionId session, ChannelId channel, std::span<const std::byte> data);
    // Active 인 모두에게. 실패한 세션 수를 돌려준다 (그 세션은 끊지 않는다)
    usize broadcast(ChannelId channel, std::span<const std::byte> data);

    [[nodiscard]] const SessionInfo* find(SessionId session) const noexcept;
    [[nodiscard]] std::optional<SessionId> sessionOf(ConnectionId connection) const noexcept;
    [[nodiscard]] std::vector<SessionId> sessions() const;
    [[nodiscard]] SessionManagerStats stats() const noexcept;
    [[nodiscard]] const SessionManagerOptions& options() const noexcept { return m_options; }
    [[nodiscard]] ITransport& transport() noexcept { return *m_transport; }

private:
    SessionManager(ITransport& transport, SessionManagerOptions options);

    struct Entry {
        SessionInfo info;
        NetworkTimestamp windowStart;
        u32 windowCount = 0;
    };
    void onConnected(ConnectionId connection, NetworkTimestamp now, std::vector<SessionEvent>& out);
    void onReceived(TransportEvent& ev, NetworkTimestamp now, std::vector<SessionEvent>& out);
    void onDisconnected(const TransportEvent& ev, std::vector<SessionEvent>& out);
    void closeWithEvent(std::map<SessionId, Entry>::iterator it, DisconnectReason reason, std::vector<SessionEvent>& out);
    void checkTimeouts(NetworkTimestamp now, std::vector<SessionEvent>& out);
    [[nodiscard]] usize countState(SessionState s) const noexcept;
    [[nodiscard]] usize countHost(const std::string& host) const noexcept;

    ITransport* m_transport;
    SessionManagerOptions m_options;
    std::map<SessionId, Entry> m_sessions;
    std::map<ConnectionId, SessionId> m_byConnection;
    u64 m_nextSession = 1;
    SessionManagerStats m_stats;
    std::vector<TransportEvent> m_events;
};

} // namespace nexoryta
