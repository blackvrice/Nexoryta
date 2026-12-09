# Nexoryta 프로토콜 명세 (v0.1.0)

Nexoryta 의 와이어 형식은 두 가지이고 서로 섞이지 않는다.

| 형식 | 쓰는 곳 | 상태 |
|---|---|---|
| **레거시 (Genesyra 호환)** — ENet 1.3.18 프로토콜 + 응용 메시지 | `Nexoryta::Enet` | 고정. Genesyra 커밋 `24e755ff` 와 바이트 단위로 같다 |
| **Nexoryta Packet v1** — 12 바이트 헤더 + 선택 CRC-32 | `Nexoryta::Packet` (응용이 UDP 위에 직접) | 새 형식, v1 고정 |

값을 바꾸면 `tests/compatibility/test_wire_golden.cpp` 가 실패해야 한다. 바꿔야 하면 새 버전 번호를 쓴다.

## 1. 레거시 형식 (Enet 모듈)

### 1.1 ENet

- ENet 1.3.18 (`enet_linked_version() == 0x00010312`), `third_party/enet` 의 소스는 Genesyra `external/enet` 와 같다
  (`tools/check_enet_identity.cmake` 가 SHA-256 과, Genesyra 체크아웃이 있으면 바이트 비교로 확인). Nexoryta 는 심볼
  이름만 바꾸고 (`nexoryta_enet_*`) 프로토콜 코드는 건드리지 않는다.
- 호스트 옵션 기본값 (Genesyra `EnetTransport` 와 같다):

| 옵션 | 값 |
|---|---|
| 채널 수 | 3 |
| peer 시간 초과 (`enet_peer_timeout`) | limit 32, minimum 5000 ms, maximum 15000 ms |
| 접속 시간 초과 | ENet 기본 (`connectTimeoutMs = 0`) |
| 대역폭 (in / out) | 0 / 0 (무제한) |
| 클라이언트 peer 수 | 8 (서버는 `listen` 의 maxConnections) |
| ENet 체크섬 | 끔 |
| Windows `SIO_UDP_CONNRESET` | 끔 (ICMP 포트 닿지 않음으로 소켓이 끊기지 않게) |

`EnetTransportOptions` 로 바꿀 수 있지만 바꾸면 Genesyra 와의 상호운용은 보장하지 않는다 (체크섬은 양쪽이 같아야 한다).

### 1.2 채널 (`ChannelLayout::legacyThreeChannel()`)

| 번호 | 이름 | 전달 모드 | ENet 패킷 플래그 |
|---|---|---|---|
| 0 | Control | ReliableOrdered | `ENET_PACKET_FLAG_RELIABLE` |
| 1 | Snapshot | UnreliableSequenced | 0 |
| 2 | Bulk | ReliableOrdered | `ENET_PACKET_FLAG_RELIABLE` |

`Unreliable` 모드는 `ENET_PACKET_FLAG_UNSEQUENCED`. `ReliableUnordered` 는 ENet 에 없어 레이아웃 검증에서 `Unsupported`.

### 1.3 끊기 이유

끊는 쪽은 `enet_peer_disconnect_later(peer, reason)` — 이유는 ENet 끊기 명령의 32 비트 data 필드로 간다.

| 값 | 이름 | 뜻 |
|---|---|---|
| 0 | None | (보내지 않는다) |
| 1 | ClientQuit | 상대가 스스로 끊음 |
| 2 | ServerShutdown | 서버 종료 |
| 3 | Timeout | 응답 없음 · 핸드셰이크 시간 초과 |
| 4 | Rejected | 핸드셰이크 거절 |
| 5 | ProtocolError | 해석할 수 없는 메시지 · 상한 초과 |
| 6 | ServerFull | 자리가 없음 |
| 7 | Kicked | 추방 |
| 8 | ConnectFailed | 접속 시도 실패 (상대 없음) |

받는 쪽: data 가 0 이거나 8 보다 크면 `Timeout` (ENet 이 스스로 끊은 경우). 연결이 성립하기 전에 끊기면 data 와
관계없이 `ConnectFailed`.

### 1.4 응용 메시지

ENet 패킷 하나 = 응용 메시지 하나. Nexoryta 는 그 바이트를 해석하지 않는다. Genesyra 의 메시지 (`network/protocol/
Messages` — id varint + BitStream, `kProtocolVersion = 22`) 는 Genesyra 쪽에 남고, 이관 단계 (`MIGRATION.md`) 에서도
그대로 실린다.

## 2. Nexoryta Packet v1

UDP 데이터그램 하나 = 패킷 하나. 정수는 빅 엔디안.

```
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                          protocolId                           |
+---------------+---------------+---------------+---------------+
|  version = 1  |     type      |     flags     |    channel    |
+---------------+---------------+---------------+---------------+
|           sequence            |         payloadLength         |
+-------------------------------+-------------------------------+
|                     payload (payloadLength)                   |
+---------------------------------------------------------------+
|              crc32 (flags bit0 일 때만, 4 바이트)              |
+---------------------------------------------------------------+
```

| 오프셋 | 필드 | 규칙 |
|---|---|---|
| 0 | `protocolId` u32 | 응용이 고른다. 받는 쪽이 기대한 값과 다르면 `ProtocolMismatch` |
| 4 | `version` u8 | 1. 다르면 `ProtocolMismatch` |
| 5 | `type` u8 | 응용 정의 |
| 6 | `flags` u8 | bit0 = CRC-32 꼬리. 나머지 비트가 1 이면 `MalformedPacket` |
| 7 | `channel` u8 | 응용 정의 |
| 8 | `sequence` u16 | 순서 번호. 비교는 RFC 1982 (`sequenceGreaterThan`) |
| 10 | `payloadLength` u16 | 남은 바이트 (꼬리 제외) 와 정확히 같아야 한다. 모자라거나 남으면 `MalformedPacket` |
| 12 | payload | |
| 12 + len | `crc32` u32 | bit0 일 때. 바이트 [0, 12 + len) 의 CRC-32. 틀리면 `MalformedPacket` |

- CRC-32 = IEEE 802.3 (반사 다항식 0xEDB88320, 초기 · 최종 XOR 0xFFFFFFFF — zlib 와 같다). **우발적 손상 검출용이며
  위조를 막지 못한다.** 무결성 · 인증은 TLS/DTLS (로드맵 v0.4).
- 크기 상한: `PacketLimits::maxPacketSize` (기본 1400 = 헤더 + 페이로드 + 꼬리). 넘는 패킷은 쓰지도 읽지도 않는다.
- 디코드는 복사하지 않는다 (페이로드는 입력을 가리킨다).

고정 예 (golden): protocolId `0x4E585954`, type `0x10`, channel 1, sequence `0x0102`, payload `AA BB CC`, 체크섬 켬 →

```
4E 58 59 54 01 10 01 01 01 02 00 03 AA BB CC | D0 9C 87 54
```

### 2.1 재전송 · 순서

Packet v1 은 틀일 뿐 신뢰성을 넣지 않는다. 예제 `examples/udp_echo.cpp` 와 `tests/integration/test_udp_echo.cpp` 는
그 위에 stop-and-wait (시간 초과 재전송, 순서 번호로 중복 버림) 를 응용 쪽에서 구현한다. 신뢰 전송이 필요하면 Enet
모듈을 쓴다.

## 3. 결정적 망 흉내 (와이어가 아니지만 고정)

`SimulatedTransport` 의 난수 흐름은 Genesyra 와 같다: SplitMix64 (`axiontela::random::CounterRng`), 패킷마다
`지터 (jitter > 0 일 때) → 손실 (loss > 0 일 때)` 순으로 `random01 = (next >> 11) × 2⁻⁵³` 을 뽑는다. 신뢰 모드의
손실은 버리지 않고 `max(2 × latency, 1 ms)` 만큼 늦춘다. 확장 (중복 · 순서 바꿈 · 몰린 손실) 이 0 이면
추가 난수를 뽑지 않아 Genesyra 와 같은 결과가 나온다 — 오라클이 7 가지 설정으로 확인한다.
