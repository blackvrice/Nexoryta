# Nexoryta 아키텍처 (v0.1.0)

## 1. 목표와 범위

Nexoryta 는 게임 · 실시간 응용이 쓰는 네트워크 기반을 엔진과 분리한 SDK 다. v0.1.0 은 Genesyra 의 전송 계층을
그대로 옮겨 일반화하고 (와이어 호환), 그 아래의 주소 · 소켓 · UDP · 패킷 틀 · 진단과 그 위의 세션 관리를 더했다.
TLS · TCP 전송 · 비동기 이벤트 루프 · HTTP 계열은 후속 버전이다 (`roadmap/ROADMAP.md`).

## 2. 모듈 그래프

```
                 Axiontela (Base · Diagnostics · Memory · Serialization · Random)
                                         │
                                       Base
            ┌──────────┬──────────┬──────┼──────────┬───────────┐
         Address     Buffer     Packet  Diagnostics Transport
            │                                         │
          Socket                          ┌──────────┼──────────┐
            │                         Simulation   Enet       Session
           Udp                                    (+Address)
```

정본은 `cmake/NexorytaModuleGraph.cmake`. 규칙 (`tools/check_module_deps.cmake` 가 CI 에서 검사):

- include 는 그래프의 의존 방향으로만. 순환 없음.
- 공개 헤더 (`include/nexoryta/**`) 는 OS 헤더 (windows.h · winsock2 · sys/socket · netinet · unistd …) 와 서드파티
  헤더 (enet · openssl …) 를 include 하지 않는다. 플랫폼 코드는 `src/<module>/{windows,posix}/`.
- 전송 계층 모듈 (Base ~ Enet) 은 Serivexa 를 쓰지 않는다. Serivexa 는 상위 모듈 (v0.6 의 메시지 · 설정) 전용.
- 각 모듈은 독립 정적 (기본) · 동적 라이브러리이고, 그 모듈만 링크한 단위 테스트 실행 파일이 있다.

## 3. 오류 · 자원 · 스레드

- 오류: `NetworkResult<T> = std::expected<T, NetworkError>`, `NetworkStatus = NetworkResult<void>`. `NetworkError` 는
  코드 (`NetworkErrorCode`, 35 개) · 메시지 · 맥락 · 운영체제 코드. `toAxiontelaResult` 로 Axiontela 결과로 바꾼다.
  예외를 던지지 않는다. 외부 입력의 오류에 단언을 쓰지 않는다.
- RAII: `Socket` · `UdpSocket` · `PooledBuffer` · `EnetTransport` 는 이동 전용이고 소멸자가 자원을 돌려준다.
  `EnetTransport` 는 ENet 초기화를 참조 계수로 관리한다.
- 스레드 안전 계약 (헤더마다 명시):
  - `BufferPool` · `LoopbackNetwork` 의 연결 · 송신은 스레드 안전.
  - `Socket` 한 개를 여러 스레드가 동시에 쓰지 않는다 (서로 다른 소켓은 독립).
  - `ITransport` 구현 · `SessionManager` 는 한 스레드 (보통 I/O 스레드) 가 모든 메서드를 부른다. `LoopbackTransport::send`
    만 다른 스레드에서 불러도 된다 (Genesyra 와 같다).
- 시간 · 취소 · 역압:
  - 시간 초과는 모든 대기에 있다 (`waitReadable(timeout)`, `setReceiveTimeout`, 세션의 핸드셰이크 · 유휴 시간 초과,
    ENet 의 peer 시간 초과).
  - 취소는 v0.1 에서 "끊기" (`disconnect` · `close`) 와 시간 초과로 한다 (비동기 작업 취소 토큰은 v0.2 EventLoop 와 함께).
  - 역압은 상한이다: `ByteBuffer(maxSize)`, `MessageQueue(maxMessages, maxBytes)`, `BufferPool(maxBlocks)`, ENet 의
    `maxWaitingData`, 세션의 `maxPacketsPerSecond`. 넘치면 `ResourceLimitExceeded` / `MessageTooLarge` 이고, 호출자가
    늦추거나 버린다.

## 4. 할당 · 복사

- 패킷 디코드는 복사하지 않는다 (`DecodedPacket::payload` 는 입력을 가리킨다).
- `BufferPool` 은 Axiontela `Pool` 의 고정 크기 블록 (뮤텍스로 감쌈) — 수신 버퍼를 다시 쓴다.
- 전송 이벤트 (`TransportEvent::data`) 는 `std::vector<std::byte>` 다 (Genesyra 인터페이스와 같음). 이벤트당 한 번
  할당 — 풀 버퍼 이벤트는 v0.3 (Buffer Pool 최적화) 의 측정 뒤에 결정한다.

## 5. 전송 계층

`ITransport` 는 Genesyra `INetworkTransport` 와 같은 모양이다 (listen · connect · send · flush · poll · wait ·
disconnect · drain · stats). 달라진 점:

| 항목 | Genesyra | Nexoryta |
|---|---|---|
| 채널 | `enum Channel {Control, Snapshot, Bulk}` 고정 | `ChannelLayout` (채널마다 `DeliveryMode`), 기본 `legacyThreeChannel()` = 같은 세 채널 |
| send 결과 | 없음 (조용히 버림) | `NetworkStatus` |
| 상대 주소 | 없음 | `remoteEndpoint()` |
| 능력 | 없음 | `capabilities()` (신뢰 · 순서 · 조각화 · 암호화 · IPv6 · 최대 크기) |

구현:

- **LoopbackTransport**: 같은 프로세스. `LoopbackNetwork` 가 이름 → 전송을 잇는다. 모든 모드를 즉시 · 순서대로 전한다.
- **SimulatedTransport**: 다른 전송을 감싸 지연 · 지터 · 손실 · 대역폭 (Genesyra 와 같은 SplitMix64 난수 흐름) 과
  확장 (중복 · 순서 바꿈 · Gilbert–Elliott 몰린 손실 · 끊김 구간) 을 흉내 낸다. 시계를 주입하면 결정적이다.
  신뢰 모드의 손실은 버리지 않고 재전송만큼 늦춘다 — ReliableOrdered 는 채널별로 순서를 지켜 앞 패킷이 늦으면 뒤도
  늦는다 (head-of-line blocking — Genesyra 와 같음).
- **EnetTransport**: ENet 1.3.18. 신뢰성 · 재전송 · 순서 · 조각화 · RTT 는 ENet 의 것. `ReliableOrdered` =
  `ENET_PACKET_FLAG_RELIABLE`, `UnreliableSequenced` = 플래그 없음, `Unreliable` = `UNSEQUENCED`. `ReliableUnordered`
  는 ENet 에 없어 `Unsupported`. IPv4 만.

ENet 심볼은 `nexoryta_enet_` 접두사로 바뀐다 (강제 include). Genesyra 의 ENet 과 한 프로세스에 링크해도 충돌하지 않는다 —
오라클 테스트가 바로 그렇게 돈다.

## 6. 세션

`SessionManager` 는 `ITransport` 위의 연결 수명 관리자다: Connecting → Handshaking → Active. 핸드셰이크의 내용은
응용이 정하고 (`accept` · `reject`), 관리자는 상한 (전체 · 대기 핸드셰이크 · 같은 주소) · 시간 초과 (핸드셰이크 · 유휴)
· 크기 · 속도를 지킨다. listen 은 전송 계층에 `maxConnections + extraTransportSlots` 를 줘 넘친 접속에도 `ServerFull`
이유를 알려 준다 (Genesyra ServerHost 의 "+4").

## 7. 결정론

`SimulatedTransport` (시계 주입) · `SessionManager` (`update(now)` 에 시각을 넘김) · `LoopbackTransport` 는 실제 시간에
의존하지 않는다. 같은 입력 · seed 면 같은 이벤트 열이 나온다 — `tests/integration/test_simulation_matrix.cpp` 와 오라클이
확인한다.

## 8. 의존과 배포

`docs/DEPENDENCIES.md`. 요약: Axiontela 는 잠금 파일의 바이너리 패키지 (SHA-256 검증, 캐시), Serivexa 는 잠금 파일에
선택 항목으로만 있다. Nexoryta 자신도 같은 방식의 바이너리 패키지 (`tools/package.cmake`) 로 나가고, 소비자는
`find_package` 또는 `NexorytaDependency.cmake` (잠금 파일) 로 쓴다.
