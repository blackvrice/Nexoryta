// 기본 벤치마크: 패킷 인코드/디코드, CRC-32, 버퍼 풀, 루프백 전송 처리량, 흉내 링크, UDP localhost 왕복, ENet localhost 왕복.
// 사용: nexoryta_bench [빠르게 = quick]. Release 빌드에서 잰다. 값은 기계 · 부하에 따라 달라진다 — 비교용 기준선.
#include <nexoryta/buffer/Buffer.hpp>
#include <nexoryta/diagnostics/Metrics.hpp>
#include <nexoryta/enet/EnetTransport.hpp>
#include <nexoryta/packet/Packet.hpp>
#include <nexoryta/simulation/SimulatedTransport.hpp>
#include <nexoryta/transport/LoopbackTransport.hpp>
#include <nexoryta/udp/UdpSocket.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace nexoryta;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

namespace {

volatile u64 g_sink = 0;

double seconds(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double>(b - a).count();
}

void report(const char* name, double value, const char* unit, const std::string& extra = {}) {
    std::printf("%-34s %14.2f %-10s %s\n", name, value, unit, extra.c_str());
}

void benchPacket(u64 n) {
    std::vector<u8> payload(1000, 0x5A);
    std::vector<u8> out;
    out.reserve(2048);
    auto t0 = Clock::now();
    for (u64 i = 0; i < n; ++i) {
        PacketHeader h;
        h.protocolId = 1;
        h.sequence = static_cast<u16>(i);
        (void)encodePacket(h, payload, true, out);
        g_sink += out.size();
    }
    auto t1 = Clock::now();
    for (u64 i = 0; i < n; ++i) {
        auto d = decodePacket(out, 1u);
        g_sink += d ? d->payload.size() : 0;
    }
    auto t2 = Clock::now();
    report("packet v1 encode (1000 B + CRC)", n / seconds(t0, t1) / 1e6, "M pkt/s",
           std::to_string(static_cast<int>(n * 1016 / seconds(t0, t1) / 1e6)) + " MB/s");
    report("packet v1 decode (1000 B + CRC)", n / seconds(t1, t2) / 1e6, "M pkt/s");
}

void benchCrc(u64 megabytes) {
    std::vector<u8> data(1 << 20, 0xA5);
    auto t0 = Clock::now();
    u32 c = 0;
    for (u64 i = 0; i < megabytes; ++i) {
        c = crc32(data, c);
    }
    g_sink += c;
    report("crc32", megabytes / seconds(t0, Clock::now()), "MB/s");
}

void benchPool(u64 n) {
    BufferPool pool(1500, 64);
    auto t0 = Clock::now();
    for (u64 i = 0; i < n; ++i) {
        auto b = pool.acquire();
        g_sink += b ? b->capacity() : 0;
    }
    report("buffer pool acquire+release", n / seconds(t0, Clock::now()) / 1e6, "M op/s");
}

void benchLoopback(u64 n) {
    LoopbackNetwork hub;
    LoopbackTransport server(hub);
    LoopbackTransport client(hub);
    (void)server.listen({"b", 0}, 1);
    const auto c = *client.connect({"b", 0});
    std::vector<TransportEvent> ev;
    server.poll(ev);
    std::vector<std::byte> msg(256);
    auto t0 = Clock::now();
    u64 got = 0;
    for (u64 i = 0; i < n; ++i) {
        (void)client.send(c, legacy::kBulkChannel, msg);
        if ((i & 255) == 255) {
            ev.clear();
            server.poll(ev);
            got += ev.size();
        }
    }
    ev.clear();
    server.poll(ev);
    got += ev.size();
    const double s = seconds(t0, Clock::now());
    report("loopback transport (256 B)", got / s / 1e6, "M msg/s", std::to_string(static_cast<int>(got * 256 / s / 1e6)) + " MB/s");
}

void benchSimulated(u64 n) {
    LoopbackNetwork hub;
    LoopbackTransport server(hub);
    LoopbackTransport inner(hub);
    double now = 0;
    SimulatedTransport client(inner, {.latencyMs = 50, .jitterMs = 10, .lossRate = 0.05, .seed = 1}, [&] { return now; });
    (void)server.listen({"b", 0}, 1);
    const auto c = *client.connect({"b", 0});
    std::vector<TransportEvent> ev;
    server.poll(ev);
    std::vector<std::byte> msg(64);
    auto t0 = Clock::now();
    for (u64 i = 0; i < n; ++i) {
        (void)client.send(c, static_cast<ChannelId>(i % 3), msg);
        if ((i & 63) == 63) {
            now += 1;
            client.flush();
            ev.clear();
            server.poll(ev);
        }
    }
    report("simulated link send+deliver", n / seconds(t0, Clock::now()) / 1e6, "M msg/s");
}

void benchUdpRoundTrip(int n) {
    auto server = UdpSocket::bind(Endpoint::loopbackIPv4(0));
    auto client = UdpSocket::bind(Endpoint::loopbackIPv4(0));
    if (!server || !client) {
        std::printf("udp: bind failed\n");
        return;
    }
    const Endpoint at = *server->localEndpoint();
    std::atomic<bool> stop{false};
    std::thread echo([&] {
        std::array<std::byte, 1500> buf{};
        while (!stop) {
            if (auto r = server->waitReadable(20ms); r && *r) {
                if (auto d = server->receiveFrom(buf)) {
                    (void)server->sendTo(d->from, std::span<const std::byte>(buf.data(), d->bytes));
                }
            }
        }
    });
    std::array<std::byte, 64> msg{};
    std::array<std::byte, 1500> buf{};
    LatencyHistogram h;
    int lost = 0;
    for (int i = 0; i < n; ++i) {
        const auto t0 = Clock::now();
        (void)client->sendTo(at, msg);
        if (auto r = client->waitReadable(200ms); r && *r) {
            (void)client->receiveFrom(buf);
            h.add(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        } else {
            ++lost; // 첫 데이터그램이 버려지는 호스트가 있다 (docs/DEVELOPMENT_LOG.md)
        }
    }
    stop = true;
    echo.join();
    report("udp localhost RTT p50 (64 B)", h.percentile(50) * 1000, "us",
           "p99 " + std::to_string(static_cast<int>(h.percentile(99) * 1000)) + " us, timeouts " + std::to_string(lost));
}

void benchEnet(int n) {
    auto server = EnetTransport::create();
    auto client = EnetTransport::create();
    if (!server || !client || !(*server)->listen({"127.0.0.1", 0}, 4)) {
        std::printf("enet: setup failed\n");
        return;
    }
    const auto c = *(*client)->connect({"127.0.0.1", (*server)->boundPort()});
    std::vector<TransportEvent> ev;
    bool connected = false;
    const auto deadline = Clock::now() + 10s;
    while (!connected && Clock::now() < deadline) {
        (*server)->poll(ev);
        ev.clear();
        (*client)->poll(ev);
        for (auto& e : ev) {
            connected = connected || e.type == TransportEvent::Type::Connected;
        }
        ev.clear();
        (*client)->wait(1);
    }
    std::vector<std::byte> msg(64);
    LatencyHistogram h;
    for (int i = 0; i < n; ++i) {
        const auto t0 = Clock::now();
        (void)(*client)->send(c, legacy::kControlChannel, msg);
        (*client)->flush();
        bool got = false;
        while (!got && Clock::now() - t0 < 1s) {
            ev.clear();
            (*server)->poll(ev);
            for (auto& e : ev) {
                if (e.type == TransportEvent::Type::Received) {
                    (void)(*server)->send(e.connection, e.channel, e.data);
                    (*server)->flush();
                }
            }
            ev.clear();
            (*client)->poll(ev);
            for (auto& e : ev) {
                got = got || e.type == TransportEvent::Type::Received;
            }
        }
        h.add(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
    }
    report("enet localhost reliable RTT p50", h.percentile(50) * 1000, "us",
           "p99 " + std::to_string(static_cast<int>(h.percentile(99) * 1000)) + " us (busy poll)");
}

} // namespace

int main(int argc, char** argv) {
    const bool quick = argc > 1 && std::strcmp(argv[1], "quick") == 0;
    const u64 scale = quick ? 1 : 10;
    std::printf("Nexoryta benchmarks (%s)\n", quick ? "quick" : "full");
    benchPacket(100'000 * scale);
    benchCrc(64 * scale);
    benchPool(1'000'000 * scale);
    benchLoopback(200'000 * scale);
    benchSimulated(200'000 * scale);
    benchUdpRoundTrip(static_cast<int>(200 * scale));
    benchEnet(static_cast<int>(100 * scale));
    return g_sink == 0xFFFFFFFFFFFFFFFFull ? 1 : 0;
}
