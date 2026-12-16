# Changelog

형식: [Keep a Changelog](https://keepachangelog.com/) · 버전: [SemVer](https://semver.org/). 0.x 동안 마이너 버전은 ABI 를
바꿀 수 있다 (인라인 네임스페이스 `abi_v0_1`, `abi_v0_2`, `abi_v0_3`).

## [0.2.0] — 2026-12-16

범용 네트워크 SDK 업그레이드 (Axiontela 0.3.0 / 선택적 Serivexa 0.2.0 연동).

### Added
- **신규 모듈 5개**: `Nexoryta::Tcp`, `Nexoryta::Dns`, `Nexoryta::Framing`, `Nexoryta::EventLoop`, `Nexoryta::Async`.
- `Base`: `SocketId`, `RequestId`, `NetworkTimeout`, `ConnectionState`, `NetworkErrorCode::ResourceExhausted`, `CancellationSource`, `CancellationToken`, `CancellationRegistration`, `Deadline`.
- `Address`: `IPAddress` 별칭, `Hostname` 값 타입, `IpAddress::toV6Mapped()`, `equalsNormalized()`, `Endpoint::dualStack()`, `Endpoint::normalized()`.
- `Socket`: `Socket::id()`, Scatter/Gather I/O (`sendBuffers` / `receiveBuffers` — Windows `WSASend`/`WSARecv`, POSIX `sendmsg`/`recvmsg`).
- `Udp`: Connected UDP `receive()`, `sendBatch()` / `receiveBatch()`, `setMulticastTtl()` / `setMulticastLoopback()`.
- `Tcp`: `TcpSocket` (`TcpConnection`), `TcpListener`, `TcpClient`, `TcpServer`, 부분 송수신 · `sendAll`/`receiveExact`, half-close · gracefulClose, IPv4/IPv6/듀얼 스택, connect/read/write 타임아웃 및 취소.
- `Dns`: `DnsResolver` (동기/비동기 `getaddrinfo`/`getnameinfo`, 숫자 IP 빠른 경로, 동시 작업 수 상한, 주소 후보 정렬, 취소 안전성, 실제 TTL 미제공 명시).
- `Framing`: `LengthPrefixedFramer` (U16/U32 BE/LE), `FixedSizeFramer`, `DelimiterFramer`, `HeaderBasedFramer`, `FrameReader`/`FrameWriter`, 분할 헤더/다중 프레임/오버플로/EOF 미완성 프레임 검증.
- `EventLoop`: 이식 가능한 Poll/WSAPoll 백엔드, 소켓 등록/수정/해제, 타이머 스케줄링/취소, Axiontela `MpscQueue` 기반 스레드 안전 `post`/`dispatch`/`wakeUp`, 우아한 종료 (`IEventLoopBackend` 확장 인터페이스).
- `Async`: `asyncConnect`, `asyncAccept`, `asyncSend`, `asyncReceive`, `asyncSendTo`, `asyncReceiveFrom`, `asyncResolve`, `AsyncOperationHandle` (완료 정확히 1회 보장, 취소/타임아웃 경쟁 방어).
- `Session`: `ReconnectPolicy` (지수 백오프 + 지터, 기본 비활성), `HeartbeatTracker`, `ConnectionRegistry`.

### Changed
- 의존성 업그레이드: Axiontela `0.1.0` → `0.3.0`, 선택적 Serivexa `0.1.0` → `0.2.0` (`nexoryta.lock.json`).
- ABI 인라인 네임스페이스 `abi_v0_1` → `abi_v0_2`.

## [0.1.0] — 2026-12-09

첫 릴리스. Genesyra (Sandbox 커밋 `24e755ff`) 의 `network/transport` 를 일반화해 독립 SDK 로 만들었다.

### Added
- 모듈 11 개: Base · Address · Socket · Buffer · Udp · Packet · Diagnostics · Transport · Simulation · Enet · Session.
- Axiontela 0.1.0 바이너리 패키지 의존 (PACKAGE · SYSTEM · SOURCE), 잠금 파일 `nexoryta.lock.json` (SHA-256).
- Nexoryta Packet v1 (12 바이트 헤더 + 선택 CRC-32) — `docs/PROTOCOL_SPECIFICATION.md`.
- `EnetTransportOptions` (채널 레이아웃 · 시간 초과 · 접속 시간 초과 · peer 수 · 대역폭 · 크기 상한 · 체크섬).
- 망 흉내 확장: 중복, 순서 바꿈, Gilbert–Elliott 몰린 손실, 끊김 구간. 0 이면 Genesyra 와 같은 난수 흐름.
- `SessionManager` (ServerHost 의 연결 표를 일반화).
- 테스트: 모듈별 단위, localhost 통합, 손실 × 지연 행렬, 보안 · 퍼즈, 고정 와이어 바이트, Genesyra 오라클 (옛 코드를 빌드해 견줌).
- 예제 4 개, 기본 벤치마크, 바이너리 패키지 · 소비자 테스트, GitHub Actions.

### Changed (Genesyra 대비)
- `send` 가 결과를 돌려준다 (끊긴 연결 = `NotConnected`, 범위 밖 채널 = `InvalidArgument`, 너무 큼 = `MessageTooLarge`).
  상대에게 가는 것은 그대로 (아무것도 가지 않는다).
- `TransportEndpoint::parse` 가 대괄호 IPv6 (`[::1]:7777`) 를 받는다. 대괄호가 없는 글은 Genesyra 와 같게 읽는다.
- `describe()` 는 ':' 가 든 host 를 대괄호로 감싼다 (표시만).
- 이름 · 오류 글이 영어다 (`disconnectReasonName`, `describeSimulatedLink`).
