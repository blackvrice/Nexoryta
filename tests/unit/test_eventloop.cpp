#include <doctest/doctest.h>

#include <nexoryta/eventloop/EventLoop.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <thread>

using namespace nexoryta;
using namespace std::chrono_literals;

TEST_CASE("EventLoop: Poll backend handles timers, cancel, post and wakeUp") {
    auto loopRes = EventLoop::create({.backend = EventLoopBackendKind::Poll});
    REQUIRE(loopRes);
    auto& loop = **loopRes;
    CHECK(loop.backendKind() == EventLoopBackendKind::Poll);

    std::atomic<int> fired{0};
    std::atomic<int> cancelledFired{0};
    std::atomic<int> postedCount{0};

    (void)loop.scheduleAfter(15ms, [&] {
        fired.fetch_add(1);
        loop.stop();
    });
    const TimerId tid = loop.scheduleAfter(5ms, [&] { cancelledFired.fetch_add(1); });
    CHECK(loop.cancelTimer(tid));

    std::thread poster([&] {
        loop.post([&] { postedCount.fetch_add(1); });
    });

    loop.run();
    poster.join();

    CHECK(fired.load() == 1);
    CHECK(cancelledFired.load() == 0);
    CHECK(postedCount.load() == 1);
    CHECK(loop.stats().timersFired >= 1);
    CHECK(loop.stats().tasksExecuted >= 1);
}

TEST_CASE("EventLoop: dispatches socket readable event on UDP loopback") {
    auto loopRes = EventLoop::create();
    REQUIRE(loopRes);
    auto& loop = **loopRes;

    auto rx = Socket::open(AddressFamily::IPv4, SocketType::Datagram);
    REQUIRE(rx);
    REQUIRE(rx->bind(Endpoint::loopbackIPv4(0)));
    REQUIRE(rx->setNonBlocking(true));
    const auto addr = *rx->localEndpoint();

    auto tx = Socket::open(AddressFamily::IPv4, SocketType::Datagram);
    REQUIRE(tx);

    bool gotReadable = false;
    REQUIRE(loop.registerSocket(rx->native(), EventMask::Readable, [&](NativeSocket, EventMask mask) {
        if (hasEventMask(mask, EventMask::Readable)) {
            std::array<std::byte, 32> buf{};
            auto r = rx->receiveFrom(buf);
            if (r && r->bytes == 4) {
                gotReadable = true;
                loop.stop();
            }
        }
    }));

    // 주기적 재전송 타이머 (로컬 호스트 첫 UDP 패킷 드롭 방어)
    const std::array<std::byte, 4> msg{std::byte{'p'}, std::byte{'i'}, std::byte{'n'}, std::byte{'g'}};
    (void)tx->sendTo(msg, addr);
    auto retryTimer = loop.scheduleAfter(30ms, [&] { (void)tx->sendTo(msg, addr); });
    auto failTimer = loop.scheduleAfter(2000ms, [&] { loop.stop(); });

    loop.run();
    loop.cancelTimer(retryTimer);
    loop.cancelTimer(failTimer);
    (void)loop.unregisterSocket(rx->native());

    CHECK(gotReadable);
}
