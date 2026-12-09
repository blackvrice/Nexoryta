// 결정적 망 흉내 행렬: 손실 0 · 1 · 5 · 10 · 30 % × 지연 10 · 50 · 100 · 250 ms. 각 칸에서
//   - 신뢰 순서 채널은 하나도 잃지 않고 순서대로, 늦어도 지연 이상
//   - 순차 비신뢰 채널은 번호가 늘어나기만 하고, 관측한 손실률이 설정에 가깝다 (이항 분포 5σ 안)
//   - 같은 seed 로 두 번 돌리면 결과가 같다
#include <doctest/doctest.h>

#include <nexoryta/diagnostics/Metrics.hpp>
#include <nexoryta/simulation/SimulatedTransport.hpp>
#include <nexoryta/transport/LoopbackTransport.hpp>

#include <cmath>
#include <cstring>
#include <vector>

using namespace nexoryta;
namespace ch = nexoryta::legacy;

namespace {

struct CellResult {
    std::vector<u32> snapshots;
    std::vector<u32> control;
    LatencyHistogram controlLatency;
    SimulatedStats stats;
};

std::vector<std::byte> stamp(u32 seq, f64 sentAt) {
    std::vector<std::byte> b(12);
    std::memcpy(b.data(), &seq, 4);
    std::memcpy(b.data() + 4, &sentAt, 8);
    return b;
}

CellResult runCell(f64 loss, f64 latency, u64 seed, u32 packets) {
    LoopbackNetwork hub;
    LoopbackTransport server(hub);
    LoopbackTransport inner(hub);
    f64 now = 0;
    SimulatedTransport client(inner, {.latencyMs = latency, .jitterMs = latency * 0.2, .lossRate = loss, .seed = seed},
                              [&] { return now; });
    REQUIRE(server.listen({"w", 0}, 4));
    const auto c = client.connect({"w", 0});
    REQUIRE(c);
    std::vector<TransportEvent> ev;
    server.poll(ev);
    ev.clear();

    CellResult r;
    auto collect = [&] {
        client.flush();
        server.poll(ev);
        for (auto& e : ev) {
            if (e.type != TransportEvent::Type::Received) {
                continue;
            }
            u32 seq = 0;
            f64 sentAt = 0;
            std::memcpy(&seq, e.data.data(), 4);
            std::memcpy(&sentAt, e.data.data() + 4, 8);
            if (e.channel == ch::kSnapshotChannel) {
                r.snapshots.push_back(seq);
            } else {
                r.control.push_back(seq);
                r.controlLatency.add(now - sentAt);
            }
        }
        ev.clear();
    };
    for (u32 i = 0; i < packets; ++i) {
        REQUIRE(client.send(*c, ch::kSnapshotChannel, stamp(i, now)));
        REQUIRE(client.send(*c, ch::kControlChannel, stamp(i, now)));
        now += 1.0; // 1 kHz 송신, 1 ms 해상도로 관측
        collect();
    }
    for (int i = 0; i < 10000 && client.inFlight() > 0; ++i) {
        now += 1.0;
        collect();
    }
    r.stats = client.simulatedStats();
    return r;
}

} // namespace

TEST_CASE("integration: simulation matrix of loss and latency") {
    constexpr u32 kPackets = 4000;
    for (const f64 loss : {0.0, 0.01, 0.05, 0.10, 0.30}) {
        for (const f64 latency : {10.0, 50.0, 100.0, 250.0}) {
            CAPTURE(loss);
            CAPTURE(latency);
            const CellResult r = runCell(loss, latency, 42, kPackets);

            REQUIRE(r.control.size() == kPackets);
            for (u32 i = 0; i < kPackets; ++i) {
                REQUIRE(r.control[i] == i);
            }
            CHECK(r.controlLatency.min() >= latency * 0.8 - 1.0);

            for (usize i = 1; i < r.snapshots.size(); ++i) {
                REQUIRE(r.snapshots[i] > r.snapshots[i - 1]);
            }
            const f64 observedLoss = static_cast<f64>(r.stats.dropped) / kPackets;
            const f64 sigma = std::sqrt(loss * (1 - loss) / kPackets);
            CHECK(std::abs(observedLoss - loss) <= 5 * sigma + 1e-9);
            CHECK(r.snapshots.size() + r.stats.dropped + r.stats.droppedStale == kPackets);
            if (loss == 0) {
                CHECK(r.stats.retransmitted == 0);
            } else {
                CHECK(r.stats.retransmitted > 0);
            }
            MESSAGE("loss " << loss * 100 << "% latency " << latency << " ms: snapshots " << r.snapshots.size()
                            << "/" << kPackets << ", stale " << r.stats.droppedStale << ", control p50 "
                            << r.controlLatency.percentile(50) << " ms p99 " << r.controlLatency.percentile(99) << " ms");

            const CellResult again = runCell(loss, latency, 42, kPackets);
            CHECK(again.snapshots == r.snapshots);
        }
    }
}
