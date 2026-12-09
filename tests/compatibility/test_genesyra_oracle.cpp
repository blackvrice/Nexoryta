// 오라클 테스트: Genesyra 고정 커밋의 실제 전송 계층 코드 (tools/fetch_genesyra.cmake 로 꺼낸 것) 와 Nexoryta 를 같은 입력으로
// 돌려 결과를 견준다. Genesyra 쪽은 sbx::net, 이쪽은 nexoryta.
//   - Loopback: 연결 · 채널 · 끊기 · 가득 참 · 상대 없음 · 사라진 상대의 이벤트 순서
//   - Simulated: 같은 seed · 같은 송신이면 같은 시각에 같은 것이 도착한다 (난수 흐름 · 손실 · 지연 · 순서 규칙)
//   - parseSimulatedLink · parseEndpoint 의 수락 · 거절과 값
//   - ENet: 옛 서버 ↔ 새 클라이언트, 새 서버 ↔ 옛 클라이언트 (localhost 실제 UDP) — 접속 · 세 채널 · 끊기 이유
#include <doctest/doctest.h>

#include <nexoryta/enet/EnetTransport.hpp>
#include <nexoryta/simulation/SimulatedTransport.hpp>
#include <nexoryta/transport/LoopbackTransport.hpp>

#include "network/transport/EnetTransport.hpp"
#include "network/transport/LoopbackTransport.hpp"
#include "network/transport/SimulatedTransport.hpp"

#include "support/TestSupport.hpp"

#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace nx = nexoryta;
namespace old = sbx::net;

namespace {

// 이벤트를 두 쪽이 같은 글로 적는다
std::string describe(const old::TransportEvent& e) {
    std::ostringstream s;
    s << static_cast<int>(e.type) << ':' << e.connection << ':' << static_cast<int>(e.channel) << ':'
      << static_cast<int>(e.reason) << ':' << e.data.size();
    for (std::byte b : e.data) {
        s << '.' << static_cast<int>(b);
    }
    return s.str();
}

std::string describe(const nx::TransportEvent& e) {
    std::ostringstream s;
    s << static_cast<int>(e.type) << ':' << e.connection.value << ':' << static_cast<int>(e.channel) << ':'
      << static_cast<int>(e.reason) << ':' << e.data.size();
    for (std::byte b : e.data) {
        s << '.' << static_cast<int>(b);
    }
    return s.str();
}

template <class T>
std::vector<std::string> pollAll(T& t) {
    using Event = std::conditional_t<std::is_base_of_v<old::INetworkTransport, T>, old::TransportEvent, nx::TransportEvent>;
    std::vector<Event> ev;
    t.poll(ev);
    std::vector<std::string> out;
    for (const auto& e : ev) {
        out.push_back(describe(e));
    }
    return out;
}

std::vector<std::byte> bytes(nx::u8 v, nx::usize n = 1) {
    return std::vector<std::byte>(n, std::byte{v});
}

old::Channel oldChannel(nx::ChannelId c) {
    return static_cast<old::Channel>(c);
}

} // namespace

TEST_CASE("oracle: loopback event sequences are identical") {
    // 같은 시나리오를 두 구현에 — 각 단계의 poll 결과를 모은다
    auto runOld = [] {
        std::vector<std::string> log;
        old::LoopbackNetwork hub;
        old::LoopbackTransport server(hub);
        old::LoopbackTransport client(hub);
        auto mark = [&](const char* step, auto& t) {
            for (auto& s : pollAll(t)) {
                log.push_back(std::string(step) + " " + s);
            }
        };
        (void)client.connect({"nobody", 0});
        mark("nolistener", client);
        REQUIRE(server.listen({"w", 7777}, 2).has_value());
        const auto c1 = client.connect({"w", 0}).value();
        const auto c2 = client.connect({"w", 0}).value();
        const auto c3 = client.connect({"w", 0}).value(); // 가득 참
        (void)c3;
        mark("connect.client", client);
        mark("connect.server", server);
        for (nx::u8 ch = 0; ch < 3; ++ch) {
            client.send(c1, oldChannel(ch), bytes(static_cast<nx::u8>(10 + ch), ch + 1u));
        }
        client.send(c2, old::Channel::Bulk, bytes(99, 4));
        mark("send.server", server);
        client.disconnect(c1, old::DisconnectReason::ClientQuit);
        mark("disc.client", client);
        mark("disc.server", server);
        {
            old::LoopbackTransport temp(hub);
            REQUIRE(temp.listen({"tmp", 0}, 1).has_value());
            (void)client.connect({"tmp", 0});
            mark("tmp.client", client);
        }
        mark("gone.client", client);
        return log;
    };
    auto runNew = [] {
        std::vector<std::string> log;
        nx::LoopbackNetwork hub;
        nx::LoopbackTransport server(hub);
        nx::LoopbackTransport client(hub);
        auto mark = [&](const char* step, auto& t) {
            for (auto& s : pollAll(t)) {
                log.push_back(std::string(step) + " " + s);
            }
        };
        (void)client.connect({"nobody", 0});
        mark("nolistener", client);
        REQUIRE(server.listen({"w", 7777}, 2).has_value());
        const auto c1 = client.connect({"w", 0}).value();
        const auto c2 = client.connect({"w", 0}).value();
        const auto c3 = client.connect({"w", 0}).value();
        (void)c3;
        mark("connect.client", client);
        mark("connect.server", server);
        for (nx::u8 ch = 0; ch < 3; ++ch) {
            REQUIRE(client.send(c1, ch, bytes(static_cast<nx::u8>(10 + ch), ch + 1u)));
        }
        REQUIRE(client.send(c2, nx::legacy::kBulkChannel, bytes(99, 4)));
        mark("send.server", server);
        client.disconnect(c1, nx::DisconnectReason::ClientQuit);
        mark("disc.client", client);
        mark("disc.server", server);
        {
            nx::LoopbackTransport temp(hub);
            REQUIRE(temp.listen({"tmp", 0}, 1).has_value());
            (void)client.connect({"tmp", 0});
            mark("tmp.client", client);
        }
        mark("gone.client", client);
        return log;
    };
    const auto a = runOld();
    const auto b = runNew();
    CHECK(a.size() >= 10);
    CHECK(a == b);
}

TEST_CASE("oracle: simulated link delivers the same packets at the same times") {
    struct Spec {
        old::SimulatedLinkDesc o;
        nx::SimulatedLinkDesc n;
    };
    auto spec = [](double lat, double jit, double loss, double bw, nx::u64 seed) {
        Spec s;
        s.o.latencyMs = lat;
        s.o.jitterMs = jit;
        s.o.lossRate = loss;
        s.o.bandwidthBytesPerSec = bw;
        s.o.seed = seed;
        s.n.latencyMs = lat;
        s.n.jitterMs = jit;
        s.n.lossRate = loss;
        s.n.bandwidthBytesPerSec = bw;
        s.n.seed = seed;
        return s;
    };
    const std::vector<Spec> specs{spec(50, 40, 0.2, 0, 11),   spec(100, 30, 0, 0, 7),  spec(10, 0, 0.3, 0, 99),
                                  spec(250, 50, 0.05, 0, 3),  spec(20, 5, 0.1, 64000, 5), spec(0, 0, 0, 0, 1),
                                  spec(80, 80, 0.5, 8000, 1234)};
    for (const Spec& sp : specs) {
        CAPTURE(sp.o.seed);
        auto runOld = [&] {
            std::vector<std::string> log;
            old::LoopbackNetwork hub;
            old::LoopbackTransport server(hub);
            old::LoopbackTransport inner(hub);
            double now = 0;
            old::SimulatedTransport client(inner, sp.o, [&] { return now; });
            REQUIRE(server.listen({"w", 0}, 4).has_value());
            const auto c = client.connect({"w", 0}).value();
            (void)pollAll(server);
            for (int i = 0; i < 300; ++i) {
                const auto ch = static_cast<nx::ChannelId>(i % 3);
                client.send(c, oldChannel(ch), bytes(static_cast<nx::u8>(i), 1 + static_cast<nx::usize>(i % 7) * 50));
                if (i == 290) {
                    client.disconnect(c, old::DisconnectReason::ClientQuit);
                }
                now += 2.5;
                client.flush();
                for (auto& s : pollAll(server)) {
                    log.push_back(std::to_string(now) + " " + s);
                }
            }
            now += 5000;
            client.flush();
            for (auto& s : pollAll(server)) {
                log.push_back("end " + s);
            }
            const auto& st = client.simulatedStats();
            log.push_back("stats " + std::to_string(st.dropped) + " " + std::to_string(st.droppedStale) + " " +
                          std::to_string(st.retransmitted) + " " + std::to_string(st.delayed));
            return log;
        };
        auto runNew = [&] {
            std::vector<std::string> log;
            nx::LoopbackNetwork hub;
            nx::LoopbackTransport server(hub);
            nx::LoopbackTransport inner(hub);
            double now = 0;
            nx::SimulatedTransport client(inner, sp.n, [&] { return now; });
            REQUIRE(server.listen({"w", 0}, 4).has_value());
            const auto c = client.connect({"w", 0}).value();
            (void)pollAll(server);
            for (int i = 0; i < 300; ++i) {
                const auto ch = static_cast<nx::ChannelId>(i % 3);
                const auto st = client.send(c, ch, bytes(static_cast<nx::u8>(i), 1 + static_cast<nx::usize>(i % 7) * 50));
                if (i <= 290) {
                    REQUIRE(st);
                }
                if (i == 290) {
                    client.disconnect(c, nx::DisconnectReason::ClientQuit);
                }
                now += 2.5;
                client.flush();
                for (auto& s : pollAll(server)) {
                    log.push_back(std::to_string(now) + " " + s);
                }
            }
            now += 5000;
            client.flush();
            for (auto& s : pollAll(server)) {
                log.push_back("end " + s);
            }
            const auto& st = client.simulatedStats();
            log.push_back("stats " + std::to_string(st.dropped) + " " + std::to_string(st.droppedStale) + " " +
                          std::to_string(st.retransmitted) + " " + std::to_string(st.delayed));
            return log;
        };
        const auto a = runOld();
        const auto b = runNew();
        CHECK(a.size() > 1);
        CHECK(a == b);
    }
}

TEST_CASE("oracle: link spec and endpoint parsing accept and reject the same text") {
    const std::vector<std::string> specs{
        "latency=80,jitter=10,loss=0.05,kbps=512", "loss=0.1", "latency=0", "latency=2000", "latency=2001", "jitter=500",
        "jitter=501", "loss=0.5", "loss=0.6", "kbps=1", "kbps=0", "", "latency", "latency=", "latency=x", "latency=-1",
        "speed=3", "latency=80,", "latency=80;loss=0.1", "latency=1e2", "latency= 5", "loss=.5", "LATENCY=5",
        "latency=5,latency=6"};
    for (const auto& text : specs) {
        CAPTURE(text);
        const auto a = old::parseSimulatedLink(text);
        const auto b = nx::parseSimulatedLink(text);
        REQUIRE(a.has_value() == b.has_value());
        if (a) {
            CHECK(a->latencyMs == b->latencyMs);
            CHECK(a->jitterMs == b->jitterMs);
            CHECK(a->lossRate == b->lossRate);
            CHECK(a->bandwidthBytesPerSec == b->bandwidthBytesPerSec);
            CHECK(a->seed == b->seed);
        }
    }
    // 대괄호 없는 글은 수락 · 거절과 값이 모두 같다 (Nexoryta 만의 확장은 '[' 로 시작하는 IPv6 형식뿐)
    const std::vector<std::string> endpoints{"127.0.0.1:7777", "localhost", "localhost:1", "host:65535", "host:65536",
                                             ":80", "host:", "a:b", "10.0.0.1:0", "x:80:90", "", " :1", "host:+1", "::1", "fe80::1:7", "a::"};
    for (const auto& text : endpoints) {
        CAPTURE(text);
        const auto a = old::parseEndpoint(text, 4242);
        const auto b = nx::TransportEndpoint::parse(text, 4242);
        REQUIRE(a.has_value() == b.has_value());
        if (a) {
            CHECK(a->host == b->host);
            CHECK(a->port == b->port);
            if (a->host.find(':') == std::string::npos) {
                // ':' 가 든 host 는 Nexoryta 가 describe 에서 대괄호로 감싼다 (다시 읽을 수 있게 — 표시만 다르다)
                CHECK(a->describe() == b->describe());
            }
        }
    }
}

namespace {

bool hasPrefix(const std::vector<std::string>& log, const std::string& prefix) {
    for (const auto& s : log) {
        if (s.rfind(prefix, 0) == 0) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("oracle: ENet interop old server <-> new client") {
    auto server = old::EnetTransport::create();
    REQUIRE(server.has_value());
    REQUIRE((*server)->listen({"127.0.0.1", 0}, 4).has_value());
    const nx::u16 port = (*server)->boundPort();
    auto client = nx::EnetTransport::create();
    REQUIRE(client);
    const auto c = (*client)->connect({"127.0.0.1", port});
    REQUIRE(c);

    std::vector<std::string> slog;
    std::vector<std::string> clog;
    std::vector<old::TransportEvent> sev;
    auto pump = [&] {
        sev.clear();
        (*server)->poll(sev);
        for (auto& e : sev) {
            slog.push_back(describe(e));
        }
        for (auto& s : pollAll(**client)) {
            clog.push_back(s);
        }
        (*client)->wait(1);
        (*server)->wait(1);
    };
    // Connected 는 type 0
    REQUIRE(nx::test::spinUntil([&] { return hasPrefix(slog, "0:") && hasPrefix(clog, "0:"); }, pump));
    const old::ConnectionId sc = static_cast<old::ConnectionId>(std::stoul(slog.front().substr(2)));

    REQUIRE((*client)->send(*c, nx::legacy::kControlChannel, bytes(1, 10)));
    REQUIRE((*client)->send(*c, nx::legacy::kSnapshotChannel, bytes(2, 20)));
    REQUIRE((*client)->send(*c, nx::legacy::kBulkChannel, bytes(3, 100000)));
    (*client)->flush();
    REQUIRE(nx::test::spinUntil([&] { return slog.size() >= 4; }, pump));
    // 받은 것 (type 2) — 채널 0 · 1 · 2 가 모두 있다
    CHECK(hasPrefix(slog, "2:" + std::to_string(sc) + ":0:0:10"));
    CHECK(hasPrefix(slog, "2:" + std::to_string(sc) + ":1:0:20"));
    CHECK(hasPrefix(slog, "2:" + std::to_string(sc) + ":2:0:100000"));

    (*server)->send(sc, old::Channel::Control, bytes(7, 5));
    (*server)->disconnect(sc, old::DisconnectReason::Kicked);
    REQUIRE(nx::test::spinUntil([&] { return hasPrefix(clog, "1:"); }, pump));
    CHECK(hasPrefix(clog, "2:" + std::to_string(c->value) + ":0:0:5")); // 끊기 전에 보낸 것이 먼저 닿는다
    CHECK(hasPrefix(clog, "1:" + std::to_string(c->value) + ":0:7:0")); // Kicked = 7
}

TEST_CASE("oracle: ENet interop new server <-> old client") {
    auto server = nx::EnetTransport::create();
    REQUIRE(server);
    REQUIRE((*server)->listen({"127.0.0.1", 0}, 4));
    auto client = old::EnetTransport::create();
    REQUIRE(client.has_value());
    const auto c = (*client)->connect({"127.0.0.1", (*server)->boundPort()});
    REQUIRE(c.has_value());

    std::vector<std::string> slog;
    std::vector<std::string> clog;
    std::vector<old::TransportEvent> cev;
    auto pump = [&] {
        for (auto& s : pollAll(**server)) {
            slog.push_back(s);
        }
        cev.clear();
        (*client)->poll(cev);
        for (auto& e : cev) {
            clog.push_back(describe(e));
        }
        (*client)->wait(1);
        (*server)->wait(1);
    };
    REQUIRE(nx::test::spinUntil([&] { return hasPrefix(slog, "0:") && hasPrefix(clog, "0:"); }, pump));
    const nx::ConnectionId sc{static_cast<nx::u32>(std::stoul(slog.front().substr(2)))};

    (*client)->send(*c, old::Channel::Control, bytes(4, 3));
    (*client)->send(*c, old::Channel::Bulk, bytes(5, 70000));
    (*client)->flush();
    REQUIRE(nx::test::spinUntil([&] { return slog.size() >= 3; }, pump));
    CHECK(hasPrefix(slog, "2:" + std::to_string(sc.value) + ":0:0:3"));
    CHECK(hasPrefix(slog, "2:" + std::to_string(sc.value) + ":2:0:70000"));

    REQUIRE((*server)->send(sc, nx::legacy::kSnapshotChannel, bytes(6, 2)));
    (*server)->disconnect(sc, nx::DisconnectReason::ServerShutdown);
    REQUIRE(nx::test::spinUntil([&] { return hasPrefix(clog, "1:"); }, pump));
    CHECK(hasPrefix(clog, "1:" + std::to_string(*c) + ":0:2:0")); // ServerShutdown = 2
}
