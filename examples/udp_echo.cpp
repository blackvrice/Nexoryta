// UDP 에코 — Nexoryta Packet v1 (체크섬) 틀.
//   udp_echo server <포트>             받은 패킷을 돌려준다
//   udp_echo client <host:port> [n]     n 개를 보내고 왕복 시간을 출력한다 (응답이 없으면 다시 보낸다)
//   udp_echo selftest                   한 프로세스에서 서버 스레드 + 클라이언트 (IPv4 loopback)
#include <nexoryta/base/Statistics.hpp>
#include <nexoryta/packet/Packet.hpp>
#include <nexoryta/udp/UdpSocket.hpp>

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

using namespace nexoryta;
using namespace std::chrono_literals;

namespace {

constexpr u32 kProtocol = 0x4543484F; // "ECHO"

int serve(UdpSocket& sock, const std::atomic<bool>* stop) {
    std::array<std::byte, 2048> buf{};
    while (stop == nullptr || !*stop) {
        auto ready = sock.waitReadable(100ms);
        if (!ready) {
            std::fprintf(stderr, "wait: %s\n", ready.error().describe().c_str());
            return 1;
        }
        if (!*ready) {
            continue;
        }
        auto d = sock.receiveFrom(buf);
        if (!d) {
            continue; // 다른 쪽이 사라진 경우 등 — 서버는 계속한다
        }
        const std::span<const u8> bytes(reinterpret_cast<const u8*>(buf.data()), d->bytes);
        if (!decodePacket(bytes, kProtocol)) {
            continue; // 깨진 · 남의 패킷은 버린다
        }
        (void)sock.sendTo(d->from, std::span<const std::byte>(buf.data(), d->bytes));
    }
    return 0;
}

int client(const Endpoint& to, int count) {
    auto sock = UdpSocket::open(to.family());
    if (!sock) {
        std::fprintf(stderr, "open: %s\n", sock.error().describe().c_str());
        return 1;
    }
    std::vector<u8> pkt;
    std::array<std::byte, 2048> buf{};
    double total = 0;
    for (int i = 0; i < count; ++i) {
        PacketHeader h;
        h.protocolId = kProtocol;
        h.sequence = static_cast<u16>(i);
        const std::string text = "ping " + std::to_string(i);
        if (!encodePacket(h, std::span(reinterpret_cast<const u8*>(text.data()), text.size()), true, pkt)) {
            return 1;
        }
        bool ok = false;
        for (int attempt = 0; attempt < 20 && !ok; ++attempt) {
            const auto t0 = networkNow();
            if (auto s = sock->sendTo(to, std::as_bytes(std::span(pkt))); !s) {
                std::fprintf(stderr, "send: %s\n", s.error().describe().c_str());
                return 1;
            }
            while (*sock->waitReadable(200ms)) {
                auto d = sock->receiveFrom(buf);
                if (!d) {
                    break;
                }
                auto p = decodePacket(std::span(reinterpret_cast<const u8*>(buf.data()), d->bytes), kProtocol);
                if (p && p->header.sequence == h.sequence) {
                    const double ms = static_cast<double>(networkNow().microseconds - t0.microseconds) / 1000.0;
                    total += ms;
                    ok = true;
                    break;
                }
            }
        }
        if (!ok) {
            std::fprintf(stderr, "no reply for %d\n", i);
            return 1;
        }
    }
    std::printf("%d replies from %s, mean RTT %.3f ms\n", count, to.toString().c_str(), total / count);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "selftest";
    if (mode == "server" && argc > 2) {
        auto port = parsePort(argv[2]);
        auto sock = port ? UdpSocket::bind(Endpoint::anyIPv4(*port)) : NetworkResult<UdpSocket>(std::unexpected(port.error()));
        if (!sock) {
            std::fprintf(stderr, "bind: %s\n", sock.error().describe().c_str());
            return 1;
        }
        std::printf("echo server on %s\n", sock->localEndpoint()->toString().c_str());
        return serve(*sock, nullptr);
    }
    if (mode == "client" && argc > 2) {
        auto to = Endpoint::parse(argv[2]);
        if (!to) {
            std::fprintf(stderr, "%s\n", to.error().describe().c_str());
            return 1;
        }
        return client(*to, argc > 3 ? std::atoi(argv[3]) : 10);
    }
    if (mode == "selftest") {
        auto sock = UdpSocket::bind(Endpoint::loopbackIPv4(0));
        if (!sock) {
            std::fprintf(stderr, "bind: %s\n", sock.error().describe().c_str());
            return 1;
        }
        const Endpoint at = *sock->localEndpoint();
        std::atomic<bool> stop{false};
        std::thread server([&] { serve(*sock, &stop); });
        const int rc = client(at, 20);
        stop = true;
        server.join();
        return rc;
    }
    std::fprintf(stderr, "usage: udp_echo server <port> | client <host:port> [n] | selftest\n");
    return 2;
}
