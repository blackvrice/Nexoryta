# Nexoryta Source Map (v0.3.0)

AI 에이전트 및 개발자가 저장소 전체를 탐색하지 않고 필요한 모듈로 바로 이동할 수 있도록 정리한 맵이다.
모듈 의존 그래프의 단일 진실원은 `cmake/NexorytaModuleGraph.cmake` 이다.

## 모듈 목록 (위상 순서, 총 16개)

| # | 모듈 (`Nexoryta::<Name>`) | 공개 헤더 (`include/nexoryta/<dir>/`) | 구현 (`src/<dir>/`) | 주요 역할 |
|---|---|---|---|---|
| 1 | `Base` | `Types.hpp`, `Error.hpp`, `Ids.hpp`, `Options.hpp`, `Statistics.hpp`, `Cancellation.hpp` | `Base.cpp` | 오류(`NetworkResult`), 식별자, 상한, `CancellationToken`, `Deadline`, ABI 태그(`abi_v0_3`) |
| 2 | `Address` | `IpAddress.hpp`, `Endpoint.hpp` | `Address.cpp` | IPv4/IPv6 파싱·표기(RFC 5952), IPv4-mapped 정규화, `Endpoint`, `Subnet`, `Hostname` |
| 3 | `Socket` | `Socket.hpp` | `Socket.cpp`, `SocketPlatform.hpp`, `windows/SocketWindows.cpp`, `posix/SocketPosix.cpp` | RAII 소켓, 옵션, Scatter/Gather(`sendBuffers`/`receiveBuffers`), `pollSockets` |
| 4 | `Buffer` | `Buffer.hpp`, `BufferPoolOptimized.hpp` | `Buffer.cpp`, `BufferPoolOptimized.cpp` | `ByteBuffer`, `BufferPool`, `SharedBuffer`, `BufferChain`, `TieredBufferPool`, `BackpressureController`, `BoundedMessageQueue` |
| 5 | `Udp` | `UdpSocket.hpp` | `UdpSocket.cpp` | UDP 데이터그램 송수신, Connected UDP, 멀티캐스트, 듀얼 스택, `sendBatch`/`receiveBatch` |
| 6 | `Tcp` | `Tcp.hpp` | `Tcp.cpp` | `TcpSocket`(`TcpConnection`), `TcpListener`, `TcpClient`, `TcpServer`, 부분 송수신/`sendAll`/`receiveExact`, half-close |
| 7 | `Dns` | `DnsResolver.hpp` | `DnsResolver.cpp` | 동기/비동기 `getaddrinfo`/`getnameinfo`, 숫자 IP 빠른 경로, 동시 작업 수 상한, 취소 안전 |
| 8 | `Framing` | `Framing.hpp` | `Framing.cpp` | `LengthPrefixedFramer`, `FixedSizeFramer`, `DelimiterFramer`, `HeaderBasedFramer`, `FrameReader`/`FrameWriter` |
| 9 | `EventLoop` | `EventLoop.hpp`, `EventLoopGroup.hpp` | `EventLoop.cpp`, `EventLoopGroup.cpp`, `common/EventLoopBackend.hpp`, `windows/IocpBackend.cpp`, `linux/EpollBackend.cpp`, `macos/KqueueBackend.cpp`, `portable/PollBackend.cpp` | IOCP/epoll/kqueue/Poll 이벤트 루프, 타이머, MPSC `post`, `EventLoopGroup` 멀티코어 IO + Axiontela `JobSystem` |
| 10 | `Async` | `AsyncIo.hpp` | `AsyncIo.cpp` | `asyncConnect`/`Accept`/`Send`/`Receive`/`SendTo`/`ReceiveFrom`/`Resolve`, 1회 완료 보장, 취소/타임아웃 경쟁 방어 |
| 11 | `Packet` | `Packet.hpp` | `Packet.cpp` | Packet v1 인코드/디코드, `PacketWriter`/`Reader`, RFC 1982 순번, Slicing-by-8 CRC-32 |
| 12 | `Diagnostics` | `Metrics.hpp` | `Metrics.cpp` | 지터·손실·처리량·지연 히스토그램, `LatencySummary`(P50~P99.9), `NetworkRuntimeMetrics` |
| 13 | `Transport` | `Transport.hpp`, `LoopbackTransport.hpp`, `Pacing.hpp` | `Transport.cpp`, `LoopbackTransport.cpp`, `Pacing.cpp` | `ITransport`, `ChannelLayout`, `DisconnectReason`, `LoopbackTransport`, `TokenBucketPacer`, `CongestionEstimator` |
| 14 | `Simulation` | `SimulatedTransport.hpp` | `SimulatedTransport.cpp` | 결정론적 네트워크 시뮬레이션(최소 힙, 지연/지터/손실/중복/재정렬/몰린손실/단절) |
| 15 | `Enet` | `EnetTransport.hpp` | `EnetTransport.cpp`, `third_party/enet/*` | ENet 1.3.18 (`nexoryta_enet_*` 심볼 접두사, Genesyra 와이어 호환) |
| 16 | `Session` | `SessionManager.hpp`, `ConnectionPolicy.hpp` | `SessionManager.cpp`, `ConnectionPolicy.cpp` | `SessionManager`, `ReconnectPolicy`(지수 백오프+지터), `HeartbeatTracker`, `ConnectionRegistry` |

## 빌드 · 테스트 · 패키징 도구
- `CMakeLists.txt`, `CMakePresets.json`, `nexoryta.lock.json`
- `cmake/NexorytaModuleGraph.cmake`, `cmake/NexorytaModules.cmake`, `cmake/NexorytaInstall.cmake`
- `tools/check_module_deps.cmake`, `tools/check_enet_identity.cmake`, `tools/package.cmake`, `tools/test_consumer.cmake`
- `tests/unit/test_*.cpp`, `tests/integration/`, `tests/compatibility/`, `tests/security/`, `tests/fuzz/`, `tests/consumer/`
- `benchmarks/bench_main.cpp`
