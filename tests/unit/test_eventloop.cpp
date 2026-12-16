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

#include <nexoryta/eventloop/EventLoopGroup.hpp>

TEST_CASE("EventLoop: default Auto backend selects OS high-perf backend on Windows") {
    auto loopRes = EventLoop::create();
    REQUIRE(loopRes);
#if defined(_WIN32)
    CHECK((*loopRes)->backendKind() == EventLoopBackendKind::Iocp);
    CHECK((*loopRes)->backendName() == "IOCP");
#elif defined(__linux__)
    CHECK((*loopRes)->backendKind() == EventLoopBackendKind::Epoll);
#elif defined(__APPLE__)
    CHECK((*loopRes)->backendKind() == EventLoopBackendKind::Kqueue);
#endif
}

TEST_CASE("EventLoopGroup: multi-core IO workers, connection affinity and CPU job offload") {
    auto groupRes = EventLoopGroup::create({.ioWorkerCount = 4, .cpuWorkerCount = 2});
    REQUIRE(groupRes);
    auto& group = **groupRes;
    CHECK(group.workerCount() == 4);
    REQUIRE(group.start());

    // Connection Affinity: 같은 ConnectionId 는 항상 같은 EventLoop
    const ConnectionId c1{42};
    CHECK(&group.loopFor(c1) == &group.loopFor(c1));

    std::atomic<int> ioDone{0};
    std::atomic<int> cpuDone{0};

    for (int i = 0; i < 40; ++i) {
        group.nextLoop().post([&] { ioDone.fetch_add(1, std::memory_order_relaxed); });
    }
    for (int i = 0; i < 20; ++i) {
        group.dispatchCpuTask([&] { cpuDone.fetch_add(1, std::memory_order_relaxed); });
    }

    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while ((ioDone.load() < 40 || cpuDone.load() < 20) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(2ms);
    }
    group.stop();

    CHECK(ioDone.load() == 40);
    CHECK(cpuDone.load() == 20);
}
