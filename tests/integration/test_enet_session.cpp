// SessionManager + EnetTransport (localhost 실제 UDP): 핸드셰이크 → Active → 세 채널 → 끊기 이유. 서버 · 클라이언트 모두
// 세션 관리자를 쓴다.
#include <doctest/doctest.h>

#include <nexoryta/enet/EnetTransport.hpp>
#include <nexoryta/session/SessionManager.hpp>

#include "support/TestSupport.hpp"

using namespace nexoryta;
using nexoryta::test::bytesOf;
using nexoryta::test::spinUntil;
using nexoryta::test::textOf;

TEST_CASE("integration: session handshake and traffic over ENet") {
    auto st = EnetTransport::create();
    auto ct = EnetTransport::create();
    REQUIRE(st);
    REQUIRE(ct);
    auto server = SessionManager::create(**st);
    auto client = SessionManager::create(**ct);
    REQUIRE(server);
    REQUIRE(client);
    REQUIRE(server->listen({"127.0.0.1", 0}));
    const auto cs = client->connect({"127.0.0.1", (*st)->boundPort()}, networkNow());
    REQUIRE(cs);

    std::vector<SessionEvent> sev;
    std::vector<SessionEvent> cev;
    auto pump = [&] {
        server->update(networkNow(), sev);
        client->update(networkNow(), cev);
        (*st)->wait(1);
        (*ct)->wait(1);
    };
    auto find = [](std::vector<SessionEvent>& v, SessionEvent::Type t) -> SessionEvent* {
        for (auto& e : v) {
            if (e.type == t) {
                return &e;
            }
        }
        return nullptr;
    };

    REQUIRE(spinUntil([&] { return find(cev, SessionEvent::Type::Opened) != nullptr; }, pump));
    REQUIRE(client->send(*cs, legacy::kControlChannel, bytesOf("HELLO v1")));
    REQUIRE(spinUntil([&] { return find(sev, SessionEvent::Type::Message) != nullptr; }, pump));
    const SessionEvent* hello = find(sev, SessionEvent::Type::Message);
    CHECK(textOf(hello->data) == "HELLO v1");
    CHECK(hello->state == SessionState::Handshaking);
    const SessionId ss = hello->session;
    REQUIRE(server->accept(ss));
    REQUIRE(server->send(ss, legacy::kControlChannel, bytesOf("WELCOME")));
    sev.clear();

    // 데이터: 세 채널, 순서 채널은 순서대로
    for (int i = 0; i < 50; ++i) {
        REQUIRE(client->send(*cs, legacy::kBulkChannel, bytesOf("bulk" + std::to_string(i))));
        REQUIRE(client->send(*cs, legacy::kSnapshotChannel, bytesOf("snap")));
    }
    REQUIRE(spinUntil(
        [&] {
            usize bulk = 0;
            for (auto& e : sev) {
                bulk += (e.type == SessionEvent::Type::Message && e.channel == legacy::kBulkChannel) ? 1 : 0;
            }
            return bulk == 50;
        },
        pump));
    int expect = 0;
    for (auto& e : sev) {
        if (e.type == SessionEvent::Type::Message && e.channel == legacy::kBulkChannel) {
            CHECK(textOf(e.data) == "bulk" + std::to_string(expect++));
            CHECK(e.state == SessionState::Active);
        }
    }
    CHECK(server->find(ss)->messagesReceived >= 51);
    CHECK(server->find(ss)->remoteHost == "127.0.0.1");

    server->close(ss, DisconnectReason::Kicked);
    REQUIRE(spinUntil([&] { return find(cev, SessionEvent::Type::Closed) != nullptr; }, pump));
    const SessionEvent* closed = find(cev, SessionEvent::Type::Closed);
    CHECK(closed->reason == DisconnectReason::Kicked);
    CHECK_FALSE(closed->closedLocally);
    bool welcomed = false;
    for (auto& e : cev) {
        welcomed = welcomed || (e.type == SessionEvent::Type::Message && textOf(e.data) == "WELCOME");
    }
    CHECK(welcomed);
}

TEST_CASE("integration: ENet server full is reported to the extra client") {
    auto st = EnetTransport::create();
    REQUIRE(st);
    SessionManagerOptions o;
    o.limits.maxConnections = 1;
    o.limits.maxConnectionsPerAddress = 1;
    auto server = SessionManager::create(**st, o);
    REQUIRE(server);
    REQUIRE(server->listen({"127.0.0.1", 0}));
    auto a = EnetTransport::create();
    auto b = EnetTransport::create();
    REQUIRE(a);
    REQUIRE(b);
    REQUIRE((*a)->connect({"127.0.0.1", (*st)->boundPort()}));
    std::vector<SessionEvent> sev;
    std::vector<TransportEvent> aev;
    std::vector<TransportEvent> bev;
    auto pump = [&] {
        server->update(networkNow(), sev);
        (*a)->poll(aev);
        (*b)->poll(bev);
        (*st)->wait(1);
    };
    REQUIRE(spinUntil([&] { return !sev.empty(); }, pump));
    REQUIRE((*b)->connect({"127.0.0.1", (*st)->boundPort()}));
    REQUIRE(spinUntil(
        [&] {
            for (auto& e : bev) {
                if (e.type == TransportEvent::Type::Disconnected) {
                    return true;
                }
            }
            return false;
        },
        pump));
    for (auto& e : bev) {
        if (e.type == TransportEvent::Type::Disconnected) {
            // 같은 주소 (127.0.0.1) 상한이 먼저 걸리면 Rejected, 아니면 ServerFull — 둘 다 세션 관리자가 준 이유다
            CHECK((e.reason == DisconnectReason::ServerFull || e.reason == DisconnectReason::Rejected));
        }
    }
    CHECK(server->stats().rejectedFull + server->stats().rejectedPerAddress == 1);
}
