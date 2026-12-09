# Genesyra 네트워크 코드 분석

- 대상: `https://github.com/blackvrice/Sandbox` 커밋 `24e755ffd4238c2471e02081e3869d9fdce574ec` (`nexoryta.lock.json` 에 고정)
- 범위: `network/` (약 7,900 줄), `external/enet` (ENet 1.3.18), `foundation/types` · `foundation/assert`, `bench/NetBench.cpp`,
  `tools/net_probe`, `tests/net`, 설계 문서 `docs/08-NETWORK.md`

## 1. 코드 지도

| 경로 | 줄 | 역할 |
|---|---|---|
| `network/transport/Transport.{hpp,cpp}` | 168 | `INetworkTransport`, `Endpoint` (+ parse), `Channel {Control, Snapshot, Bulk}`, `DisconnectReason` (0–8), `TransportStats` |
| `network/transport/LoopbackTransport.*` | 251 | 같은 프로세스 전송 + `LoopbackNetwork` 허브 (`severAll` 시험용) |
| `network/transport/SimulatedTransport.*` | 363 | 지연 · 지터 · 손실 · 대역폭 흉내 (SplitMix64 seed) |
| `network/transport/EnetTransport.*` | 382 | ENet 래퍼 (3 채널, 32/5000/15000 시간 초과, `disconnect_later` + 이유) |
| `network/protocol/BitStream.*` | 278 | 비트 단위 직렬화 (LSB 먼저, LEB128 varint, zigzag, 상한 있는 문자열) |
| `network/protocol/Messages.*` | 1,615 | 메시지 카탈로그 (`kProtocolVersion = 22`): Hello · Challenge · Auth · Welcome · Reject · Command · Snapshot … |
| `network/protocol/CommandCodec.*` | 358 | 게임 명령 페이로드 |
| `network/replication/*` | 932 | 스냅숏 · 델타 · 관심 영역 · 우선순위 (ReplicationWriter), Inspect |
| `network/server/ServerHost.*` | 2,163 | 연결 표, 핸드셰이크, 상한 (`maxClients + 4` 로 listen), 시간 초과, 명령 처리, 복제, 월드 요청 |
| `network/server/CommandValidator.*` | 138 | 명령 검증 · 토큰 버킷 속도 제한 (초당 120) |
| `network/server/LocalServerHost.*` | 146 | 싱글플레이 (ServerHost + Loopback) |
| `network/client/ClientSession.*` | 604 | 클라이언트 핸드셰이크 · 명령 · 복제 적용 · ack |
| `network/client/ClientWorld.*` | 361 | 복제 월드 |
| `network/client/InterpolationClock.*` | 146 | 서버 틱 추정 · 보간 지연 (시간 동기화) |
| `external/enet` | — | ENet 1.3.18 소스 |
| `bench/NetBench.cpp`, `tools/net_probe`, `tests/net/net_smoke.cmake` | — | 벤치마크, 접속 확인 도구, 두 프로세스 스모크 테스트 |

## 2. 기능별 조사

지시서가 정한 기능 목록마다 실제 구현 위치. "ENet" 은 Genesyra 코드가 아니라 ENet 라이브러리 안에 있다는 뜻이다.

| 기능 | 구현 위치 | 의존 · 사용처 | 테스트 |
|---|---|---|---|
| Socket | ENet (`enet_socket_*`, win32.c / unix.c) | EnetTransport 만 | ENet 경유 |
| UDP Transport | `EnetTransport` (ENet 위) | ServerHost · ClientSession | test_enet, net_smoke |
| TCP Transport | **없음** | — | — |
| 네트워크 주소 | `Endpoint` (host 문자열 + port, 마지막 ':' 로 나눔), ENet `enet_address_set_host` | 앱 인자 `--connect` | test_transport |
| 패킷 송수신 | `INetworkTransport::send/poll` | 전 계층 | test_transport |
| 패킷 헤더 | ENet 프로토콜 헤더 (ENet). 응용 쪽은 메시지 id varint (Messages) | — | test_messages |
| 패킷 인코딩 · 디코딩 | `BitStream` + `Messages` (`encodeMessage/decodeMessage`) | ServerHost · ClientSession | test_bitstream · test_messages |
| 연결 상태 관리 | `ServerHost::Client::State` · `ClientSession` 상태 | 게임 서버 · 클라이언트 | test_server_host |
| Session | ServerHost 의 연결 표 (상한 · 이름 · 역할 · 다시 접속 토큰) | 게임 서버 | test_server_host · test_network_session |
| Handshake | Hello → Challenge → Auth → Welcome / Reject (Messages, ServerHost, ClientSession), `handshakeTimeoutSeconds = 10` | 게임 서버 · 클라이언트 | test_server_host |
| Sequence Number | ENet (신뢰 · 순서 번호). 응용: Snapshot 의 serverTick · ack | — | ENet 경유, test_replication |
| Acknowledgement | ENet (신뢰 패킷 ack). 응용: `SnapshotAck` (델타 기준) | 복제 | test_replication |
| Reliable Channel | ENet `RELIABLE` 플래그 — Control · Bulk 채널 | 전 메시지 | test_enet |
| Unreliable Channel | ENet 플래그 0 (sequenced) — Snapshot 채널 | 복제 | test_enet |
| 패킷 재전송 | ENet (RTT 기반 재전송, `enet_peer_timeout`) · SimulatedTransport 는 `2 × latency` 지연으로 흉내 | — | test_transport (흉내) |
| 패킷 순서 관리 | ENet (채널별) · SimulatedTransport 의 채널별 `lastOrderedAt` | — | test_transport |
| 중복 패킷 제거 | ENet | — | ENet 경유 |
| 패킷 분할 · 재조립 | ENet (fragment) | 큰 TerrainChunk · Snapshot | test_enet (큰 메시지) |
| RTT 측정 | ENet `peer->roundTripTime` → `TransportStats::rttMs` | ServerStats · UI | test_enet |
| 지터 측정 | ENet `roundTripTimeVariance` (rttVarianceMs) 만 | UI | — |
| 패킷 손실 측정 | ENet `packetLoss` → `TransportStats::packetLoss` | UI | — |
| 대역폭 제어 | ENet 호스트 대역폭 (기본 0 = 무제한) · 응용 `snapshotBytesPerSecond` (복제 예산) | 복제 | test_interest |
| 네트워크 시뮬레이션 | `SimulatedTransport` (+ 앱 인자 `--netsim`) | 시험 · 수동 확인 | test_transport, 수렴 시험 |
| 서버 · 클라이언트 통신 | ServerHost · ClientSession · LocalServerHost | 앱 | test_network_session · test_multi_client · net_smoke |
| 메시지 처리 | Messages · CommandCodec · CommandValidator | 게임 | test_messages · test_command |
| Snapshot 전송 | ReplicationWriter · ClientWorld | 게임 | test_replication |
| Delta 전송 | ReplicationWriter (ack 기준 델타) | 게임 | test_replication |
| 기존 테스트 도구 | `tools/net_probe`, `tests/net/net_smoke.cmake`, `bench/NetBench.cpp` | 개발 | — |

## 3. 분류 (지시서 5 장의 7 범주)

### 3.1 Nexoryta 로 그대로 이전 가능한 기능

| 기능 | Nexoryta | 확인 |
|---|---|---|
| ENet 1.3.18 소스 | `third_party/enet` (바이트 동일, 심볼 접두사만) | `check_enet_identity` |
| `DisconnectReason` 값 0–8 · 이름 | `Transport.hpp` | 고정 바이트 테스트 |
| `Endpoint::parse` 규칙 | `TransportEndpoint::parse` (대괄호 IPv6 만 추가) | 오라클 (같은 입력 → 같은 결과) |
| LoopbackTransport 동작 | `LoopbackTransport` | 오라클 (같은 이벤트 열) |
| SimulatedTransport 난수 흐름 · 지연 계산 | `SimulatedTransport` (확장 0 일 때) | 오라클 (7 설정의 도착 시각) |
| EnetTransport 기본 옵션 · 채널 플래그 · 끊기 이유 | `EnetTransport` | 오라클 (옛 ↔ 새 양방향 상호운용) |

### 3.2 범용화 후 이전 가능한 기능

| Genesyra | 범용화 | Nexoryta |
|---|---|---|
| `enum Channel` 3 개 고정 | 채널 수 · 모드를 정하는 `ChannelLayout` (기본 = 레거시 3 채널) | Transport |
| `send` 가 결과 없음 | `NetworkStatus` 반환 (와이어는 같음) | Transport |
| ServerHost 의 연결 표 · 상한 · `+4` listen · 핸드셰이크 시간 초과 | 게임과 무관한 `SessionManager` (상한 · 주소별 · 대기 핸드셰이크 · 유휴 · 크기 · 속도) | Session |
| CommandValidator 의 속도 제한 | 세션 단위 `maxPacketsPerSecond` (게임 명령 규칙은 남김) | Session |
| SimulatedTransport | 중복 · 순서 바꿈 · 몰린 손실 · 끊김 추가, 통계 | Simulation |
| TransportStats | `NetworkStatistics` + `Diagnostics` (지터 RFC 3550 · 손실 창 · 처리량 · 히스토그램) | Base · Diagnostics |
| ENet 옵션 상수 | `EnetTransportOptions` (+ `connectTimeoutMs`) | Enet |

### 3.3 Axiontela 에서 재사용할 기능

| 필요 | Axiontela |
|---|---|
| 결과 · 오류 | `axiontela::Result` · `Error` (`toAxiontelaResult` 로 변환) |
| 결정적 난수 | `axiontela::random::CounterRng` (SplitMix64 — Genesyra 의 것과 같은 수열) |
| 바이트 직렬화 (LE · LEB128) | `axiontela::ByteWriter/ByteReader` (PacketReader · Writer 의 le* · varint) |
| 고정 블록 메모리 풀 | `axiontela` Memory `Pool` (BufferPool) |
| 기본 타입 · 단언 | Axiontela Base (Genesyra `foundation/types` · `assert` 대신) |

### 3.4 Serivexa 에서 재사용할 기능

| Genesyra | Serivexa | 시기 |
|---|---|---|
| `BitStream` + 손으로 쓴 메시지 encode/decode | Serivexa Binary 스키마 · 코덱 | v0.6 (`Nexoryta::Codec`) — 이관 시 바이트가 같아야 하므로 레거시 코덱은 Genesyra 에 남긴다 |
| 콘텐츠 JSON (ChangeRule 등) | Serivexa Json | Genesyra 쪽 결정 |
| 서버 설정 (maxClients 등) | Serivexa 설정 로더 → `NetworkLimits` | v0.6 (`Nexoryta::Config`) |

v0.1.0 은 어떤 모듈도 Serivexa 를 쓰지 않는다 (`DEPENDENCIES.md` 3 장).

### 3.5 Genesyra 전용으로 유지할 기능

지시서 목록 그대로: 게임 규칙 · ECS · World/Component 모델 · 게임 세션 정책 · 권위 판단 · 입력 처리 · 게임 Snapshot 생성
· Prediction/Reconciliation · 콘텐츠 · 계정 정책. 코드로는:

- `network/protocol/Messages` · `CommandCodec` (게임 메시지 카탈로그 — `kProtocolVersion` 은 Genesyra 의 것)
- `network/replication/*` (Snapshot · Delta · 관심 영역 — ECS 에 묶임)
- `network/server/ServerHost` 의 게임 부분 (역할 · 명령 · 월드 요청 · 리플레이) · `CommandValidator` 의 게임 규칙 · `LocalServerHost`
- `network/client/*` (ClientSession 의 게임 부분, ClientWorld, InterpolationClock — 틱 30 Hz 가정)

### 3.6 신규 개발이 필요한 기능 (v0.1.0 에서 만든 것)

- Address (IPv4/IPv6 파싱 · RFC 5952 · Subnet · 호스트 이름 검사) — Genesyra 는 문자열만 넘겼다
- Socket (RAII, 옵션, poll) · Udp (크기 검사, 듀얼 스택, 멀티캐스트) — Genesyra 는 ENet 안의 소켓만 썼다
- Buffer (상한 있는 버퍼 · 풀 · 메시지 큐 = 역압)
- Packet (Nexoryta Packet v1, RFC 1982 순번, CRC-32, 상한 있는 읽기)
- Diagnostics (지터 · 손실 · 처리량 · 히스토그램)
- 패키징 · 잠금 파일 · 소비자 테스트 · CI

v0.2 이후 (TCP · Framing · DNS · EventLoop · TLS …) 는 `roadmap/ROADMAP.md`.

### 3.7 제거 가능한 중복 구현 (이관 뒤 — `MIGRATION.md` 15 단계)

| 중복 | 제거 방법 |
|---|---|
| Genesyra `network/transport/*` 와 Nexoryta Transport · Simulation · Enet | Adapter 로 바꾼 뒤 Genesyra 쪽 삭제 |
| Genesyra `external/enet` 와 Nexoryta `third_party/enet` | Nexoryta 패키지만 링크 |
| ServerHost 의 연결 상한 · 시간 초과 코드와 SessionManager | ServerHost 가 SessionManager 를 쓰게 |
| Genesyra 자체 SplitMix64 와 Axiontela CounterRng | Axiontela 로 |
| BitStream 의 LEB128 varint 와 Axiontela ByteStream varint | 비트 정렬이 달라 바로 합칠 수 없음 — Serivexa 코덱 이관 때 검토 |

## 4. 기준선 (이관 전 고정한 것)

| 기준 | 고정 방법 |
|---|---|
| 바이트 형식 | ENet 소스 동일성 (SHA-256 · 바이트 비교), 끊기 이유 · 채널 플래그 고정 테스트 |
| 순번 비교 규칙 | ENet 내부 (변경 없음). Packet v1 은 RFC 1982 (`test_packet`) |
| 재전송 정책 | ENet 내부 (변경 없음). 흉내 쪽은 오라클이 도착 시각을 비교 |
| 메시지 전달 순서 | 오라클: Loopback 이벤트 열 · Simulated 채널별 순서 (head-of-line 포함) · ENet 상호운용 |

## 5. 분석 중 발견

- `Endpoint::parse("x:80:90")` 같은 입력: Genesyra 는 마지막 ':' 로 나눠 host `x:80`, port 90. Nexoryta 초안은 IPv6 로
  보고 거절했다 — 오라클이 잡았고 Genesyra 규칙으로 되돌렸다 (`DEVELOPMENT_LOG.md`).
- 신뢰 순서 채널의 흉내는 앞 패킷이 "재전송" 으로 늦으면 뒤 패킷도 늦춘다 (head-of-line blocking). 손실 1 %, 지연 250 ms 에서
  Control p50 이 678 ms 가 되는 원인. 실제 ENet 과 같은 성질이므로 유지했다.
- ENet 접속 실패는 기본 설정에서 시간 초과까지 오래 걸린다 (약 15 초 이상). 시험 · 도구를 위해 `connectTimeoutMs` 를 더했다 (기본 0 = 동작 그대로).
