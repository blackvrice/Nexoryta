// 기본 벤치마크: 패킷 인코드/디코드, CRC-32, 버퍼 풀, 루프백 전송 처리량, 흉내 링크, UDP localhost 왕복, ENet localhost 왕복.
// 사용: nexoryta_bench [빠르게 = quick]. Release 빌드에서 잰다. 값은 기계 · 부하에 따라 달라진다 — 비교용 기준선.
#include <nexoryta/buffer/Buffer.hpp>
#include <nexoryta/buffer/BufferPoolOptimized.hpp>
#include <nexoryta/diagnostics/Metrics.hpp>
#include <nexoryta/enet/EnetTransport.hpp>
#include <nexoryta/eventloop/EventLoop.hpp>
#include <nexoryta/framing/Framing.hpp>
#include <nexoryta/packet/Packet.hpp>
#include <nexoryta/simulation/SimulatedTransport.hpp>
#include <nexoryta/tcp/Tcp.hpp>
#include <nexoryta/transport/LoopbackTransport.hpp>
#include <nexoryta/udp/UdpSocket.hpp>

#include <algorithm>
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
    report("packet v1 encode (1000 B + CRC)", static_cast<double>(n) / seconds(t0, t1) / 1e6, "M pkt/s",
           std::to_string(static_cast<int>(static_cast<double>(n * 1016) / seconds(t0, t1) / 1e6)) + " MB/s");
    report("packet v1 decode (1000 B + CRC)", static_cast<double>(n) / seconds(t1, t2) / 1e6, "M pkt/s");
}

void benchCrc(u64 megabytes) {
    std::vector<u8> data(1 << 20, 0xA5);
    auto t0 = Clock::now();
    u32 c = 0;
    for (u64 i = 0; i < megabytes; ++i) {
        c = crc32(data, c);
    }
    g_sink += c;
    report("crc32", static_cast<double>(megabytes) / seconds(t0, Clock::now()), "MB/s");
}

void benchPool(u64 n) {
    BufferPool pool(1500, 64);
    auto t0 = Clock::now();
    for (u64 i = 0; i < n; ++i) {
        auto b = pool.acquire();
        g_sink += b ? b->capacity() : 0;
    }
    report("buffer pool acquire+release", static_cast<double>(n) / seconds(t0, Clock::now()) / 1e6, "M op/s");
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
    report("loopback transport (256 B)", static_cast<double>(got) / s / 1e6, "M msg/s", std::to_string(static_cast<int>(static_cast<double>(got * 256) / s / 1e6)) + " MB/s");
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
    report("simulated link send+deliver", static_cast<double>(n) / seconds(t0, Clock::now()) / 1e6, "M msg/s");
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

void benchTieredPool(u64 n) {
    TieredBufferPool pool(16u << 20);
    auto t0 = Clock::now();
    for (u64 i = 0; i < n; ++i) {
        auto b = pool.acquire(1024);
        if (b) {
            g_sink += b->capacity();
            pool.release(std::move(*b));
        }
    }
    report("tiered pool (1KB) acq+rel", static_cast<double>(n) / seconds(t0, Clock::now()) / 1e6, "M op/s");
}

void benchFraming(u64 n) {
    LengthPrefixedFramer framer(LengthPrefixFormat::U32BE);
    std::vector<std::byte> payload(256, std::byte{0x42});
    ByteBuffer wire(usize{64} << 20);
    std::vector<std::byte> out;
    auto t0 = Clock::now();
    for (u64 i = 0; i < n; ++i) {
        wire.clear();
        (void)framer.encode(payload, wire);
        (void)framer.tryDecode(wire, out);
        g_sink += out.size();
    }
    report("framing u32be enc+dec (256 B)", static_cast<double>(n) / seconds(t0, Clock::now()) / 1e6, "M msg/s");
}

void benchTcpThroughput(usize chunkSize, usize totalBytes) {
    auto listener = TcpListener::bind(Endpoint::loopbackIPv4(0));
    if (!listener) {
        std::printf("tcp: bind failed\n");
        return;
    }
    const auto addr = *listener->localEndpoint();
    auto client = TcpSocket::connect(addr);
    auto acc = listener->accept(3000ms);
    if (!client || !acc) {
        std::printf("tcp: connect/accept failed\n");
        return;
    }
    std::thread reader([&] {
        std::vector<std::byte> buf(chunkSize);
        usize got = 0;
        while (got < totalBytes) {
            auto r = acc->connection.receive(buf);
            if (!r || *r == 0) {
                break;
            }
            got += *r;
        }
        g_sink += got;
    });
    std::vector<std::byte> chunk(chunkSize, std::byte{0x5A});
    auto t0 = Clock::now();
    usize sent = 0;
    while (sent < totalBytes) {
        const usize toSend = std::min(chunkSize, totalBytes - sent);
        if (!client->sendAll(std::span<const std::byte>(chunk.data(), toSend))) {
            break;
        }
        sent += toSend;
    }
    reader.join();
    const double s = seconds(t0, Clock::now());
    const std::string label = "tcp loopback (" + std::to_string(chunkSize / 1024) + " KB chunks)";
    report(label.c_str(), (static_cast<double>(sent) / (1024.0 * 1024.0)) / s, "MB/s");
}

void benchEventLoopWakeup(int n) {
    auto loopRes = EventLoop::create();
    if (!loopRes) {
        return;
    }
    auto& loop = **loopRes;
    LatencyHistogram h;
    std::atomic<int> remaining{n};
    std::atomic<i64> sentNs{0};
    std::thread runner([&] { loop.run(); });
    while (!loop.isRunning()) {
        std::this_thread::yield();
    }
    for (int i = 0; i < n; ++i) {
        std::atomic<bool> done{false};
        const auto t0 = Clock::now();
        loop.post([&] {
            const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
            h.add(ms);
            done.store(true, std::memory_order_release);
        });
        while (!done.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
    }
    loop.stop();
    runner.join();
    (void)remaining;
    (void)sentNs;
    const std::string label = std::string("eventloop wakeup (") + std::string(loop.backendName()) + ") p50";
    report(label.c_str(), h.percentile(50) * 1000, "us",
           "p99 " + std::to_string(static_cast<int>(h.percentile(99) * 1000)) + " us");
}

void benchConcurrentConnections(int count) {
    auto listener = TcpListener::bind(Endpoint::loopbackIPv4(0), 256);
    if (!listener) {
        return;
    }
    const auto addr = *listener->localEndpoint();
    std::vector<TcpSocket> serverConns;
    serverConns.reserve(static_cast<usize>(count));
    std::thread acceptor([&] {
        for (int i = 0; i < count; ++i) {
            auto acc = listener->accept(5000ms);
            if (!acc) {
                break;
            }
            serverConns.push_back(std::move(acc->connection));
        }
    });
    std::vector<TcpSocket> clientConns;
    clientConns.reserve(static_cast<usize>(count));
    auto t0 = Clock::now();
    for (int i = 0; i < count; ++i) {
        auto c = TcpSocket::connect(addr);
        if (c) {
            clientConns.push_back(std::move(*c));
        }
    }
    acceptor.join();
    const double s = seconds(t0, Clock::now());
    report("tcp concurrent connect/accept", static_cast<double>(serverConns.size()) / s, "conn/s",
           std::to_string(serverConns.size()) + "/" + std::to_string(count) + " active");
}

} // namespace

int main(int argc, char** argv) {
    const bool quick = argc > 1 && std::strcmp(argv[1], "quick") == 0;
    const u64 scale = quick ? 1 : 10;
    std::printf("Nexoryta benchmarks (%s)\n", quick ? "quick" : "full");
    benchPacket(100'000 * scale);
    benchCrc(64 * scale);
    benchPool(1'000'000 * scale);
    benchTieredPool(200'000 * scale);
    benchFraming(200'000 * scale);
    benchLoopback(200'000 * scale);
    benchSimulated(200'000 * scale);
    benchTcpThroughput(4096, 16u * 1024 * 1024);
    benchTcpThroughput(65536, 32u * 1024 * 1024);
    benchEventLoopWakeup(static_cast<int>(500 * scale));
    benchConcurrentConnections(quick ? 100 : 500);
    benchUdpRoundTrip(static_cast<int>(200 * scale));
    benchEnet(static_cast<int>(100 * scale));
    return g_sink == 0xFFFFFFFFFFFFFFFFull ? 1 : 0;
}
