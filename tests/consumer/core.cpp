// Nexoryta::Core (모든 모듈) 소비자 — 실제 동작을 조금씩 확인한다: 버전, 패킷, 흉내 링크 + 루프백, 세션, ENet 생성.
#include <nexoryta/base/Version.hpp>
#include <nexoryta/enet/EnetTransport.hpp>
#include <nexoryta/packet/Packet.hpp>
#include <nexoryta/session/SessionManager.hpp>
#include <nexoryta/simulation/SimulatedTransport.hpp>
#include <nexoryta/transport/LoopbackTransport.hpp>

#include <cstdio>
#include <vector>

using namespace nexoryta;

int main() {
    std::printf("Nexoryta %s\n", NEXORYTA_VERSION_STRING);

    std::vector<u8> pkt;
    const std::vector<u8> payload{1, 2, 3};
    if (!encodePacket(PacketHeader{.protocolId = 1}, payload, true, pkt) || !decodePacket(pkt, 1u)) {
        std::puts("packet round trip failed");
        return 1;
    }

    LoopbackNetwork hub;
    LoopbackTransport server(hub);
    LoopbackTransport inner(hub);
    double now = 0;
    SimulatedTransport client(inner, {.latencyMs = 20}, [&] { return now; });
    auto sessions = SessionManager::create(server);
    if (!sessions || !sessions->listen({"srv", 0})) {
        return 1;
    }
    const auto c = client.connect({"srv", 0});
    std::vector<SessionEvent> ev;
    sessions->update(NetworkTimestamp{0}, ev);
    const std::vector<std::byte> hello{std::byte{'h'}, std::byte{'i'}};
    if (!c || !client.send(*c, legacy::kControlChannel, hello)) {
        return 1;
    }
    now = 25;
    client.flush();
    sessions->update(NetworkTimestamp{25'000}, ev);
    if (ev.size() != 2 || ev[1].type != SessionEvent::Type::Message) {
        std::puts("session did not receive the message");
        return 1;
    }
    auto enet = EnetTransport::create();
    if (!enet) {
        std::printf("ENet: %s\n", enet.error().describe().c_str());
        return 1;
    }
    std::printf("consumer_core OK (ENet %08x)\n", static_cast<unsigned>(EnetTransport::enetVersion()));
    return 0;
}
