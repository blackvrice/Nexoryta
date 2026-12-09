#include <doctest/doctest.h>

#include <nexoryta/socket/Socket.hpp>

#include <array>
#include <cstring>
#include <string>

#include "support/TestSupport.hpp"

using namespace nexoryta;
using namespace std::chrono_literals;

namespace {
std::span<const std::byte> asSpan(const char* s) {
    return {reinterpret_cast<const std::byte*>(s), std::strlen(s)};
}
} // namespace

TEST_CASE("Socket: default is closed, move transfers ownership") {
    Socket s;
    CHECK_FALSE(s.isOpen());
    auto o = Socket::open(AddressFamily::IPv4, SocketType::Datagram);
    REQUIRE(o);
    CHECK(o->isOpen());
    Socket moved = std::move(*o);
    CHECK(moved.isOpen());
    CHECK_FALSE(o->isOpen());
    CHECK(moved.close().has_value());
    CHECK_FALSE(moved.isOpen());
}

TEST_CASE("Socket: operations on a closed socket fail with InvalidState") {
    Socket s;
    std::array<std::byte, 8> buf{};
    auto r = s.receive(buf);
    REQUIRE_FALSE(r);
    CHECK(r.error().code == NetworkErrorCode::InvalidState);
}

TEST_CASE("Socket: UDP send and receive on IPv4 loopback") {
    auto a = Socket::open(AddressFamily::IPv4, SocketType::Datagram);
    auto b = Socket::open(AddressFamily::IPv4, SocketType::Datagram);
    REQUIRE(a);
    REQUIRE(b);
    REQUIRE(a->bind(Endpoint::loopbackIPv4(0)));
    REQUIRE(b->bind(Endpoint::loopbackIPv4(0)));
    const auto bAddr = b->localEndpoint();
    REQUIRE(bAddr);
    CHECK(bAddr->port != 0);
    REQUIRE(test::sendUntilReadable([&] { return a->sendTo(asSpan("hello"), *bAddr).has_value(); },
                                    [&] { return *waitReadable(*b, 100ms); }));
    std::array<std::byte, 64> buf{};
    auto got = b->receiveFrom(buf);
    REQUIRE(got);
    CHECK(got->bytes == 5);
    CHECK_FALSE(got->truncated);
    CHECK(got->from == *a->localEndpoint());
}

TEST_CASE("Socket: truncated datagram is reported, not silently cut") {
    auto a = Socket::open(AddressFamily::IPv4, SocketType::Datagram);
    auto b = Socket::open(AddressFamily::IPv4, SocketType::Datagram);
    REQUIRE(a);
    REQUIRE(b);
    REQUIRE(b->bind(Endpoint::loopbackIPv4(0)));
    REQUIRE(test::sendUntilReadable([&] { return a->sendTo(asSpan("0123456789"), *b->localEndpoint()).has_value(); },
                                    [&] { return *waitReadable(*b, 100ms); }));
    std::array<std::byte, 4> small{};
    auto got = b->receiveFrom(small);
    REQUIRE(got);
    CHECK(got->truncated);
    CHECK(got->bytes == 4);
}

TEST_CASE("Socket: non-blocking receive with nothing queued is WouldBlock") {
    auto s = Socket::open(AddressFamily::IPv4, SocketType::Datagram);
    REQUIRE(s);
    REQUIRE(s->bind(Endpoint::loopbackIPv4(0)));
    REQUIRE(s->setNonBlocking(true));
    CHECK(s->isNonBlocking());
    std::array<std::byte, 8> buf{};
    auto r = s->receiveFrom(buf);
    REQUIRE_FALSE(r);
    CHECK(r.error().code == NetworkErrorCode::WouldBlock);
}

TEST_CASE("Socket: receive timeout maps to Timeout") {
    auto s = Socket::open(AddressFamily::IPv4, SocketType::Datagram);
    REQUIRE(s);
    REQUIRE(s->bind(Endpoint::loopbackIPv4(0)));
    REQUIRE(s->setReceiveTimeout(50ms));
    std::array<std::byte, 8> buf{};
    auto r = s->receiveFrom(buf);
    REQUIRE_FALSE(r);
    CHECK(r.error().code == NetworkErrorCode::Timeout);
}

TEST_CASE("Socket: TCP connect, accept, exchange and orderly shutdown") {
    // 이 개발 기계 (Windows 11) 의 패킷 필터는 loopback TCP FIN 을 약 10 % 확률로 버린다 — 순수 Python 소켓으로도
    // 재현되고 30 초를 기다려도 오지 않는다 (docs/DEVELOPMENT_LOG.md). 그래서 새 연결로 몇 번 시도하고, 적어도 한 번은
    // 질서 있는 EOF (receive = 0) 를 봐야 통과한다. FIN 이 사라진 시도는 MESSAGE 로 남긴다.
    bool sawEof = false;
    for (int attempt = 0; attempt < 5 && !sawEof; ++attempt) {
        auto server = Socket::open(AddressFamily::IPv4, SocketType::Stream);
        REQUIRE(server);
        REQUIRE(server->bind(Endpoint::loopbackIPv4(0)));
        REQUIRE(server->listen());
        const auto at = *server->localEndpoint();

        auto client = Socket::open(AddressFamily::IPv4, SocketType::Stream);
        REQUIRE(client);
        REQUIRE(client->setNoDelay(true));
        REQUIRE(client->setReceiveTimeout(5000ms));
        REQUIRE(client->connect(at));
        REQUIRE(*waitReadable(*server, 5000ms)); // 무한 대기 대신 실패로
        auto acc = server->accept();
        REQUIRE(acc);
        REQUIRE(acc->socket.setReceiveTimeout(2000ms));
        CHECK(acc->remote == *client->localEndpoint());
        CHECK(*client->remoteEndpoint() == at);

        REQUIRE(*client->send(asSpan("ping")) == 4);
        std::array<std::byte, 16> buf{};
        auto n = acc->socket.receive(buf);
        REQUIRE(n);
        CHECK(*n == 4);
        REQUIRE(client->shutdown(ShutdownMode::Send));
        auto eof = acc->socket.receive(buf);
        if (!eof && eof.error().code == NetworkErrorCode::Timeout) {
            MESSAGE("attempt " << attempt << ": FIN not delivered within 2 s (host loopback filter) — retrying");
            continue;
        }
        REQUIRE_MESSAGE(eof, (eof ? std::string() : eof.error().describe()));
        CHECK(*eof == 0);
        sawEof = true;
    }
    CHECK(sawEof);
}

TEST_CASE("Socket: connect to a closed port is refused") {
    // 포트를 잡았다가 닫으면 그 포트에는 아무도 없다
    Endpoint target;
    {
        auto tmp = Socket::open(AddressFamily::IPv4, SocketType::Stream);
        REQUIRE(tmp);
        REQUIRE(tmp->bind(Endpoint::loopbackIPv4(0)));
        target = *tmp->localEndpoint();
    }
    auto c = Socket::open(AddressFamily::IPv4, SocketType::Stream);
    REQUIRE(c);
    auto r = c->connect(target);
    REQUIRE_FALSE(r);
    CHECK((r.error().code == NetworkErrorCode::ConnectionRefused || r.error().code == NetworkErrorCode::Timeout));
}

TEST_CASE("Socket: non-blocking connect reports InProgress then becomes writable") {
    auto server = Socket::open(AddressFamily::IPv4, SocketType::Stream);
    REQUIRE(server);
    REQUIRE(server->bind(Endpoint::loopbackIPv4(0)));
    REQUIRE(server->listen());
    auto c = Socket::open(AddressFamily::IPv4, SocketType::Stream);
    REQUIRE(c);
    REQUIRE(c->setNonBlocking(true));
    auto r = c->connect(*server->localEndpoint());
    if (!r) {
        CHECK(r.error().code == NetworkErrorCode::InProgress);
    }
    REQUIRE(*waitWritable(*c, 2000ms));
    CHECK(c->pendingError().has_value());
}

TEST_CASE("Socket: address in use without reuse") {
    auto a = Socket::open(AddressFamily::IPv4, SocketType::Datagram);
    REQUIRE(a);
    REQUIRE(a->bind(Endpoint::loopbackIPv4(0)));
    auto b = Socket::open(AddressFamily::IPv4, SocketType::Datagram);
    REQUIRE(b);
    (void)b->setExclusiveAddressUse(true); // Windows 만 — 그 밖은 Unsupported 이고 기본이 배타적이다
    auto r = b->bind(*a->localEndpoint());
    REQUIRE_FALSE(r);
    CHECK(r.error().code == NetworkErrorCode::AddressInUse);
}

TEST_CASE("Socket: options apply and buffer sizes read back") {
    auto s = Socket::open(AddressFamily::IPv4, SocketType::Datagram);
    REQUIRE(s);
    CHECK(s->setBroadcast(true));
    CHECK(s->setReceiveBufferSize(256 * 1024));
    auto sz = s->receiveBufferSize();
    REQUIRE(sz);
    CHECK(*sz >= 128 * 1024);
    CHECK(s->setUdpIgnoreConnectionReset(true));
    CHECK(s->setMulticastTtl(2));
    CHECK(s->setMulticastLoopback(true));
}

TEST_CASE("Socket: IPv6 loopback datagram when the stack is available") {
    auto a = Socket::open(AddressFamily::IPv6, SocketType::Datagram);
    if (!a) {
        MESSAGE("IPv6 unavailable: " << a.error().describe());
        return;
    }
    auto b = Socket::open(AddressFamily::IPv6, SocketType::Datagram);
    REQUIRE(b);
    REQUIRE(b->setIPv6Only(true));
    if (auto bound = b->bind(Endpoint::loopbackIPv6(0)); !bound) {
        MESSAGE("IPv6 loopback unavailable: " << bound.error().describe());
        return;
    }
    REQUIRE(test::sendUntilReadable([&] { return a->sendTo(asSpan("v6"), *b->localEndpoint()).has_value(); },
                                    [&] { return *waitReadable(*b, 100ms); }));
    std::array<std::byte, 8> buf{};
    auto got = b->receiveFrom(buf);
    REQUIRE(got);
    CHECK(got->bytes == 2);
    CHECK(got->from.family() == AddressFamily::IPv6);
}

TEST_CASE("Socket: pollSockets reports readiness per entry") {
    auto a = Socket::open(AddressFamily::IPv4, SocketType::Datagram);
    auto b = Socket::open(AddressFamily::IPv4, SocketType::Datagram);
    REQUIRE(a);
    REQUIRE(b);
    REQUIRE(a->bind(Endpoint::loopbackIPv4(0)));
    REQUIRE(b->bind(Endpoint::loopbackIPv4(0)));
    REQUIRE(test::sendUntilReadable([&] { return a->sendTo(asSpan("x"), *b->localEndpoint()).has_value(); },
                                    [&] { return *waitReadable(*b, 100ms); }));
    std::array<PollEntry, 2> entries{PollEntry{a->native(), PollEvents::Readable, PollEvents::None},
                                     PollEntry{b->native(), PollEvents::Readable, PollEvents::None}};
    auto n = pollSockets(entries, 2000ms);
    REQUIRE(n);
    CHECK(*n == 1);
    CHECK_FALSE(hasEvent(entries[0].returned, PollEvents::Readable));
    CHECK(hasEvent(entries[1].returned, PollEvents::Readable));
}

