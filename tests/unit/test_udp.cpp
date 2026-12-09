#include <doctest/doctest.h>

#include <nexoryta/udp/UdpSocket.hpp>

#include <array>
#include <vector>

#include "support/TestSupport.hpp"

using namespace nexoryta;
using namespace std::chrono_literals;

TEST_CASE("UdpSocket: bind to an ephemeral port and exchange") {
    auto a = UdpSocket::bind(Endpoint::loopbackIPv4(0));
    auto b = UdpSocket::bind(Endpoint::loopbackIPv4(0));
    REQUIRE(a);
    REQUIRE(b);
    const std::array<std::byte, 3> msg{std::byte{1}, std::byte{2}, std::byte{3}};
    REQUIRE(test::sendUntilReadable([&] { return a->sendTo(*b->localEndpoint(), msg).has_value(); },
                                    [&] { return *b->waitReadable(100ms); }));
    std::array<std::byte, 16> buf{};
    auto d = b->receiveFrom(buf);
    REQUIRE(d);
    CHECK(d->bytes == 3);
    CHECK(d->from == *a->localEndpoint());
}

TEST_CASE("UdpSocket: oversize datagram is rejected before the system call") {
    auto a = UdpSocket::open(AddressFamily::IPv4);
    REQUIRE(a);
    std::vector<std::byte> big(kMaxUdpPayloadIPv4 + 1);
    auto r = a->sendTo(Endpoint::loopbackIPv4(9), big);
    REQUIRE_FALSE(r);
    CHECK(r.error().code == NetworkErrorCode::MessageTooLarge);
}

TEST_CASE("UdpSocket: family mismatch is an error") {
    auto a = UdpSocket::open(AddressFamily::IPv4);
    REQUIRE(a);
    const std::array<std::byte, 1> one{};
    auto r = a->sendTo(Endpoint::loopbackIPv6(9), one);
    CHECK_FALSE(r.has_value());
}

TEST_CASE("UdpSocket: connected socket uses send") {
    auto server = UdpSocket::bind(Endpoint::loopbackIPv4(0));
    auto client = UdpSocket::open(AddressFamily::IPv4);
    REQUIRE(server);
    REQUIRE(client);
    REQUIRE(client->connect(*server->localEndpoint()));
    const std::array<std::byte, 2> msg{std::byte{7}, std::byte{8}};
    REQUIRE(test::sendUntilReadable([&] { return client->send(msg).has_value(); },
                                    [&] { return *server->waitReadable(100ms); }));
    std::array<std::byte, 8> buf{};
    auto d = server->receiveFrom(buf);
    REQUIRE(d);
    CHECK(d->bytes == 2);
}

TEST_CASE("UdpSocket: waitReadable times out with nothing to read") {
    auto s = UdpSocket::bind(Endpoint::loopbackIPv4(0));
    REQUIRE(s);
    auto r = s->waitReadable(20ms);
    REQUIRE(r);
    CHECK_FALSE(*r);
}

TEST_CASE("UdpSocket: dual-stack IPv6 socket receives from IPv4 when supported") {
    UdpOptions o;
    o.dualStack = true;
    auto v6 = UdpSocket::bind(Endpoint::anyIPv6(0), o);
    if (!v6) {
        MESSAGE("dual stack unavailable: " << v6.error().describe());
        return;
    }
    auto v4 = UdpSocket::open(AddressFamily::IPv4);
    REQUIRE(v4);
    const std::array<std::byte, 1> one{std::byte{42}};
    REQUIRE(test::sendUntilReadable([&] { return v4->sendTo(Endpoint::loopbackIPv4(v6->localEndpoint()->port), one).has_value(); },
                                    [&] { return *v6->waitReadable(100ms); }));
    std::array<std::byte, 4> buf{};
    auto d = v6->receiveFrom(buf);
    REQUIRE(d);
    CHECK(d->from.address.unmapped().isV4());
}
