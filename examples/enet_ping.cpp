// ENet (Genesyra 와 호환되는 기본 옵션) ping.
//   enet_ping server <포트>          접속을 받아 Control 채널 메시지를 그대로 돌려준다
//   enet_ping client <host:port>     10 번 ping 하고 RTT 를 출력한다
//   enet_ping selftest               한 프로세스 안에서 둘 다 (127.0.0.1)
#include <nexoryta/diagnostics/Metrics.hpp>
#include <nexoryta/enet/EnetTransport.hpp>

#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

using namespace nexoryta;

namespace {

void echoAll(EnetTransport& server) {
    std::vector<TransportEvent> ev;
    server.poll(ev);
    for (auto& e : ev) {
        if (e.type == TransportEvent::Type::Received) {
            (void)server.send(e.connection, e.channel, e.data);
        }
    }
}

int ping(EnetTransport& client, const TransportEndpoint& to, EnetTransport* inlineServer) {
    auto c = client.connect(to);
    if (!c) {
        std::fprintf(stderr, "connect: %s\n", c.error().describe().c_str());
        return 1;
    }
    std::vector<TransportEvent> ev;
    LatencyHistogram rtt;
    bool connected = false;
    int got = 0;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    NetworkTimestamp sentAt{};
    while (got < 10 && std::chrono::steady_clock::now() < deadline) {
        if (inlineServer != nullptr) {
            echoAll(*inlineServer);
        }
        ev.clear();
        client.poll(ev);
        for (auto& e : ev) {
            if (e.type == TransportEvent::Type::Connected) {
                connected = true;
                sentAt = networkNow();
                (void)client.send(*c, legacy::kControlChannel, std::vector<std::byte>(32));
            } else if (e.type == TransportEvent::Type::Received) {
                rtt.add(static_cast<double>(networkNow().microseconds - sentAt.microseconds) / 1000.0);
                if (++got < 10) {
                    sentAt = networkNow();
                    (void)client.send(*c, legacy::kControlChannel, std::vector<std::byte>(32));
                }
            } else if (e.type == TransportEvent::Type::Disconnected) {
                std::fprintf(stderr, "disconnected: %s\n", std::string(disconnectReasonName(e.reason)).c_str());
                return 1;
            }
        }
        client.wait(1);
    }
    if (!connected || got < 10) {
        std::fprintf(stderr, "ping failed (%d replies)\n", got);
        return 1;
    }
    std::printf("10 pings to %s: RTT p50 %.3f ms, max %.3f ms, ENet RTT estimate %.0f ms\n", to.describe().c_str(),
                rtt.percentile(50), rtt.max(), static_cast<double>(client.stats(*c).rttMs));
    client.disconnect(*c, DisconnectReason::ClientQuit);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "selftest";
    auto a = EnetTransport::create();
    if (!a) {
        std::fprintf(stderr, "%s\n", a.error().describe().c_str());
        return 1;
    }
    if (mode == "server" && argc > 2) {
        if (auto ok = (*a)->listen({"", static_cast<u16>(std::stoi(argv[2]))}, 32); !ok) {
            std::fprintf(stderr, "listen: %s\n", ok.error().describe().c_str());
            return 1;
        }
        std::printf("ENet echo on port %u\n", (*a)->boundPort());
        for (;;) {
            (*a)->wait(10);
            echoAll(**a);
        }
    }
    if (mode == "client" && argc > 2) {
        auto to = TransportEndpoint::parse(argv[2], 7777);
        if (!to) {
            std::fprintf(stderr, "%s\n", to.error().describe().c_str());
            return 2;
        }
        return ping(**a, *to, nullptr);
    }
    if (mode == "selftest") {
        if (!(*a)->listen({"127.0.0.1", 0}, 4)) {
            return 1;
        }
        auto b = EnetTransport::create();
        return b ? ping(**b, {"127.0.0.1", (*a)->boundPort()}, a->get()) : 1;
    }
    std::fprintf(stderr, "usage: enet_ping server <port> | client <host:port> | selftest\n");
    return 2;
}
