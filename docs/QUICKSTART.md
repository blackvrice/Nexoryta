# 빠른 시작

## 1. 빌드 (Windows x64, MSVC 2022 · CMake 3.28+ · Ninja)

```powershell
git clone https://github.com/blackvrice/Nexoryta
cd Nexoryta
.\build.cmd --preset windows-msvc                 # Axiontela 0.1.0 패키지를 잠금 파일대로 받는다 (SHA-256 확인)
.\build.cmd --build --preset windows-msvc-debug
.\build.cmd ctest --preset windows-msvc-debug
```

`build.cmd` 는 `vcvars64.bat` 를 불러 MSVC 환경에서 인자를 그대로 `cmake` (또는 첫 인자가 `ctest` 면 `ctest`) 에 넘긴다.
개발자 명령 프롬프트에서는 `cmake --preset windows-msvc` 를 바로 써도 된다.

Linux · macOS 는 `linux-gcc` · `linux-clang` · `macos-appleclang` 프리셋 (CI 정의, 로컬 미확인 — `COMPATIBILITY.md`).

주요 옵션: `NEXORYTA_BUILD_TESTS` · `NEXORYTA_BUILD_EXAMPLES` · `NEXORYTA_BUILD_BENCHMARKS` (최상위 빌드면 ON),
`BUILD_SHARED_LIBS`, `NEXORYTA_AXIONTELA_MODE` (`DEPENDENCIES.md`), `NEXORYTA_GENESYRA_DIR` (오라클 테스트).

## 2. 소비자 프로젝트

설치된 패키지 (zip 을 풀거나 `cmake --install`):

```cmake
cmake_minimum_required(VERSION 3.28)
project(app CXX)
set(CMAKE_CXX_STANDARD 23)
find_package(Nexoryta 0.1 CONFIG REQUIRED COMPONENTS Enet Session)
add_executable(app main.cpp)
target_link_libraries(app PRIVATE Nexoryta::Enet Nexoryta::Session)
```

`CMAKE_PREFIX_PATH` 에 Nexoryta 와 Axiontela 패키지 폴더를 둘 다 준다. 또는 잠금 파일로 받기 — `DEPENDENCIES.md` 4 장.

## 3. ENet 서버 + 세션

```cpp
#include <nexoryta/enet/EnetTransport.hpp>
#include <nexoryta/session/SessionManager.hpp>

using namespace nexoryta;

int main() {
    auto transport = EnetTransport::create();                 // Genesyra 와 같은 기본 옵션
    if (!transport) { /* transport.error().describe() */ return 1; }

    SessionManagerOptions opts;
    opts.limits.maxConnections = 64;
    auto sessions = SessionManager::create(**transport, opts);
    if (!sessions || !sessions->listen({"", 7777})) { return 1; }

    std::vector<SessionEvent> events;
    for (;;) {
        (*transport)->wait(10);                               // 최대 10 ms 대기
        events.clear();
        sessions->update(networkNow(), events);
        for (const auto& e : events) {
            switch (e.type) {
            case SessionEvent::Type::Opened:                  // 새 접속 — Handshaking 상태
                break;
            case SessionEvent::Type::Message:
                if (e.state == SessionState::Handshaking) {
                    (void)sessions->accept(e.session);        // 응용이 첫 메시지 (예: Hello) 를 검사한 뒤
                } else {
                    (void)sessions->send(e.session, legacy::kControlChannel, e.data);   // 에코
                }
                break;
            case SessionEvent::Type::Closed:                  // e.reason
                break;
            }
        }
    }
}
```

## 4. 결정적 망 흉내로 테스트하기

```cpp
LoopbackNetwork net;
LoopbackTransport server(net), client(net);
double nowMs = 0;
SimulatedTransport lossy(client, *parseSimulatedLink("latency=50,jitter=5,loss=0.05,seed=7"),
                         [&] { return nowMs; });     // 시계를 주입하면 결정적이다
// lossy.connect(...), lossy.send(...), nowMs += 1, lossy.poll(events) ...
```

## 5. UDP + Packet v1

```cpp
auto sock = UdpSocket::bind(Endpoint::loopbackIPv4(0)).value();
std::vector<u8> wire;
PacketHeader h; h.protocolId = 0x4E585954; h.sequence = 1;
(void)encodePacket(h, payloadBytes, /*withChecksum=*/true, wire);
(void)sock.sendTo(peer, std::as_bytes(std::span(wire)));
```

전체 예: `examples/` — `udp_echo` (stop-and-wait 재전송), `loopback_chat`, `net_sim` (손실 × 지연 표), `enet_ping`.
