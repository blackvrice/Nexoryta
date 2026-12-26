// 악의적 · 깨진 입력: 패킷 디코더 · 주소 파서 · 링크 명세 · 세션 상한. 실패는 오류값이어야 하고 충돌 · 무한 루프 ·
// 과도한 할당이 없어야 한다.
#include <algorithm>

#include <doctest/doctest.h>

#include <nexoryta/address/Endpoint.hpp>
#include <nexoryta/packet/Packet.hpp>
#include <nexoryta/session/SessionManager.hpp>
#include <nexoryta/simulation/SimulatedTransport.hpp>
#include <nexoryta/transport/LoopbackTransport.hpp>

#include <axiontela/random/CounterRng.hpp>

#include <string>
#include <vector>

using namespace nexoryta;
using namespace std::chrono_literals;

TEST_CASE("security: every truncation of a valid packet is rejected") {
    PacketHeader h;
    h.protocolId = 7;
    std::vector<u8> payload(100, 0x42);
    std::vector<u8> out;
    REQUIRE(encodePacket(h, payload, true, out));
    for (usize n = 0; n < out.size(); ++n) {
        CAPTURE(n);
        CHECK_FALSE(decodePacket(std::span<const u8>(out).first(n), 7u).has_value());
    }
    std::vector<u8> longer(out.size() + 1, u8{0}); // 복사 + push_back 은 GCC 14 Release 에서 -Warray-bounds 오탐을 낸다
    std::copy(out.begin(), out.end(), longer.begin());
    CHECK_FALSE(decodePacket(longer, 7u).has_value()); // 길이 필드와 맞지 않는 꼬리
}

TEST_CASE("security: random datagrams never decode as checksummed packets by accident") {
    axiontela::random::CounterRng rng(1234);
    u32 accepted = 0;
    std::vector<u8> buf;
    for (int i = 0; i < 20000; ++i) {
        buf.resize(rng.nextU64() % 64);
        for (auto& b : buf) {
            b = static_cast<u8>(rng.nextU64());
        }
        if (buf.size() >= kPacketHeaderSize) {
            buf[4] = kPacketVersion; // 버전 · 플래그를 맞춰 체크섬 검사까지 가게 한다
            buf[6] = kPacketFlagChecksum;
        }
        if (auto d = decodePacket(buf, std::nullopt)) {
            ++accepted;
        }
    }
    CHECK(accepted == 0);
}

TEST_CASE("security: length field larger than the datagram is rejected") {
    std::vector<u8> pkt(kPacketHeaderSize, 0);
    pkt[4] = kPacketVersion;
    pkt[10] = 0xFF;
    pkt[11] = 0xFF;
    const auto r = decodePacket(pkt, std::nullopt);
    REQUIRE_FALSE(r);
    CHECK(r.error().code == NetworkErrorCode::MalformedPacket);
}

TEST_CASE("security: hostile reader input does not allocate or overrun") {
    // 아주 큰 varint 길이의 문자열 — 상한으로 거절
    const std::vector<u8> evil{0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 'a'};
    PacketReader r(evil);
    (void)r.string(1024);
    CHECK(r.error());
    const std::vector<u8> overlong(11, 0x80); // 끝나지 않는 varint
    PacketReader r2(overlong);
    (void)r2.varU();
    CHECK(r2.error());
}

TEST_CASE("security: address parsers reject hostile text") {
    std::vector<std::string> inputs{std::string(10000, '1'), std::string(1000, ':'), "1.2.3.4%00", "[::1]:80\n",
                                    "::ffff:999.1.1.1", "1.2.3.4:80:80", std::string("1.2.3.4\0", 8), "[" + std::string(500, 'f') + "]:1",
                                    "fe80::1%99999999999", "0x7f.0.0.1", "127.1", "1.2.3.4/"};
    for (const auto& s : inputs) {
        CAPTURE(s.size());
        CHECK_FALSE(IpAddress::parse(s).has_value());
        CHECK_FALSE(Endpoint::parse(s).has_value());
        CHECK_FALSE(Subnet::parse(s).has_value());
    }
    CHECK_FALSE(isValidHostname(std::string(300, 'a')));
}

TEST_CASE("security: link specification limits") {
    for (const char* s : {"latency=1e308", "loss=nan", "loss=inf", "kbps=-1", "seed=-1", "dup=2", "reorder=-0.1",
                          "burst_loss=1.5", "latency=10,,loss=0.1"}) {
        CAPTURE(s);
        CHECK_FALSE(parseSimulatedLink(s).has_value());
    }
}

TEST_CASE("security: connection flood is bounded by the session limits") {
    LoopbackNetwork hub;
    LoopbackTransport st(hub);
    SessionManagerOptions o;
    o.limits.maxConnections = 8;
    o.limits.maxConnectionsPerAddress = 8;
    o.limits.maxPendingHandshakes = 4;
    o.limits.handshakeTimeout = 100ms;
    auto server = SessionManager::create(st, o);
    REQUIRE(server);
    REQUIRE(server->listen({"srv", 0}));
    std::vector<std::unique_ptr<LoopbackTransport>> attackers;
    for (int i = 0; i < 12; ++i) {
        attackers.push_back(std::make_unique<LoopbackTransport>(hub));
        (void)attackers.back()->connect({"srv", 0}); // 전송 계층 상한 (8 + 4) 안
    }
    std::vector<SessionEvent> ev;
    server->update(NetworkTimestamp{0}, ev);
    auto s = server->stats();
    CHECK(s.handshaking == 4); // 대기 핸드셰이크 상한
    CHECK(s.rejectedFull == 8);
    // 아무것도 보내지 않는 연결은 핸드셰이크 시간 초과로 치워진다
    ev.clear();
    server->update(NetworkTimestamp{200'000}, ev);
    CHECK(server->stats().handshaking == 0);
    CHECK(server->stats().handshakeTimeouts == 4);
}
