#include <doctest/doctest.h>

#include <nexoryta/address/Endpoint.hpp>
#include <nexoryta/address/IpAddress.hpp>

using namespace nexoryta;

TEST_CASE("IPv4: parses dotted quad and rejects malformed text") {
    auto a = IPv4Address::parse("192.168.1.20");
    REQUIRE(a);
    CHECK(a->toUint() == 0xC0A80114u);
    CHECK(a->toString() == "192.168.1.20");
    CHECK(a->isPrivate());
    for (const char* bad : {"", "1.2.3", "1.2.3.4.5", "256.1.1.1", "01.2.3.4", "1..2.3", "a.b.c.d", " 1.2.3.4", "1.2.3.4 "}) {
        CAPTURE(bad);
        CHECK_FALSE(IPv4Address::parse(bad).has_value());
    }
}

TEST_CASE("IPv4: classification") {
    CHECK(IPv4Address::loopback().isLoopback());
    CHECK(IPv4Address::any().isUnspecified());
    CHECK(IPv4Address::broadcast().isBroadcast());
    CHECK(IPv4Address::parse("239.1.2.3")->isMulticast());
    CHECK(IPv4Address::parse("169.254.0.9")->isLinkLocal());
    CHECK_FALSE(IPv4Address::parse("8.8.8.8")->isPrivate());
}

TEST_CASE("IPv6: RFC 5952 canonical formatting") {
    CHECK(IPv6Address::parse("::1")->toString() == "::1");
    CHECK(IPv6Address::parse("::")->toString() == "::");
    CHECK(IPv6Address::parse("2001:0db8:0000:0000:0000:0000:0000:0001")->toString() == "2001:db8::1");
    CHECK(IPv6Address::parse("2001:db8:0:0:1:0:0:1")->toString() == "2001:db8::1:0:0:1"); // 첫 가장 긴 0 묶음
    CHECK(IPv6Address::parse("2001:DB8::A")->toString() == "2001:db8::a");
    CHECK(IPv6Address::parse("2001:db8:0:1:1:1:1:1")->toString() == "2001:db8:0:1:1:1:1:1"); // 0 하나는 줄이지 않는다
    CHECK(IPv6Address::parse("::ffff:192.0.2.1")->toString() == "::ffff:192.0.2.1");
}

TEST_CASE("IPv6: zone id is numeric only, malformed text is rejected") {
    auto z = IPv6Address::parse("fe80::1%3");
    REQUIRE(z);
    CHECK(z->scopeId() == 3);
    CHECK(z->isLinkLocal());
    for (const char* bad : {"", ":", ":::", "1::2::3", "12345::", "fe80::1%eth0", "fe80::1%", "g::1", "1:2:3:4:5:6:7:8:9",
                            "::ffff:1.2.3"}) {
        CAPTURE(bad);
        CHECK_FALSE(IPv6Address::parse(bad).has_value());
    }
}

TEST_CASE("IPv6: v4-mapped round trip and unmapped equality") {
    const auto v4 = *IPv4Address::parse("10.1.2.3");
    const auto mapped = IPv6Address::v4Mapped(v4);
    CHECK(mapped.isV4Mapped());
    CHECK(mapped.toV4() == v4);
    CHECK(IpAddress(mapped).unmapped() == IpAddress(v4));
    CHECK(IpAddress(IPv6Address::v4Mapped(IPv4Address::loopback())).isLoopback());
}

TEST_CASE("Endpoint: parse and print IPv4 and bracketed IPv6") {
    auto a = Endpoint::parse("127.0.0.1:7777");
    REQUIRE(a);
    CHECK(a->port == 7777);
    CHECK(a->toString() == "127.0.0.1:7777");
    auto b = Endpoint::parse("[::1]:80");
    REQUIRE(b);
    CHECK(b->family() == AddressFamily::IPv6);
    CHECK(b->toString() == "[::1]:80");
    for (const char* bad : {"", "127.0.0.1", "127.0.0.1:", "127.0.0.1:65536", "::1:80", "[::1]", "[::1]80", "host:80",
                            "1.2.3.4:-1", "1.2.3.4:080x"}) {
        CAPTURE(bad);
        CHECK_FALSE(Endpoint::parse(bad).has_value());
    }
}

TEST_CASE("Port: range and format") {
    CHECK(*parsePort("0") == 0);
    CHECK(*parsePort("65535") == 65535);
    CHECK_FALSE(parsePort("65536").has_value());
    CHECK_FALSE(parsePort("").has_value());
    CHECK_FALSE(parsePort("+1").has_value());
}

TEST_CASE("Subnet: strict parse, contains, broadcast and normalisation") {
    CHECK_FALSE(Subnet::parse("192.168.10.77/24").has_value()); // 접두사 밖 비트는 거절 (엄격)
    CHECK(Subnet::fromAddress(*IpAddress::parse("192.168.10.77"), 24)->toString() == "192.168.10.0/24");
    auto s = Subnet::parse("192.168.10.0/24");
    REQUIRE(s);
    CHECK(s->toString() == "192.168.10.0/24");
    CHECK(s->contains(*IpAddress::parse("192.168.10.200")));
    CHECK_FALSE(s->contains(*IpAddress::parse("192.168.11.1")));
    CHECK_FALSE(s->contains(*IpAddress::parse("::1")));
    CHECK(s->broadcastAddress()->toString() == "192.168.10.255");
    auto v6 = Subnet::parse("2001:db8::/32");
    REQUIRE(v6);
    CHECK(v6->contains(*IpAddress::parse("2001:db8:ffff::1")));
    CHECK_FALSE(v6->broadcastAddress().has_value());
    CHECK_FALSE(Subnet::parse("10.0.0.0/33").has_value());
    CHECK_FALSE(Subnet::parse("::/129").has_value());
    CHECK(Subnet::parse("0.0.0.0/0")->contains(*IpAddress::parse("8.8.8.8")));
}

TEST_CASE("Hostname: RFC 1123 labels") {
    CHECK(isValidHostname("localhost"));
    CHECK(isValidHostname("a-b.example.com"));
    CHECK_FALSE(isValidHostname(""));
    CHECK_FALSE(isValidHostname("-a.com"));
    CHECK_FALSE(isValidHostname("a..b"));
    CHECK_FALSE(isValidHostname(std::string(64, 'a')));
    CHECK_FALSE(isValidHostname("a_b"));
}
