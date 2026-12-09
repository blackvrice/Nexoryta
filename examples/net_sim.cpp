// 결정적 망 흉내: 명세 (예 "latency=80,jitter=10,loss=0.05,kbps=512") 로 1 초 동안 60 Hz 스냅숏 + 신뢰 명령을 보내고
// 도착 통계를 출력한다. 같은 seed 면 같은 결과.
#include <nexoryta/diagnostics/Metrics.hpp>
#include <nexoryta/simulation/SimulatedTransport.hpp>
#include <nexoryta/transport/LoopbackTransport.hpp>

#include <cstdio>
#include <cstring>
#include <string>

using namespace nexoryta;

int main(int argc, char** argv) {
    const std::string spec = argc > 1 ? argv[1] : "latency=80,jitter=10,loss=0.05";
    auto desc = parseSimulatedLink(spec);
    if (!desc) {
        std::fprintf(stderr, "%s\n", desc.error().describe().c_str());
        return 2;
    }
    LoopbackNetwork hub;
    LoopbackTransport server(hub);
    LoopbackTransport inner(hub);
    double now = 0;
    SimulatedTransport client(inner, *desc, [&] { return now; });
    if (!server.listen({"sim", 0}, 1)) {
        return 1;
    }
    const auto c = client.connect({"sim", 0});
    std::vector<TransportEvent> ev;
    server.poll(ev);
    ev.clear();
    LatencyHistogram snapshotLatency;
    LatencyHistogram commandLatency;
    u64 snapshots = 0;
    u64 commands = 0;
    for (int tick = 0; tick < 60 * 10; ++tick) { // 10 초
        std::byte stamp[8];
        std::memcpy(stamp, &now, 8);
        (void)client.send(*c, legacy::kSnapshotChannel, stamp);
        if (tick % 6 == 0) {
            (void)client.send(*c, legacy::kControlChannel, stamp);
        }
        for (int ms = 0; ms < 16; ++ms) {
            now += 1;
            client.flush();
            server.poll(ev);
            for (auto& e : ev) {
                if (e.type != TransportEvent::Type::Received) {
                    continue;
                }
                double sent = 0;
                std::memcpy(&sent, e.data.data(), 8);
                if (e.channel == legacy::kSnapshotChannel) {
                    ++snapshots;
                    snapshotLatency.add(now - sent);
                } else {
                    ++commands;
                    commandLatency.add(now - sent);
                }
            }
            ev.clear();
        }
    }
    client.drain(0);
    const auto& st = client.simulatedStats();
    std::printf("link: %s\n", describeSimulatedLink(*desc).c_str());
    std::printf("snapshots: %llu/600 delivered, %llu lost, %llu stale; latency p50 %.1f ms p99 %.1f ms\n",
                static_cast<unsigned long long>(snapshots), static_cast<unsigned long long>(st.dropped),
                static_cast<unsigned long long>(st.droppedStale), snapshotLatency.percentile(50), snapshotLatency.percentile(99));
    std::printf("commands:  %llu/100 delivered, %llu retransmitted; latency p50 %.1f ms p99 %.1f ms\n",
                static_cast<unsigned long long>(commands), static_cast<unsigned long long>(st.retransmitted),
                commandLatency.percentile(50), commandLatency.percentile(99));
    return 0;
}
