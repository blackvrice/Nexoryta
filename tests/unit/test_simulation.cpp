// Genesyra tests/unit/network/test_transport.cpp 의 Simulated 부분 (기대값 그대로) + Nexoryta 확장 (중복 · 순서 바꿈 ·
// 몰린 손실 · 끊김 구간).
#include <doctest/doctest.h>

#include <nexoryta/simulation/SimulatedTransport.hpp>
#include <nexoryta/transport/LoopbackTransport.hpp>

#include <memory>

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

TEST_CASE("simulated: latency holds packets until their time, reliable channels keep order") {
    LoopbackNetwork hub;
    LoopbackTransport server(hub);
    LoopbackTransport inner(hub);
    f64 now = 0;
    SimulatedTransport client(inner, {.latencyMs = 100, .jitterMs = 30, .seed = 7}, [&] { return now; });
    REQUIRE(server.listen({"w", 0}, 4).has_value());
    const auto c = client.connect({"w", 0});
    (void)drain(server);
    for (u8 i = 0; i < 20; ++i) {
        REQUIRE(client.send(*c, ch::kControlChannel, bytesOf(i)));
    }
    client.flush();
    CHECK(drain(server).empty());
    now = 69;
    client.flush();
    CHECK(drain(server).empty()); // 최소 70 ms
    now = 131;
    client.flush();
    const auto got = drain(server);
    REQUIRE(got.size() == 20);
    for (u8 i = 0; i < 20; ++i) {
        CHECK(got[i].data[0] == std::byte{i});
    }
}

TEST_CASE("simulated: snapshot loss and stale reordering are dropped, reliable loss only delays; seed decides") {
    auto run = [](u64 seed) {
        LoopbackNetwork hub;
        LoopbackTransport server(hub);
        LoopbackTransport inner(hub);
        f64 now = 0;
        SimulatedTransport client(inner, {.latencyMs = 50, .jitterMs = 40, .lossRate = 0.2, .seed = seed},
                                  [&] { return now; });
        REQUIRE(server.listen({"w", 0}, 4).has_value());
        const auto c = client.connect({"w", 0});
        (void)drain(server);
        for (u8 i = 0; i < 200; ++i) {
            REQUIRE(client.send(*c, ch::kSnapshotChannel, bytesOf(i)));
            REQUIRE(client.send(*c, ch::kControlChannel, bytesOf(i)));
            now += 5;
            client.flush();
        }
        now += 1000;
        client.flush();
        std::vector<u8> snaps;
        std::vector<u8> control;
        for (const auto& e : drain(server)) {
            (e.channel == ch::kSnapshotChannel ? snaps : control).push_back(static_cast<u8>(e.data[0]));
        }
        REQUIRE(control.size() == 200); // 신뢰 채널은 하나도 잃지 않는다
        for (usize i = 0; i < control.size(); ++i) {
            CHECK(control[i] == i);
        }
        for (usize i = 1; i < snaps.size(); ++i) {
            CHECK(snaps[i] > snaps[i - 1]); // 순차: 옛것은 버려졌다
        }
        const auto& st = client.simulatedStats();
        CHECK(st.dropped > 0);
        CHECK(st.retransmitted > 0);
        CHECK(snaps.size() + st.dropped + st.droppedStale == 200);
        return snaps;
    };
    const auto a = run(11);
    CHECK(run(11) == a); // 같은 seed → 같은 결과
    CHECK(run(12) != a);
}

TEST_CASE("simulated: disconnect waits for queued packets") {
    LoopbackNetwork hub;
    LoopbackTransport server(hub);
    LoopbackTransport inner(hub);
    f64 now = 0;
    SimulatedTransport client(inner, {.latencyMs = 20}, [&] { return now; });
    REQUIRE(server.listen({"w", 0}, 4).has_value());
    const auto c = client.connect({"w", 0});
    (void)drain(server);
    REQUIRE(client.send(*c, ch::kControlChannel, bytesOf(1)));
    client.disconnect(*c, DisconnectReason::ClientQuit);
    CHECK(drain(server).empty());
    now = 25;
    client.flush();
    const auto ev = drain(server);
    REQUIRE(ev.size() == 2);
    CHECK(ev[0].type == Type::Received);
    CHECK(ev[1].reason == DisconnectReason::ClientQuit);
}

TEST_CASE("simulated: drain flushes a delayed disconnect; manual clock drain stops at the deadline") {
    {
        LoopbackNetwork hub;
        LoopbackTransport server(hub);
        LoopbackTransport inner(hub);
        SimulatedTransport client(inner, {.latencyMs = 30});
        REQUIRE(server.listen({"w", 0}, 4).has_value());
        const auto c = client.connect({"w", 0});
        (void)drain(server);
        REQUIRE(client.send(*c, ch::kControlChannel, bytesOf(1)));
        client.disconnect(*c, DisconnectReason::ClientQuit);
        client.drain(1000);
        CHECK(client.inFlight() == 0);
        const auto ev = drain(server);
        REQUIRE(ev.size() == 2);
        CHECK(ev[1].reason == DisconnectReason::ClientQuit);
    }
    {
        LoopbackNetwork hub;
        LoopbackTransport server(hub);
        LoopbackTransport inner(hub);
        SimulatedTransport client(inner, {.latencyMs = 30}, [] { return 0.0; });
        REQUIRE(server.listen({"w", 0}, 4).has_value());
        const auto c = client.connect({"w", 0});
        REQUIRE(client.send(*c, ch::kControlChannel, bytesOf(1)));
        client.drain(20);
        CHECK(client.inFlight() == 1);
    }
}

TEST_CASE("simulated: link spec parsing keeps Genesyra keys and limits") {
    const auto d = parseSimulatedLink("latency=80,jitter=10,loss=0.05,kbps=512");
    REQUIRE(d.has_value());
    CHECK(d->latencyMs == doctest::Approx(80));
    CHECK(d->jitterMs == doctest::Approx(10));
    CHECK(d->lossRate == doctest::Approx(0.05));
    CHECK(d->bandwidthBytesPerSec == doctest::Approx(64000));
    CHECK(parseSimulatedLink("loss=0.1").value().latencyMs == 0);
    CHECK(describeSimulatedLink(*d) == "latency 80±10 ms, loss 5.0%, 512 kbps");
    for (const char* bad : {"", "latency", "latency=", "latency=x", "latency=-1", "latency=2001", "loss=0.6", "speed=3",
                            "latency=80,", "latency=80;loss=0.1"}) {
        CHECK_MESSAGE(!parseSimulatedLink(bad).has_value(), bad);
    }
    const auto ext = parseSimulatedLink("dup=0.1,dup_ms=5,reorder=0.2,reorder_ms=30,burst_enter=0.05,burst_exit=0.5,"
                                        "burst_loss=0.8,seed=99");
    REQUIRE(ext);
    CHECK(ext->duplicateRate == doctest::Approx(0.1));
    CHECK(ext->reorderDelayMs == doctest::Approx(30));
    CHECK(ext->burstLossRate == doctest::Approx(0.8));
    CHECK(ext->seed == 99);
}

TEST_CASE("simulated: wrapped transport owns its inner transport") {
    LoopbackNetwork hub;
    LoopbackTransport server(hub);
    std::unique_ptr<ITransport> wrapped = wrapSimulated(std::make_unique<LoopbackTransport>(hub), {.latencyMs = 1});
    REQUIRE(server.listen({"w", 0}, 4).has_value());
    const auto c = wrapped->connect({"w", 0});
    REQUIRE(c.has_value());
    REQUIRE(wrapped->send(*c, ch::kControlChannel, bytesOf(9)));
    wrapped->drain(500);
    bool got = false;
    for (const auto& e : drain(server)) {
        got = got || (e.type == Type::Received && e.data.size() == 1 && static_cast<u8>(e.data[0]) == 9);
    }
    CHECK(got);
}

namespace {

struct Harness {
    LoopbackNetwork hub;
    LoopbackTransport server{hub};
    LoopbackTransport inner;
    f64 now = 0;
    SimulatedTransport client;
    ConnectionId c;
    explicit Harness(SimulatedLinkDesc desc, LoopbackOptions opts = {})
        : inner(hub, opts), client(inner, desc, [this] { return now; }) {
        REQUIRE(server.listen({"w", 0}, 4));
        c = *client.connect({"w", 0});
        (void)drain(server);
    }
};

} // namespace

TEST_CASE("simulated: zero-valued extensions keep the Genesyra random stream") {
    // 확장이 모두 0 이면 난수를 더 뽑지 않는다 — 같은 seed 의 결과가 확장 전과 같다
    auto run = [](SimulatedLinkDesc d) {
        Harness h(d);
        std::vector<f64> arrival;
        for (u8 i = 0; i < 50; ++i) {
            REQUIRE(h.client.send(h.c, ch::kSnapshotChannel, bytesOf(i)));
            h.now += 3;
            h.client.flush();
            for (const auto& e : drain(h.server)) {
                arrival.push_back(h.now * 1000 + static_cast<u8>(e.data[0]));
            }
        }
        h.now += 1000;
        h.client.flush();
        for (const auto& e : drain(h.server)) {
            arrival.push_back(h.now * 1000 + static_cast<u8>(e.data[0]));
        }
        return arrival;
    };
    SimulatedLinkDesc base{.latencyMs = 40, .jitterMs = 20, .lossRate = 0.1, .seed = 5};
    SimulatedLinkDesc same = base;
    same.duplicateDelayMs = 50; // 비율이 0 이면 지연 값은 영향이 없다
    same.reorderDelayMs = 50;
    CHECK(run(base) == run(same));
}

TEST_CASE("simulated: duplication on an unreliable channel") {
    LoopbackOptions opts;
    opts.channels = ChannelLayout::single(DeliveryMode::Unreliable);
    Harness h({.duplicateRate = 1.0, .duplicateDelayMs = 10}, opts);
    REQUIRE(h.client.send(h.c, 0, bytesOf(1)));
    h.now = 100;
    h.client.flush();
    const auto ev = drain(h.server);
    CHECK(ev.size() == 2);
    CHECK(h.client.simulatedStats().duplicated == 1);
}

TEST_CASE("simulated: reordering on unreliable, ordering kept on reliable-ordered") {
    LoopbackOptions opts;
    opts.channels = ChannelLayout{{DeliveryMode::Unreliable, DeliveryMode::ReliableOrdered}};
    Harness h({.seed = 3, .reorderRate = 0.5, .reorderDelayMs = 40}, opts);
    for (u8 i = 0; i < 100; ++i) {
        REQUIRE(h.client.send(h.c, 0, bytesOf(i)));
        REQUIRE(h.client.send(h.c, 1, bytesOf(i)));
        h.now += 1;
        h.client.flush();
    }
    h.now += 1000;
    h.client.flush();
    std::vector<u8> unrel;
    std::vector<u8> rel;
    for (const auto& e : drain(h.server)) {
        (e.channel == 0 ? unrel : rel).push_back(static_cast<u8>(e.data[0]));
    }
    REQUIRE(unrel.size() == 100); // 순서만 바뀌고 잃지 않는다
    REQUIRE(rel.size() == 100);
    bool outOfOrder = false;
    for (usize i = 1; i < unrel.size(); ++i) {
        outOfOrder = outOfOrder || unrel[i] < unrel[i - 1];
    }
    CHECK(outOfOrder);
    for (usize i = 0; i < rel.size(); ++i) {
        CHECK(rel[i] == i);
    }
    CHECK(h.client.simulatedStats().reordered > 0);
}

TEST_CASE("simulated: burst loss drops runs of unreliable packets") {
    LoopbackOptions opts;
    opts.channels = ChannelLayout::single(DeliveryMode::Unreliable);
    SimulatedLinkDesc d;
    d.seed = 9;
    d.burstEnterRate = 0.1;
    d.burstExitRate = 0.3;
    d.burstLossRate = 1.0;
    Harness h(d, opts);
    for (u16 i = 0; i < 1000; ++i) {
        REQUIRE(h.client.send(h.c, 0, bytesOf(static_cast<u8>(i))));
    }
    h.now = 10;
    h.client.flush();
    const auto& st = h.client.simulatedStats();
    CHECK(st.burstDropped > 0);
    CHECK(st.burstDropped == st.dropped);
    CHECK(drain(h.server).size() + st.dropped == 1000);
}

TEST_CASE("simulated: outage drops unreliable and delays reliable traffic") {
    Harness h({});
    h.client.addOutage(10, 50);
    h.now = 20;
    REQUIRE(h.client.send(h.c, ch::kSnapshotChannel, bytesOf(1)));
    REQUIRE(h.client.send(h.c, ch::kControlChannel, bytesOf(2)));
    h.client.flush();
    CHECK(drain(h.server).empty());
    h.now = 61;
    h.client.flush();
    const auto ev = drain(h.server);
    REQUIRE(ev.size() == 1);
    CHECK(ev[0].channel == ch::kControlChannel);
    CHECK(h.client.simulatedStats().outageDropped == 1);
    CHECK(h.client.simulatedStats().outageDelayed == 1);
}
