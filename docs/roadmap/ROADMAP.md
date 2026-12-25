# 로드맵

상태: ✅ 완료 · 🔶 일부 · ⬜ 계획. 각 버전의 실제 범위는 그 버전 착수 때 표준 · 외부 구현 의존성을 검토해 확정한다.

## v0.1.0 — 기존 네트워크 코드 분리 (현재)

| 항목 | 상태 | 비고 |
|---|---|---|
| 기존 Genesyra Network 분석 | ✅ | `analysis/GENESYRA_NETWORK_ANALYSIS.md` |
| Axiontela 연동 | ✅ | PACKAGE · SYSTEM · SOURCE, 잠금 파일 |
| Serivexa 선택적 연동 기반 | ✅ | 잠금 파일 고정 + 연결 확인 옵션, 설계 문서 |
| Base · Address · Socket · Buffer · UDP · Transport · Packet | ✅ | |
| 기존 Reliability · Channel · Fragmentation | ✅ | ENet 1.3.18 그대로 (Enet 모듈) |
| 기존 Session 중 범용 부분 | ✅ | SessionManager |
| Simulation | ✅ | + 중복 · 순서 바꿈 · 몰린 손실 · 끊김 |
| 기본 Diagnostics | ✅ | |
| 기존 프로토콜 호환성 검증 | 🔶 | 전송 계층 오라클 ✅ (Windows). 앱 수준은 이관 7 단계 |
| Windows 바이너리 패키징 | ✅ | 로컬 생성 · 소비자 검증. GitHub Release 는 저장소 공개 뒤 |
| Linux · macOS | 🔶 | 코드 · CI 정의만. 실행 확인은 v0.8 목표 (CI 가 먼저 돌면 그때 갱신) |

## v0.2.0 — 범용 Socket 통신 (완료)

✅ Axiontela 0.3.0 연동 · Serivexa 0.2.0 선택적 의존 검증 · TCP 전송 (`Nexoryta::Tcp`) · Framing (`Nexoryta::Framing`:
길이 접두 · 고정 크기 · 구분자 · 헤더 기반) · DNS (`Nexoryta::Dns`: 동기/비동기 해석, 시간 제한, 취소) · IPv6 듀얼 스택
강화 · 기본 EventLoop (`Nexoryta::EventLoop`, Poll 백엔드) · 비동기 I/O (`Nexoryta::Async`) · 작업 취소 토큰
(`CancellationSource`/`Token`/`Deadline`) · 연결 관리 개선 (`ReconnectPolicy` · `HeartbeatTracker` · `ConnectionRegistry`).

## v0.3.0 — 고성능 실시간 통신 (현재)

✅ Windows IOCP 백엔드 (로컬 검증) · 🔶 Linux epoll · macOS kqueue 백엔드 (구현 완료, 해당 OS 실행 미검증) ·
✅ 멀티코어 `EventLoopGroup` + Axiontela `JobSystem` 오프로딩 · ✅ `SharedBuffer`/`BufferChain`/`TieredBufferPool` ·
✅ `BackpressureController`/`BoundedMessageQueue` · ✅ `TokenBucketPacer` · `CongestionEstimator` ·
✅ Slicing-by-8 CRC-32 가속 (3.34x) · ✅ `SimulatedTransport` 최소 힙 최적화 (8.58x) · ✅ `NetworkRuntimeMetrics` + Profiling.

## v0.4.0 — 보안 통신 (완료 — 2026-12-25)

✅ `Nexoryta::Tls` 모듈 (`TlsConfig`, `TlsStream`, `TlsSessionInfo`, `generateSelfSignedCert`) ·
✅ Windows 네이티브 SChannel (`secur32` + `crypt32`) 백엔드 — TLS 1.2/1.3, 64 KiB+ 멀티-레코드 암호화 스트림, `close_notify` 우아한 종료 ·
✅ 엄격 인증서 검증 (`CertificateVerifyMode::Strict`), 호스트명 불일치(`CertificateHostnameMismatch`), 미신뢰 인증서(`CertificateVerificationFailed`), Mutual TLS (`requireClientCert`) 지원 ·
🔶 Linux(OpenSSL) / macOS(SecureTransport) 백엔드는 스텁(`isTlsSupported() == false`, `Unsupported` 반환) — 추후 플랫폼별 백엔드 추가. 자체 암호 알고리즘은 구현하지 않는다.

## v0.5.0 — 웹 통신 (완료 — 2026-12-25)

✅ `Nexoryta::Http` 모듈 — HTTP/1.1 및 HTTPS(`TlsStream`) 요청/응답 직렬화·파싱, `Content-Length` 및 `Transfer-Encoding: chunked` 디코딩, `HttpLimits` 보안 상한, `httpExchange`/`httpServeOne` ·
✅ `Nexoryta::WebSocket` 모듈 — RFC 6455 핸드셰이크(`Sec-WebSocket-Accept` SHA-1+Base64), 7/16/64비트 길이·마스킹 프레임 인코딩/디코딩, `ws://`(TCP) 및 `wss://`(TLS) 왕복 통신.

## v0.6.0 — 메시지 및 RPC (현재 — 2026-12-25)

✅ `Nexoryta::Rpc` 모듈 — 포맷 독립 4바이트 Big-Endian 길이 접두 바이너리 RPC 프레이밍(`RpcMessage`, `RpcLimits`), `RpcRouter` 메서드 디스패치, TCP 및 TLS(`TlsStream`) 위에서의 `rpcCall`/`rpcServeOne` 왕복 통신.

## v0.7.0 — 차세대 전송 프로토콜

⬜ HTTP/2 · QUIC · HTTP/3 · 고급 Flow Control · Multiplexed Stream (외부 구현 검토 후 범위 확정).

## v0.8.0 — 플랫폼 및 SDK 통합 강화

⬜ Linux · macOS 실행 검증 · ARM64 · 동적 바이너리 배포 · Genesyra 통합 완료 (`MIGRATION.md` 16–17 단계, 승인 후) ·
다른 자체 SDK 연동.

## v0.9.0 — 안정화

⬜ API · ABI 안정화 · 장시간 스트레스 · 대규모 연결 · 보안 검사 (libFuzzer · 정적 분석) · 성능 회귀 자동화 · 프로토콜 명세
완성 · 문서 완성.

## v1.0.0 — 정식 출시

⬜ 안정 공개 API · 공식 프로토콜 호환성 정책 · 크로스 플랫폼 검증 · 바이너리 패키지 정식 배포 · 장기 유지보수 체계.

## 범위 밖 (Nexoryta 에 넣지 않음)

ECS · 물리 · 게임 엔진 · GUI · 데이터베이스 · 자체 암호 · 영상/음성 코덱 · 머신러닝 · 웹 렌더링 · MVC 프레임워크 · 매치메이킹 ·
사용자 인증/권한 정책 · Modbus · 시리얼 등 장비 전용 프로토콜. 필요하면 별도 SDK 가 Nexoryta 를 쓴다.
