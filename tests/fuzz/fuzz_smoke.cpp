// 결정적 퍼저 (libFuzzer 없이 도는 무작위 변형 회귀). 인자: 반복 수 (기본 10000), seed (기본 1).
// 유효한 패킷 · 주소 · 링크 명세를 비트 뒤집기 · 자르기 · 끼워 넣기로 변형해 파서에 넣는다. 충돌 · 단언 · 새니타이저 오류가
// 없으면 성공. 디코드에 성공한 패킷은 다시 인코드해 같은 바이트인지 확인한다 (왕복 불변식).
#include <nexoryta/address/Endpoint.hpp>
#include <nexoryta/packet/Packet.hpp>
#include <nexoryta/simulation/SimulatedTransport.hpp>
#include <nexoryta/transport/Transport.hpp>

#include <axiontela/random/CounterRng.hpp>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace nexoryta;

namespace {

template <class Bytes>
void mutate(Bytes& b, axiontela::random::CounterRng& rng) {
    const u64 op = rng.nextU64() % 4;
    if (op == 0 && !b.empty()) {
        b[rng.nextU64() % b.size()] ^= static_cast<typename Bytes::value_type>(1u << (rng.nextU64() % 8));
    } else if (op == 1 && !b.empty()) {
        b.resize(rng.nextU64() % b.size());
    } else if (op == 2) {
        b.insert(b.begin() + static_cast<std::ptrdiff_t>(b.empty() ? 0 : rng.nextU64() % b.size()),
                 static_cast<typename Bytes::value_type>(rng.nextU64()));
    } else if (!b.empty()) {
        b[rng.nextU64() % b.size()] = static_cast<typename Bytes::value_type>(rng.nextU64());
    }
}

int fail(const char* what, u64 iteration) {
    std::fprintf(stderr, "fuzz_smoke: invariant broken (%s) at iteration %llu\n", what,
                 static_cast<unsigned long long>(iteration));
    return 1;
}

} // namespace

int main(int argc, char** argv) {
    const u64 iterations = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 10000;
    const u64 seed = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1;
    axiontela::random::CounterRng rng(seed);

    const std::vector<std::string> addressSeeds{"127.0.0.1:7777", "[::1]:80", "[fe80::1%3]:9", "10.0.0.0/8",
                                                "2001:db8::/32", "::ffff:1.2.3.4", "localhost:1"};
    const std::vector<std::string> specSeeds{"latency=80,jitter=10,loss=0.05,kbps=512", "dup=0.1,reorder=0.2",
                                             "burst_enter=0.1,burst_exit=0.5,burst_loss=1,seed=4"};
    u64 decoded = 0;
    for (u64 i = 0; i < iterations; ++i) {
        // 패킷
        PacketHeader h;
        h.protocolId = static_cast<u32>(rng.nextU64());
        h.type = static_cast<u8>(rng.nextU64());
        h.channel = static_cast<u8>(rng.nextU64());
        h.sequence = static_cast<u16>(rng.nextU64());
        std::vector<u8> payload(rng.nextU64() % 300);
        for (auto& b : payload) {
            b = static_cast<u8>(rng.nextU64());
        }
        std::vector<u8> pkt;
        if (!encodePacket(h, payload, (rng.nextU64() & 1) != 0, pkt)) {
            return fail("encode of a valid packet", i);
        }
        const u64 rounds = rng.nextU64() % 4;
        for (u64 m = 0; m < rounds; ++m) {
            mutate(pkt, rng);
        }
        if (auto d = decodePacket(pkt, std::nullopt)) {
            ++decoded;
            std::vector<u8> again;
            const std::vector<u8> body(d->payload.begin(), d->payload.end());
            if (!encodePacket(d->header, body, d->header.hasChecksum(), again) || again != pkt) {
                return fail("decode/encode round trip", i);
            }
        }
        // 주소
        std::string a = addressSeeds[rng.nextU64() % addressSeeds.size()];
        mutate(a, rng);
        if (auto e = Endpoint::parse(a)) {
            if (auto back = Endpoint::parse(e->toString()); !back || !(*back == *e)) {
                return fail("endpoint print/parse round trip", i);
            }
        }
        (void)Subnet::parse(a);
        (void)TransportEndpoint::parse(a, 1);
        // 링크 명세
        std::string s = specSeeds[rng.nextU64() % specSeeds.size()];
        mutate(s, rng);
        (void)parseSimulatedLink(s);
    }
    std::printf("fuzz_smoke: %llu iterations, %llu mutated packets still decoded (seed %llu)\n",
                static_cast<unsigned long long>(iterations), static_cast<unsigned long long>(decoded),
                static_cast<unsigned long long>(seed));
    return 0;
}
