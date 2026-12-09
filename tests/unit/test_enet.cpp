// Genesyra tests/unit/network/test_enet.cpp 의 기대 (localhost 실제 UDP) + 옵션 검사.
#include <doctest/doctest.h>

#include <nexoryta/enet/EnetTransport.hpp>

#include "support/TestSupport.hpp"

using namespace nexoryta;
namespace ch = nexoryta::legacy;
using nexoryta::test::bytesOf;
using nexoryta::test::spinUntil;

namespace {

struct Collected {
    std::vector<TransportEvent> events;
    [[nodiscard]] const TransportEvent* find(TransportEvent::Type t) const {
        for (const auto& e : events) {
            if (e.type == t) {
                return &e;
            }
        }
        return nullptr;
    }
    [[nodiscard]] usize count(TransportEvent::Type t) const {
        usize n = 0;
        for (const auto& e : events) {
            n += e.type == t ? 1 : 0;
        }
        return n;
    }
};

} // namespace

TEST_CASE("Enet: version and option validation") {
    CHECK(EnetTransport::enetVersion() == 0x00010312u); // 1.3.18
    EnetTransportOptions o;
    CHECK(o.validate().has_value());
    o.channels = ChannelLayout::single(DeliveryMode::ReliableUnordered);
    CHECK(o.validate().error().code == NetworkErrorCode::Unsupported);
    o = {};
    o.timeoutMinimumMs = 10;
    o.timeoutMaximumMs = 5;
    CHECK_FALSE(o.validate().has_value());
    o = {};
    o.maxClientPeers = 0;
    CHECK_FALSE(EnetTransport::create(o).has_value());
}

TEST_CASE("Enet: IPv6 and bad hosts are refused up front") {
    auto t = EnetTransport::create();
    REQUIRE(t);
    CHECK_FALSE((*t)->capabilities().ipv6);
    const auto v6 = (*t)->connect({"::1", 7777});
    REQUIRE_FALSE(v6);
    CHECK(v6.error().code == NetworkErrorCode::AddressFamilyNotSupported);
    CHECK_FALSE((*t)->connect({"127.0.0.1", 0}).has_value());
    CHECK((*t)->send(ConnectionId{1}, 0, bytesOf("x")).error().code == NetworkErrorCode::NotConnected);
}

TEST_CASE("Enet: localhost connect, all three channels, disconnect reason") {
    auto server = EnetTransport::create();
    auto client = EnetTransport::create();
    REQUIRE(server);
    REQUIRE(client);
    REQUIRE((*server)->listen({"127.0.0.1", 0}, 4));
    const u16 port = (*server)->boundPort();
    REQUIRE(port != 0);
    const auto c = (*client)->connect({"127.0.0.1", port});
    REQUIRE(c);

    Collected se;
    Collected ce;
    auto pump = [&] {
        (*server)->poll(se.events);
        (*client)->poll(ce.events);
        (*client)->wait(1);
        (*server)->wait(1);
    };
    REQUIRE(spinUntil([&] { return se.find(TransportEvent::Type::Connected) && ce.find(TransportEvent::Type::Connected); },
                      pump));
    const ConnectionId s = se.find(TransportEvent::Type::Connected)->connection;
    CHECK((*server)->remoteEndpoint(s)->host == "127.0.0.1");
    CHECK((*client)->remoteEndpoint(*c)->port == port);

    REQUIRE((*client)->send(*c, ch::kControlChannel, bytesOf("control")));
    REQUIRE((*client)->send(*c, ch::kSnapshotChannel, bytesOf("snap")));
    std::vector<std::byte> big(200'000, std::byte{0x5A}); // 조각화 · 재조립
    REQUIRE((*client)->send(*c, ch::kBulkChannel, big));
    (*client)->flush();
    REQUIRE(spinUntil([&] { return se.count(TransportEvent::Type::Received) >= 3; }, pump));
    bool sawBig = false;
    bool sawControl = false;
    for (const auto& e : se.events) {
        if (e.type != TransportEvent::Type::Received) {
            continue;
        }
        sawBig = sawBig || (e.channel == ch::kBulkChannel && e.data == big);
        sawControl = sawControl || (e.channel == ch::kControlChannel && test::textOf(e.data) == "control");
    }
    CHECK(sawBig);
    CHECK(sawControl);
    CHECK((*client)->stats(*c).bytesSent == 7 + 4 + big.size());

    (*server)->disconnect(s, DisconnectReason::Kicked);
    REQUIRE(spinUntil([&] { return ce.find(TransportEvent::Type::Disconnected) != nullptr; }, pump));
    CHECK(ce.find(TransportEvent::Type::Disconnected)->reason == DisconnectReason::Kicked);
    CHECK(se.find(TransportEvent::Type::Disconnected) == nullptr); // 끊은 쪽에는 이벤트가 없다
}

TEST_CASE("Enet: nobody listening ends in ConnectFailed") {
    EnetTransportOptions fast;
    fast.connectTimeoutMs = 1000;
    auto client = EnetTransport::create(fast);
    REQUIRE(client);
    // 포트를 잠깐 잡았다 놓아 아무도 없는 포트를 얻는다
    u16 port = 0;
    {
        auto probe = EnetTransport::create();
        REQUIRE(probe);
        REQUIRE((*probe)->listen({"127.0.0.1", 0}, 1));
        port = (*probe)->boundPort();
    }
    const auto c = (*client)->connect({"127.0.0.1", port});
    REQUIRE(c);
    Collected ce;
    REQUIRE(spinUntil([&] { return ce.find(TransportEvent::Type::Disconnected) != nullptr; },
                      [&] {
                          (*client)->poll(ce.events);
                          (*client)->wait(5);
                      },
                      std::chrono::milliseconds(15000)));
    CHECK(ce.find(TransportEvent::Type::Disconnected)->reason == DisconnectReason::ConnectFailed);
}

TEST_CASE("Enet: listening twice and port in use") {
    auto a = EnetTransport::create();
    auto b = EnetTransport::create();
    REQUIRE(a);
    REQUIRE(b);
    REQUIRE((*a)->listen({"127.0.0.1", 0}, 2));
    CHECK((*a)->listen({"127.0.0.1", 0}, 2).error().code == NetworkErrorCode::AlreadyExists);
    const auto inUse = (*b)->listen({"127.0.0.1", (*a)->boundPort()}, 2);
    CHECK_FALSE(inUse.has_value());
}
