#include <doctest/doctest.h>

#include <nexoryta/async/AsyncIo.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>

using namespace nexoryta;
using namespace std::chrono_literals;

TEST_CASE("Async: TCP asyncAccept, asyncConnect, asyncSend and asyncReceive round-trip") {
    auto loopRes = EventLoop::create();
    REQUIRE(loopRes);
    auto& loop = **loopRes;

    auto listener = TcpListener::bind(Endpoint::loopbackIPv4(0));
    REQUIRE(listener);
    const auto addr = *listener->localEndpoint();

    TcpSocket serverConn;
    TcpSocket clientConn;
    std::array<std::byte, 16> recvBuf{};
    std::array<std::byte, 5> sendBuf{std::byte{'h'}, std::byte{'e'}, std::byte{'l'}, std::byte{'l'}, std::byte{'o'}};

    std::atomic<int> acceptCalls{0};
    std::atomic<int> connectCalls{0};
    std::atomic<int> sendCalls{0};
    std::atomic<int> recvCalls{0};
    usize recvBytes = 0;

    auto startIoIfReady = [&] {
        if (!serverConn.isOpen() || !clientConn.isOpen()) {
            return;
        }
        (void)asyncReceive(loop, serverConn, recvBuf, {.timeout = 3000ms}, [&](NetworkResult<usize> r) {
            recvCalls.fetch_add(1);
            REQUIRE(r);
            recvBytes = *r;
            loop.stop();
        });
        (void)asyncSend(loop, clientConn, sendBuf, {.timeout = 3000ms}, [&](NetworkResult<usize> r) {
            sendCalls.fetch_add(1);
            REQUIRE(r);
            CHECK(*r == 5);
        });
    };

    (void)asyncAccept(loop, *listener, {.timeout = 3000ms}, [&](NetworkResult<TcpAcceptResult> r) {
        acceptCalls.fetch_add(1);
        REQUIRE(r);
        serverConn = std::move(r->connection);
        startIoIfReady();
    });

    (void)asyncConnect(loop, addr, {}, {.timeout = 3000ms}, [&](NetworkResult<TcpSocket> r) {
        connectCalls.fetch_add(1);
        REQUIRE(r);
        clientConn = std::move(*r);
        startIoIfReady();
    });

    auto guardTimer = loop.scheduleAfter(4000ms, [&] { loop.stop(); });
    loop.run();
    loop.cancelTimer(guardTimer);

    CHECK(acceptCalls.load() == 1);
    CHECK(connectCalls.load() == 1);
    CHECK(sendCalls.load() == 1);
    CHECK(recvCalls.load() == 1);
    CHECK(recvBytes == 5);
    CHECK(std::memcmp(recvBuf.data(), "hello", 5) == 0);
}

TEST_CASE("Async: cancellation and timeout notify completion callback exactly once") {
    auto loopRes = EventLoop::create();
    REQUIRE(loopRes);
    auto& loop = **loopRes;

    auto listener = TcpListener::bind(Endpoint::loopbackIPv4(0));
    REQUIRE(listener);

    // 1) 취소 경쟁 테스트: 핸들 취소 + CancellationSource 취소 동시 호출
    CancellationSource cs;
    std::atomic<int> cancelCount{0};
    NetworkErrorCode cancelCode = NetworkErrorCode::None;
    auto h = asyncAccept(loop, *listener, {.timeout = 5000ms, .cancel = cs.token()},
                         [&](NetworkResult<TcpAcceptResult> r) {
                             cancelCount.fetch_add(1);
                             if (!r) {
                                 cancelCode = r.error().code;
                             }
                         });
    h.cancel();
    cs.cancel();
    h.cancel();

    // 2) 타임아웃 테스트
    std::atomic<int> timeoutCount{0};
    NetworkErrorCode timeoutCode = NetworkErrorCode::None;
    (void)asyncAccept(loop, *listener, {.timeout = 30ms}, [&](NetworkResult<TcpAcceptResult> r) {
        timeoutCount.fetch_add(1);
        if (!r) {
            timeoutCode = r.error().code;
        }
        loop.stop();
    });

    auto guard = loop.scheduleAfter(2000ms, [&] { loop.stop(); });
    loop.run();
    loop.cancelTimer(guard);

    CHECK(cancelCount.load() == 1);
    CHECK(cancelCode == NetworkErrorCode::Cancelled);
    CHECK(timeoutCount.load() == 1);
    CHECK(timeoutCode == NetworkErrorCode::Timeout);
}

TEST_CASE("Async: asyncResolve marshals DNS completion back to EventLoop thread") {
    auto loopRes = EventLoop::create();
    REQUIRE(loopRes);
    auto& loop = **loopRes;

    DnsResolver resolver;
    bool inLoopThread = false;
    bool ok = false;

    (void)asyncResolve(loop, resolver, "127.0.0.1", {}, {.timeout = 3000ms}, [&](NetworkResult<DnsResolveResult> r) {
        inLoopThread = loop.isInLoopThread();
        ok = r.has_value() && !r->addresses.empty();
        loop.stop();
    });

    auto guard = loop.scheduleAfter(3000ms, [&] { loop.stop(); });
    loop.run();
    loop.cancelTimer(guard);

    CHECK(inLoopThread);
    CHECK(ok);
}
