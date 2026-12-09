# Nexoryta

크로스 플랫폼 C++23 네트워크 SDK. 주소 · 소켓 · UDP · 패킷 틀 · 전송 계층 (ENet · 루프백 · 결정적 망 흉내) · 세션
관리를 모듈 단위로 제공한다. Genesyra (Sandbox) 엔진의 네트워크 코드를 일반화해 독립시킨 것으로, **Genesyra 와 와이어
호환**이다 (같은 ENet 1.3.18, 같은 채널 · 시간 초과 · 끊기 이유 값 — 오라클 테스트가 옛 코드와 견준다).

- 버전 0.1.0 · MIT · 네임스페이스 `nexoryta` · CMake 타깃 `Nexoryta::<Module>` · 매크로 `NEXORYTA_*`
- 필수 의존: [Axiontela](https://github.com/blackvrice/Axiontela) 0.1.0 (바이너리 패키지, SHA-256 고정). 선택: Serivexa (v0.1.0 에서는 쓰지 않음)
- 플랫폼: Windows x64 MSVC (빌드 · 테스트 확인), Linux · macOS (설계 · CI 정의 — 로컬에서 확인하지 않음, `docs/COMPATIBILITY.md`)

## 모듈

| 모듈 | 내용 | 의존 |
|---|---|---|
| Base | `NetworkError` · `NetworkResult<T>`, 강한 id, `NetworkLimits`, 통계 · 시각 | Axiontela::Base |
| Address | IPv4 · IPv6 (RFC 5952), `Endpoint`, `Subnet`, 호스트 이름 검사 | Base |
| Socket | RAII 소켓 (Winsock · POSIX), 옵션, `pollSockets` | Base, Address |
| Buffer | `ByteBuffer`, 스레드 안전 `BufferPool`, `MessageQueue` (상한 = 역압) | Base, Axiontela::Memory |
| Udp | `UdpSocket` (크기 검사, 듀얼 스택, 멀티캐스트) | Socket |
| Packet | `PacketWriter`/`Reader`, RFC 1982 순번, CRC-32, Nexoryta Packet v1 | Base, Axiontela::Serialization |
| Diagnostics | 지터 (RFC 3550), 손실, 처리량, 지연 히스토그램 | Base |
| Transport | `ITransport`, 채널 레이아웃, `LoopbackTransport` | Base |
| Simulation | 결정적 지연 · 손실 · 대역폭 · 중복 · 순서 바꿈 · 몰린 손실 · 끊김 | Transport, Axiontela::Random |
| Enet | `EnetTransport` (신뢰 UDP — Genesyra 호환) | Transport, Address |
| Session | `SessionManager` (상한 · 핸드셰이크 · 유휴 시간 초과 · 속도 제한) | Transport |

`Nexoryta::Core` = 모든 모듈. 필요한 모듈만 링크하면 그 의존만 따라온다.

## 빠른 시작

```powershell
.\build.cmd --preset windows-msvc
.\build.cmd --build --preset windows-msvc-debug
.\build.cmd ctest --preset windows-msvc-debug
```

소비자 프로젝트 (`docs/QUICKSTART.md`):

```cmake
find_package(Nexoryta 0.1 CONFIG REQUIRED COMPONENTS Enet Session)
target_link_libraries(app PRIVATE Nexoryta::Enet Nexoryta::Session)
```

```cpp
auto transport = nexoryta::EnetTransport::create().value();
auto sessions = nexoryta::SessionManager::create(*transport).value();
(void)sessions.listen({"", 7777});
std::vector<nexoryta::SessionEvent> events;
sessions.update(nexoryta::networkNow(), events);
```

## 문서

[ARCHITECTURE](docs/ARCHITECTURE.md) · [API](docs/API.md) · [QUICKSTART](docs/QUICKSTART.md) ·
[DEPENDENCIES](docs/DEPENDENCIES.md) · [PROTOCOL_SPECIFICATION](docs/PROTOCOL_SPECIFICATION.md) ·
[COMPATIBILITY](docs/COMPATIBILITY.md) · [MIGRATION](docs/MIGRATION.md) · [SECURITY](docs/SECURITY.md) ·
[PERFORMANCE](docs/PERFORMANCE.md) · [DEVELOPMENT_LOG](docs/DEVELOPMENT_LOG.md) ·
[Genesyra 분석](docs/analysis/GENESYRA_NETWORK_ANALYSIS.md) · [ROADMAP](docs/roadmap/ROADMAP.md) · [CHANGELOG](CHANGELOG.md)

## 하지 않는 것 (v0.1.0)

TLS · 암호화 · 인증, HTTP · WebSocket · QUIC, TCP 전송 계층 · 비동기 이벤트 루프, DNS 비동기 해석. 계획은
`docs/roadmap/ROADMAP.md`. ENet 전송은 **암호화되지 않는다** — 신뢰하는 네트워크에서만 (`docs/SECURITY.md`).
