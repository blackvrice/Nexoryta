// Genesyra tests/unit/network/test_transport.cpp 의 Loopback 부분을 옮기고 (기대값 그대로) Nexoryta 에서 더한 것을 시험한다.
#include <doctest/doctest.h>

#include <nexoryta/transport/LoopbackTransport.hpp>
#include <nexoryta/transport/Transport.hpp>

#include <memory>
#include <thread>

using namespace nexoryta;
namespace ch = nexoryta::legacy;

namespace {

std::vector<std::byte> bytesOf(u8 v, usize n = 1) {
    return std::vector<std::byte>(n, std::byte{v});
}

std::vector<TransportEvent> drain(ITransport& t) {
    std::vector<TransportEvent> out;
    t.poll(out);
    return out;
}

using Type = TransportEvent::Type;

} // namespace

TEST_CASE("ChannelLayout: legacy layout matches Genesyra channels") {
    const auto l = ChannelLayout::legacyThreeChannel();
    REQUIRE(l.size() == 3);
    CHECK(l.mode(ch::kControlChannel) == DeliveryMode::ReliableOrdered);
    CHECK(l.mode(ch::kSnapshotChannel) == DeliveryMode::UnreliableSequenced);
    CHECK(l.mode(ch::kBulkChannel) == DeliveryMode::ReliableOrdered);
    CHECK(l.validate().has_value());
    CHECK_FALSE(ChannelLayout{}.validate().has_value());
    CHECK_FALSE(ChannelLayout{std::vector<DeliveryMode>(256, DeliveryMode::Unreliable)}.validate().has_value());
    CHECK(isReliable(DeliveryMode::ReliableUnordered));
    CHECK_FALSE(isReliable(DeliveryMode::UnreliableSequenced));
}

TEST_CASE("DisconnectReason: wire values are frozen") {
    CHECK(static_cast<u32>(DisconnectReason::None) == 0);
    CHECK(static_cast<u32>(DisconnectReason::ClientQuit) == 1);
    CHECK(static_cast<u32>(DisconnectReason::ServerShutdown) == 2);
    CHECK(static_cast<u32>(DisconnectReason::Timeout) == 3);
    CHECK(static_cast<u32>(DisconnectReason::Rejected) == 4);
    CHECK(static_cast<u32>(DisconnectReason::ProtocolError) == 5);
    CHECK(static_cast<u32>(DisconnectReason::ServerFull) == 6);
    CHECK(static_cast<u32>(DisconnectReason::Kicked) == 7);
    CHECK(static_cast<u32>(DisconnectReason::ConnectFailed) == 8);
    CHECK(kLastDisconnectReason == DisconnectReason::ConnectFailed);
    for (u32 r = 0; r <= 8; ++r) {
        CHECK_FALSE(disconnectReasonName(static_cast<DisconnectReason>(r)).empty());
    }
}

TEST_CASE("TransportEndpoint: Genesyra rules plus bracketed IPv6") {
    CHECK(TransportEndpoint::parse("127.0.0.1:7777", 1).value().port == 7777);
    CHECK(TransportEndpoint::parse("localhost", 7777).value().port == 7777);
    CHECK_FALSE(TransportEndpoint::parse("host:99999", 1).has_value());
    CHECK_FALSE(TransportEndpoint::parse(":80", 1).has_value());
    const auto v6 = TransportEndpoint::parse("[::1]:9000", 1);
    REQUIRE(v6);
    CHECK(v6->host == "::1");
    CHECK(v6->port == 9000);
    CHECK(v6->describe() == "[::1]:9000");
    // 대괄호 없는 글은 Genesyra 규칙 그대로 (마지막 ':' 뒤가 포트) — 오라클 테스트가 Genesyra 코드와 견준다
    const auto legacyRule = TransportEndpoint::parse("x:80:90", 7);
    REQUIRE(legacyRule);
    CHECK(legacyRule->host == "x:80");
    CHECK(legacyRule->port == 90);
    CHECK_FALSE(TransportEndpoint::parse("[::1", 1).has_value());
    CHECK_FALSE(TransportEndpoint::parse("[]:80", 1).has_value());
}

TEST_CASE("loopback: connect, send on every channel, disconnect with a reason") {
    LoopbackNetwork hub;
    LoopbackTransport server(hub);
    LoopbackTransport client(hub);
    REQUIRE(server.listen({"w", 7777}, 4).has_value());
    CHECK(server.boundPort() == 7777);
    CHECK_FALSE(server.listen({"w", 1}, 4).has_value()); // 두 번

    const auto c = client.connect({"w", 0});
    REQUIRE(c.has_value());
    auto ce = drain(client);
    REQUIRE(ce.size() == 1);
    CHECK(ce[0].type == Type::Connected);
    CHECK(ce[0].connection == *c);
    auto se = drain(server);
    REQUIRE(se.size() == 1);
    const ConnectionId s = se[0].connection;
    CHECK(client.remoteEndpoint(*c)->host == "w");
    CHECK(server.remoteEndpoint(s)->host == "loopback-client");

    REQUIRE(client.send(*c, ch::kControlChannel, bytesOf(1)));
    REQUIRE(client.send(*c, ch::kSnapshotChannel, bytesOf(2, 3)));
    REQUIRE(client.send(*c, ch::kBulkChannel, bytesOf(3)));
    se = drain(server);
    REQUIRE(se.size() == 3);
    CHECK(se[0].channel == ch::kControlChannel);
    CHECK(se[1].channel == ch::kSnapshotChannel);
    CHECK(se[1].data.size() == 3);
    CHECK(se[2].data[0] == std::byte{3});
    CHECK(client.stats(*c).bytesSent == 5);
    CHECK(server.stats(s).packetsReceived == 3);

    REQUIRE(server.send(s, ch::kControlChannel, bytesOf(9)));
    server.disconnect(s, DisconnectReason::Kicked);
    CHECK(drain(server).empty()); // 끊은 쪽에는 이벤트가 없다
    ce = drain(client);
    REQUIRE(ce.size() == 2);
    CHECK(ce[0].type == Type::Received); // 끊기 전에 보낸 것이 먼저
    CHECK(ce[1].type == Type::Disconnected);
    CHECK(ce[1].reason == DisconnectReason::Kicked);
    // 끊긴 연결: Genesyra 는 조용히 버렸다 — Nexoryta 는 NotConnected 를 돌려준다 (상대에게는 여전히 아무것도 가지 않는다)
    const auto late = client.send(*c, ch::kControlChannel, bytesOf(1));
    REQUIRE_FALSE(late);
    CHECK(late.error().code == NetworkErrorCode::NotConnected);
    CHECK(drain(server).empty());
    CHECK(server.openConnections() == 0);
}

TEST_CASE("loopback: no listener, full server, and a transport that goes away") {
    LoopbackNetwork hub;
    LoopbackTransport client(hub);
    const auto c = client.connect({"nobody", 0});
    REQUIRE(c.has_value());
    auto ev = drain(client);
    REQUIRE(ev.size() == 1);
    CHECK(ev[0].reason == DisconnectReason::ConnectFailed);

    LoopbackTransport server(hub);
    REQUIRE(server.listen({"w", 0}, 1).has_value());
    const auto first = client.connect({"w", 0});
    const auto second = client.connect({"w", 0});
    ev = drain(client);
    REQUIRE(ev.size() == 2);
    CHECK(ev[0].type == Type::Connected);
    CHECK(ev[1].type == Type::Disconnected);
    CHECK(ev[1].connection == *second);
    CHECK(ev[1].reason == DisconnectReason::ServerFull);
    CHECK(*first != *second); // id 를 다시 쓰지 않는다

    {
        LoopbackTransport other(hub);
        REQUIRE(other.connect({"w", 0}).has_value()); // 가득 참
    }
    {
        auto temp = std::make_unique<LoopbackTransport>(hub);
        REQUIRE(temp->listen({"tmp", 0}, 2).has_value());
        const auto t = client.connect({"tmp", 0});
        (void)drain(client);
        temp.reset();
        ev = drain(client);
        REQUIRE(ev.size() == 1);
        CHECK(ev[0].connection == *t);
        CHECK(ev[0].reason == DisconnectReason::Timeout);
    }
}

TEST_CASE("loopback: wait wakes up when another thread sends") {
    LoopbackNetwork hub;
    LoopbackTransport server(hub);
    LoopbackTransport client(hub);
    REQUIRE(server.listen({"w", 0}, 4).has_value());
    const auto c = client.connect({"w", 0});
    (void)drain(server);
    std::thread sender([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        (void)client.send(*c, ch::kControlChannel, bytesOf(1));
    });
    std::vector<TransportEvent> got;
    for (int i = 0; i < 100 && got.empty(); ++i) {
        server.wait(100);
        server.poll(got);
    }
    sender.join();
    REQUIRE(got.size() == 1);
    CHECK(got[0].type == Type::Received);
}

TEST_CASE("loopback: channel and size checks, duplicate listen name") {
    LoopbackNetwork hub;
    LoopbackOptions small;
    small.channels = ChannelLayout::single(DeliveryMode::ReliableOrdered);
    small.maxMessageSize = 4;
    LoopbackTransport server(hub, small);
    LoopbackTransport client(hub, small);
    LoopbackTransport rival(hub);
    REQUIRE(server.listen({"s", 0}, 2));
    const auto dup = rival.listen({"s", 0}, 2);
    REQUIRE_FALSE(dup);
    CHECK(dup.error().code == NetworkErrorCode::AddressInUse);
    const auto c = client.connect({"s", 0});
    REQUIRE(c);
    (void)drain(server);
    const auto wrongChannel = client.send(*c, 1, bytesOf(1));
    REQUIRE_FALSE(wrongChannel);
    CHECK(wrongChannel.error().code == NetworkErrorCode::InvalidArgument);
    const auto tooBig = client.send(*c, 0, bytesOf(1, 5));
    REQUIRE_FALSE(tooBig);
    CHECK(tooBig.error().code == NetworkErrorCode::MessageTooLarge);
    CHECK(client.send(*c, 0, bytesOf(1, 4)));
    CHECK(client.capabilities().maxMessageSize == 4);
    CHECK_FALSE(client.capabilities().crossProcess);
}

#include <nexoryta/transport/Pacing.hpp>

TEST_CASE("Transport: TokenBucketPacer rate limiting and CongestionEstimator AIMD") {
    NetworkTimestamp t0 = NetworkTimestamp::fromMilliseconds(1000.0);
    TokenBucketPacer pacer({.rateBytesPerSec = 10000.0, .burstBytes = 1000.0}, t0);
    CHECK(pacer.tryConsume(600, t0));
    CHECK_FALSE(pacer.tryConsume(600, t0)); // 400 남음
    const auto avail = pacer.nextAvailableAt(600, t0);
    CHECK(avail.milliseconds() >= 1020.0); // 200 bytes / 10000 Bps = 20ms
    CHECK(pacer.tryConsume(600, avail));

    CongestionEstimator cc;
    cc.onRttSample(20.0);
    cc.onRttSample(24.0);
    CHECK(cc.smoothedRttMs() > 19.0);
    CHECK(cc.retransmissionTimeoutMs() >= 50.0);

    const f64 beforeRate = cc.adaptiveRateBytesPerSec();
    CHECK(cc.onFeedback(0.0, 10000, 0.1) == CongestionSignal::None);
    CHECK(cc.adaptiveRateBytesPerSec() > beforeRate);
    CHECK(cc.onFeedback(0.15, 5000, 0.1) == CongestionSignal::Congested);
    CHECK(cc.adaptiveRateBytesPerSec() < beforeRate);
    cc.applyTo(pacer);
    CHECK(pacer.rateBytesPerSec() == doctest::Approx(cc.adaptiveRateBytesPerSec()));
}
