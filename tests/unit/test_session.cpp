#include <doctest/doctest.h>

#include <algorithm>

#include <nexoryta/session/SessionManager.hpp>
#include <nexoryta/transport/LoopbackTransport.hpp>

#include "support/TestSupport.hpp"

using namespace nexoryta;
using namespace std::chrono_literals;
using nexoryta::test::bytesOf;

namespace {

NetworkTimestamp ms(i64 v) {
    return NetworkTimestamp{v * 1000};
}

std::vector<SessionEvent> update(SessionManager& m, i64 nowMs) {
    std::vector<SessionEvent> out;
    m.update(ms(nowMs), out);
    return out;
}

std::vector<TransportEvent> drain(ITransport& t) {
    std::vector<TransportEvent> out;
    t.poll(out);
    return out;
}

SessionManagerOptions small(u32 maxConn, u32 perAddr = 16, u32 pending = 64) {
    SessionManagerOptions o;
    o.limits.maxConnections = maxConn;
    o.limits.maxConnectionsPerAddress = std::min(perAddr, maxConn);
    o.limits.maxPendingHandshakes = pending;
    o.limits.handshakeTimeout = 1000ms;
    o.limits.idleTimeout = 5000ms;
    return o;
}

} // namespace

TEST_CASE("Session: options are validated") {
    LoopbackNetwork hub;
    LoopbackTransport t(hub);
    SessionManagerOptions o;
    o.limits.maxConnections = 0;
    CHECK_FALSE(SessionManager::create(t, o).has_value());
    o = {};
    o.limits.handshakeTimeout = 0ms;
    CHECK_FALSE(SessionManager::create(t, o).has_value());
    CHECK(SessionManager::create(t).has_value());
}

TEST_CASE("Session: incoming connection opens, accepts and exchanges") {
    LoopbackNetwork hub;
    LoopbackTransport st(hub);
    LoopbackTransport ct(hub);
    auto server = SessionManager::create(st, small(4));
    auto client = SessionManager::create(ct, small(4));
    REQUIRE(server);
    REQUIRE(client);
    REQUIRE(server->listen({"srv", 0}));
    const auto cs = client->connect({"srv", 0}, ms(0));
    REQUIRE(cs);
    CHECK(client->find(*cs)->state == SessionState::Connecting);

    auto ce = update(*client, 0);
    REQUIRE(ce.size() == 1);
    CHECK(ce[0].type == SessionEvent::Type::Opened);
    auto se = update(*server, 0);
    REQUIRE(se.size() == 1);
    CHECK(se[0].type == SessionEvent::Type::Opened);
    const SessionId ss = se[0].session;
    CHECK(server->find(ss)->incoming);
    CHECK(server->find(ss)->remoteHost == "loopback-client");

    REQUIRE(client->send(*cs, 0, bytesOf("hello")));
    se = update(*server, 10);
    REQUIRE(se.size() == 1);
    CHECK(se[0].type == SessionEvent::Type::Message);
    CHECK(se[0].state == SessionState::Handshaking);
    REQUIRE(server->accept(ss));
    CHECK(server->accept(ss).error().code == NetworkErrorCode::InvalidState);
    CHECK(server->stats().active == 1);
    CHECK(server->broadcast(0, bytesOf("all")) == 0);
    ce = update(*client, 10);
    REQUIRE(ce.size() == 1);
    CHECK(test::textOf(ce[0].data) == "all");

    server->close(ss, DisconnectReason::Kicked);
    CHECK(server->find(ss) == nullptr);
    CHECK(update(*server, 20).empty()); // 응용이 끊은 것은 이벤트가 없다
    ce = update(*client, 20);
    REQUIRE(ce.size() == 1);
    CHECK(ce[0].type == SessionEvent::Type::Closed);
    CHECK(ce[0].reason == DisconnectReason::Kicked);
    CHECK_FALSE(ce[0].closedLocally);
}

TEST_CASE("Session: over the limit is closed with ServerFull, extra transport slots allow it") {
    LoopbackNetwork hub;
    LoopbackTransport st(hub);
    auto server = SessionManager::create(st, small(1));
    REQUIRE(server);
    REQUIRE(server->listen({"srv", 0}));
    LoopbackTransport a(hub);
    LoopbackTransport b(hub);
    const auto ca = a.connect({"srv", 0});
    const auto cb = b.connect({"srv", 0});
    REQUIRE(ca);
    REQUIRE(cb);
    const auto se = update(*server, 0);
    CHECK(se.size() == 1);
    CHECK(server->stats().rejectedFull == 1);
    (void)drain(a);
    const auto be = drain(b);
    REQUIRE(be.size() == 2);
    CHECK(be[0].type == TransportEvent::Type::Connected); // 전송 계층은 받았다 (여분 슬롯)
    CHECK(be[1].reason == DisconnectReason::ServerFull);  // 세션 관리자가 이유를 알려 준다
}

TEST_CASE("Session: per-address limit rejects the extra connection") {
    LoopbackNetwork hub;
    LoopbackTransport st(hub);
    auto server = SessionManager::create(st, small(8, 1));
    REQUIRE(server);
    REQUIRE(server->listen({"srv", 0}));
    LoopbackTransport a(hub);
    LoopbackTransport b(hub); // 둘 다 "loopback-client" 로 보인다
    REQUIRE(a.connect({"srv", 0}));
    REQUIRE(b.connect({"srv", 0}));
    (void)update(*server, 0);
    CHECK(server->stats().rejectedPerAddress == 1);
    CHECK(server->stats().handshaking == 1);
    (void)drain(a);
    const auto be = drain(b);
    REQUIRE(be.size() == 2);
    CHECK(be[1].reason == DisconnectReason::Rejected);
}

TEST_CASE("Session: handshake and idle timeouts") {
    LoopbackNetwork hub;
    LoopbackTransport st(hub);
    LoopbackTransport ct(hub);
    auto server = SessionManager::create(st, small(4));
    REQUIRE(server);
    REQUIRE(server->listen({"srv", 0}));
    const auto c = ct.connect({"srv", 0});
    REQUIRE(c);
    auto se = update(*server, 0);
    REQUIRE(se.size() == 1);
    const SessionId s = se[0].session;
    CHECK(update(*server, 1000).empty()); // 정확히 상한 — 아직
    se = update(*server, 1001);
    REQUIRE(se.size() == 1);
    CHECK(se[0].type == SessionEvent::Type::Closed);
    CHECK(se[0].reason == DisconnectReason::Rejected);
    CHECK(se[0].closedLocally);
    CHECK(server->stats().handshakeTimeouts == 1);
    CHECK(server->find(s) == nullptr);
    const auto ce = drain(ct);
    REQUIRE(ce.size() == 2);
    CHECK(ce[1].reason == DisconnectReason::Rejected);

    LoopbackTransport c2(hub);
    const auto c2id = c2.connect({"srv", 0});
    REQUIRE(c2id);
    se = update(*server, 2000);
    REQUIRE(se.size() == 1);
    REQUIRE(server->accept(se[0].session));
    REQUIRE(c2.send(*c2id, 0, bytesOf("keepalive")));
    (void)update(*server, 6000); // 받은 시각 6000
    CHECK(update(*server, 11000).empty());
    se = update(*server, 11001);
    REQUIRE(se.size() == 1);
    CHECK(se[0].reason == DisconnectReason::Timeout);
    CHECK(server->stats().idleTimeouts == 1);
}

TEST_CASE("Session: oversize message and rate limit are protocol violations") {
    LoopbackNetwork hub;
    LoopbackTransport st(hub);
    LoopbackTransport ct(hub);
    auto opts = small(4);
    opts.limits.maxMessageSize = 16;
    opts.limits.maxPacketSize = 16;
    opts.limits.maxPacketsPerSecond = 3;
    auto server = SessionManager::create(st, opts);
    REQUIRE(server);
    REQUIRE(server->listen({"srv", 0}));
    const auto c = ct.connect({"srv", 0});
    REQUIRE(c);
    (void)update(*server, 0);
    REQUIRE(ct.send(*c, 0, bytesOf("0123456789abcdefg")));
    auto se = update(*server, 1);
    REQUIRE(se.size() == 1);
    CHECK(se[0].type == SessionEvent::Type::Closed);
    CHECK(se[0].reason == DisconnectReason::ProtocolError);

    LoopbackTransport c2(hub);
    const auto id2 = c2.connect({"srv", 0});
    REQUIRE(id2);
    (void)update(*server, 10);
    for (int i = 0; i < 4; ++i) {
        REQUIRE(c2.send(*id2, 0, bytesOf("m")));
    }
    se = update(*server, 20);
    REQUIRE(se.size() == 4); // 메시지 3 개 + 끊김
    CHECK(se[3].type == SessionEvent::Type::Closed);
    CHECK(server->stats().protocolViolations == 2);

    LoopbackTransport c3(hub);
    const auto id3 = c3.connect({"srv", 0});
    REQUIRE(id3);
    se = update(*server, 30);
    REQUIRE(se.size() == 1);
    REQUIRE(server->accept(se[0].session)); // 핸드셰이크 시간 초과가 끼지 않게
    for (int i = 0; i < 3; ++i) {
        REQUIRE(c3.send(*id3, 0, bytesOf("m")));
    }
    CHECK(update(*server, 40).size() == 3);
    REQUIRE(c3.send(*id3, 0, bytesOf("m")));
    CHECK(update(*server, 1040).size() == 1); // 새 1 초 창
}

TEST_CASE("Session: outgoing connect failure and connect timeout") {
    LoopbackNetwork hub;
    LoopbackTransport ct(hub);
    auto client = SessionManager::create(ct, small(4));
    REQUIRE(client);
    const auto s = client->connect({"nobody", 0}, ms(0));
    REQUIRE(s);
    auto ce = update(*client, 0);
    REQUIRE(ce.size() == 1);
    CHECK(ce[0].type == SessionEvent::Type::Closed);
    CHECK(ce[0].reason == DisconnectReason::ConnectFailed);
    CHECK(ce[0].state == SessionState::Connecting);
    CHECK(client->send(*s, 0, bytesOf("x")).error().code == NetworkErrorCode::NotFound);
}

TEST_CASE("Session: closeAll disconnects every session with ServerShutdown") {
    LoopbackNetwork hub;
    LoopbackTransport st(hub);
    LoopbackTransport a(hub);
    auto server = SessionManager::create(st, small(4));
    REQUIRE(server);
    REQUIRE(server->listen({"srv", 0}));
    REQUIRE(a.connect({"srv", 0}));
    (void)update(*server, 0);
    server->closeAll();
    CHECK(server->sessions().empty());
    const auto ae = drain(a);
    REQUIRE(ae.size() == 2);
    CHECK(ae[1].reason == DisconnectReason::ServerShutdown);
}

#include <nexoryta/session/ConnectionPolicy.hpp>

TEST_CASE("Session: ReconnectPolicy, HeartbeatTracker and ConnectionRegistry") {
    ReconnectPolicy policy;
    CHECK_FALSE(policy.enabled); // 기본 비활성
    axiontela::random::CounterRng rng(42);
    CHECK_FALSE(policy.nextDelay(0, rng).has_value());

    policy.enabled = true;
    policy.initialDelay = std::chrono::milliseconds{100};
    policy.maxDelay = std::chrono::milliseconds{500};
    policy.backoffMultiplier = 2.0;
    policy.jitterRatio = 0.0;
    policy.maxRetries = 3;
    REQUIRE(policy.validate());
    CHECK(*policy.nextDelay(0, rng) == std::chrono::milliseconds{100});
    CHECK(*policy.nextDelay(1, rng) == std::chrono::milliseconds{200});
    CHECK(*policy.nextDelay(2, rng) == std::chrono::milliseconds{400});
    CHECK_FALSE(policy.nextDelay(3, rng).has_value());

    HeartbeatTracker hb(std::chrono::milliseconds{1000}, std::chrono::milliseconds{3000},
                        NetworkTimestamp::fromMilliseconds(0));
    CHECK_FALSE(hb.shouldSendHeartbeat(NetworkTimestamp::fromMilliseconds(500)));
    CHECK(hb.shouldSendHeartbeat(NetworkTimestamp::fromMilliseconds(1000)));
    hb.onHeartbeatSent(NetworkTimestamp::fromMilliseconds(1000));
    CHECK_FALSE(hb.isTimedOut(NetworkTimestamp::fromMilliseconds(2999)));
    CHECK(hb.isTimedOut(NetworkTimestamp::fromMilliseconds(3000)));

    ConnectionRegistry reg(2);
    auto c1 = reg.registerConnection("127.0.0.1:1001", NetworkTimestamp::fromMilliseconds(0));
    auto c2 = reg.registerConnection("127.0.0.1:1002", NetworkTimestamp::fromMilliseconds(500));
    REQUIRE(c1);
    REQUIRE(c2);
    CHECK_FALSE(reg.registerConnection("127.0.0.1:1003", NetworkTimestamp::fromMilliseconds(600)));
    REQUIRE(reg.setState(*c1, ConnectionState::Connected, NetworkTimestamp::fromMilliseconds(100)));
    auto idle = reg.findIdleConnections(NetworkTimestamp::fromMilliseconds(1200), std::chrono::milliseconds{1000});
    REQUIRE(idle.size() == 1);
    CHECK(idle[0] == *c1);
}
