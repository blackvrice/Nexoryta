// UDP 에코 (localhost 실제 소켓): Packet v1 틀 + 체크섬 + 정지-대기 재전송 + 지연 히스토그램. IPv4 와 (있으면) IPv6.
#include <doctest/doctest.h>

#include <nexoryta/diagnostics/Metrics.hpp>
#include <nexoryta/packet/Packet.hpp>
#include <nexoryta/udp/UdpSocket.hpp>

#include <array>
#include <atomic>
#include <thread>
#include <vector>

using namespace nexoryta;
using namespace std::chrono_literals;

namespace {

constexpr u32 kProtocol = 0x4E585954;

struct EchoResult {
    u32 delivered = 0;
    u32 retries = 0;
    LatencyHistogram rtt;
};

// 서버 스레드: 받은 패킷을 검증하고 그대로 돌려준다
EchoResult runEcho(Endpoint serverAt, Endpoint clientAt, u32 count) {
    auto server = UdpSocket::bind(serverAt);
    REQUIRE(server);
    auto client = UdpSocket::bind(clientAt);
    REQUIRE(client);
    const Endpoint target = *server->localEndpoint();
    std::atomic<bool> stop{false};
    std::atomic<u32> malformed{0};
    std::thread echo([&] {
        std::array<std::byte, 2048> buf{};
        while (!stop) {
            auto ready = server->waitReadable(20ms);
            if (!ready || !*ready) {
                continue;
            }
            auto d = server->receiveFrom(buf);
            if (!d) {
                continue;
            }
            const std::span<const u8> bytes(reinterpret_cast<const u8*>(buf.data()), d->bytes);
            if (!decodePacket(bytes, kProtocol)) {
                ++malformed;
                continue;
            }
            (void)server->sendTo(d->from, std::span<const std::byte>(buf.data(), d->bytes));
        }
    });

    EchoResult r;
    std::vector<u8> packet;
    std::array<std::byte, 2048> buf{};
    for (u32 i = 0; i < count; ++i) {
        PacketHeader h;
        h.protocolId = kProtocol;
        h.type = 1;
        h.sequence = static_cast<u16>(i);
        std::vector<u8> payload(1 + (i * 37) % 1100, static_cast<u8>(i));
        REQUIRE(encodePacket(h, payload, true, packet));
        bool done = false;
        for (int attempt = 0; attempt < 30 && !done; ++attempt) {
            if (attempt > 0) {
                ++r.retries;
            }
            const auto sentAt = networkNow();
            REQUIRE(client->sendTo(target, std::as_bytes(std::span(packet))));
            while (true) {
                auto ready = client->waitReadable(100ms);
                REQUIRE(ready);
                if (!*ready) {
                    break; // 다시 보낸다
                }
                auto d = client->receiveFrom(buf);
                REQUIRE(d);
                auto decoded = decodePacket(std::span<const u8>(reinterpret_cast<const u8*>(buf.data()), d->bytes), kProtocol);
                REQUIRE(decoded);
                if (decoded->header.sequence == h.sequence) {
                    r.rtt.add(static_cast<double>(networkNow().microseconds - sentAt.microseconds) / 1000.0);
                    CHECK(decoded->payload.size() == payload.size());
                    done = true;
                    break;
                }
                // 늦게 온 옛 응답 — 버린다
            }
        }
        REQUIRE(done);
        ++r.delivered;
    }
    stop = true;
    echo.join();
    CHECK(malformed == 0);
    return r;
}

} // namespace

TEST_CASE("integration: UDP echo over IPv4 loopback with Packet v1") {
    const auto r = runEcho(Endpoint::loopbackIPv4(0), Endpoint::loopbackIPv4(0), 500);
    CHECK(r.delivered == 500);
    MESSAGE("IPv4 echo: retries " << r.retries << ", RTT p50 " << r.rtt.percentile(50) << " ms, p99 "
                                  << r.rtt.percentile(99) << " ms");
}

TEST_CASE("integration: UDP echo over IPv6 loopback with Packet v1") {
    if (!UdpSocket::bind(Endpoint::loopbackIPv6(0))) {
        MESSAGE("IPv6 loopback unavailable — skipped");
        return;
    }
    const auto r = runEcho(Endpoint::loopbackIPv6(0), Endpoint::loopbackIPv6(0), 500);
    CHECK(r.delivered == 500);
    MESSAGE("IPv6 echo: retries " << r.retries << ", RTT p50 " << r.rtt.percentile(50) << " ms");
}
