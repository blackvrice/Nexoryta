#include <doctest/doctest.h>

#include <nexoryta/tcp/Tcp.hpp>

#include "support/TestSupport.hpp"

#include <array>
#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

using namespace nexoryta;
using namespace nexoryta::test;
using namespace std::chrono_literals;

TEST_CASE("Tcp: IPv4 listen, connect, sendAll and receiveExact") {
    auto listener = TcpListener::bind(Endpoint::loopbackIPv4(0));
    REQUIRE(listener);
    const auto addr = *listener->localEndpoint();

    TcpOptions opt;
    opt.timeouts.connect = 3000ms;
    opt.timeouts.read = 3000ms;
    opt.timeouts.write = 3000ms;

    auto client = TcpSocket::connect(addr, opt);
    REQUIRE(client);
    CHECK(client->state() == ConnectionState::Connected);
    CHECK(client->id().isValid());

    auto accepted = listener->accept(3000ms);
    REQUIRE(accepted);
    CHECK(accepted->connection.state() == ConnectionState::Connected);

    // 큰 페이로드로 스트림 분할/조립 검증
    std::vector<std::byte> payload(128 * 1024);
    for (usize i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<std::byte>(i & 0xFF);
    }

    std::vector<std::byte> received(payload.size());
    NetworkStatus recvStatus;
    std::thread reader([&] { recvStatus = accepted->connection.receiveExact(received); });

    REQUIRE(client->sendAll(payload));
    reader.join();
    REQUIRE(recvStatus);
    CHECK(received == payload);
    CHECK(client->statistics().bytesSent == payload.size());
    CHECK(accepted->connection.statistics().bytesReceived == payload.size());
}

TEST_CASE("Tcp: IPv6 and dual-stack listener accept IPv4 and IPv6 clients") {
    TcpOptions opt;
    opt.dualStack = true;
    opt.timeouts.connect = 3000ms;

    auto listener = TcpListener::bind(Endpoint::dualStack(0), 16, opt);
    if (!listener) {
        MESSAGE("IPv6 dual-stack not available on this host: " << listener.error().describe());
        return;
    }
    const Port port = listener->localEndpoint()->port;

    // IPv6 loopback 접속
    auto c6 = TcpSocket::connect(Endpoint::loopbackIPv6(port), opt);
    REQUIRE(c6);
    auto a6 = listener->accept(3000ms);
    REQUIRE(a6);

    // IPv4 loopback 접속 (듀얼 스택)
    auto c4 = TcpSocket::connect(Endpoint::loopbackIPv4(port), opt);
    REQUIRE(c4);
    auto a4 = listener->accept(3000ms);
    REQUIRE(a4);
    CHECK(a4->remote.normalized().address.isV4());
}

TEST_CASE("Tcp: Scatter/Gather sendBuffers and receiveBuffers") {
    auto listener = TcpListener::bind(Endpoint::loopbackIPv4(0));
    REQUIRE(listener);
    auto client = TcpSocket::connect(*listener->localEndpoint());
    REQUIRE(client);
    auto accepted = listener->accept(3000ms);
    REQUIRE(accepted);

    const auto part1 = bytesOf("hello ");
    const auto part2 = bytesOf("world!");
    std::array<std::span<const std::byte>, 2> bufs{part1, part2};
    auto sent = client->sendBuffers(bufs);
    REQUIRE(sent);
    CHECK(*sent == 12);

    std::array<std::byte, 6> r1{};
    std::array<std::byte, 6> r2{};
    std::array<std::span<std::byte>, 2> rbufs{r1, r2};
    usize total = 0;
    while (total < 12) {
        auto r = accepted->connection.receiveBuffers(rbufs);
        REQUIRE(r);
        total += *r;
        if (total == 12) {
            break;
        }
    }
    CHECK(std::memcmp(r1.data(), "hello ", 6) == 0);
    CHECK(std::memcmp(r2.data(), "world!", 6) == 0);
}

TEST_CASE("Tcp: cancelled connect and accept timeout") {
    CancellationSource src;
    src.cancel();
    auto r = TcpSocket::connect(Endpoint::loopbackIPv4(1), {}, src.token());
    REQUIRE_FALSE(r);
    CHECK(r.error().code == NetworkErrorCode::Cancelled);

    TcpServer server;
    REQUIRE(server.start(Endpoint::loopbackIPv4(0), 16));
    auto acc = server.acceptOne(40ms);
    REQUIRE_FALSE(acc);
    CHECK(acc.error().code == NetworkErrorCode::Timeout);
    server.stop();
}
