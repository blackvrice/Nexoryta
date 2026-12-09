# Nexoryta API (v0.1.0)

모든 이름은 `namespace nexoryta` (실제로는 `nexoryta::abi_v0_1` 인라인 네임스페이스). 헤더는 `<nexoryta/<module>/...>`.
실패할 수 있는 함수는 `NetworkResult<T>` · `NetworkStatus` 를 돌려주고 `[[nodiscard]]` 다.

## Base — `<nexoryta/base/*.hpp>`

| 이름 | 설명 |
|---|---|
| `NetworkErrorCode` | None · InvalidArgument · InvalidState · ConnectionRefused/Reset/Aborted/Closed · NotConnected · Timeout · Cancelled · AddressInUse · AddressFamilyNotSupported · AddressResolutionFailed · WouldBlock · InProgress · PartialTransfer · MessageTooLarge · MalformedPacket · ProtocolMismatch · ResourceLimitExceeded · Unsupported · SystemError 등 35 개 |
| `NetworkError` | `code`, `message`, `context`, `systemCode`; `describe()`, `toAxiontelaError()` |
| `NetworkResult<T>` · `NetworkStatus` | `std::expected<T, NetworkError>` · `<void>` |
| `makeNetworkError(code, msg, ctx = {}, sys = 0)` | `std::unexpected` 를 만든다 |
| `isTransient(code)` · `isConnectionLoss(code)` | 다시 시도할 만한가 · 연결이 끊겼나 |
| `ConnectionId` (u32) · `SessionId` (u64) · `MessageId` · `CorrelationId` | 강한 id. 0 = 무효 |
| `NetworkLimits` | 연결 · 주소별 · 대기 핸드셰이크 · 패킷 · 메시지 · 큐 · 메모리 · 초당 패킷 · 시간 초과. `validate()` |
| `NetworkStatistics` | rtt · 분산 · 손실 · 송수신 바이트 · 패킷 (Genesyra TransportStats 와 같은 필드) |
| `NetworkTimestamp` · `networkNow()` | 단조 시계 마이크로초 |

## Address — `<nexoryta/address/IpAddress.hpp>`, `<nexoryta/address/Endpoint.hpp>`

- `IPv4Address::parse("1.2.3.4")` — 엄격 (선행 0 · 공백 · 짧은 형식 거절). `isLoopback/isPrivate/isMulticast/isLinkLocal/isBroadcast`.
- `IPv6Address::parse("2001:db8::1%3")` — 숫자 zone 만. `toString()` 은 RFC 5952. `v4Mapped`, `isV4Mapped`, `toV4`.
- `IpAddress` — 둘 중 하나. `unmapped()` 는 v4-mapped 를 IPv4 로.
- `Endpoint{address, port}` — `parse("1.2.3.4:80")`, `parse("[::1]:80")`, `toString()`, `loopbackIPv4(port)` …
- `Subnet::parse("10.0.0.0/8")` (접두사 밖 비트가 있으면 거절), `fromAddress(addr, prefix)` (정규화), `contains`, `broadcastAddress` (IPv4).
- `isValidHostname(name)` — RFC 1123.

## Socket — `<nexoryta/socket/Socket.hpp>`

`Socket::open(family, SocketType::{Stream,Datagram})`, `bind`, `listen`, `accept → AcceptResult{socket, remote}`,
`connect` (논블로킹이면 `InProgress` 뒤 `waitWritable` + `pendingError`), `shutdown`, `send/receive`,
`sendTo/receiveFrom → ReceiveFromResult{bytes, from, truncated}`, `localEndpoint`, `remoteEndpoint`, `release`, `adopt`.
`pollSockets(entries, timeout)`, `waitReadable`, `waitWritable`.

### 소켓 옵션 — 플랫폼 표

| 메서드 | Windows | Linux · macOS | 비고 |
|---|---|---|---|
| `setNonBlocking` | `FIONBIO` | `O_NONBLOCK` | |
| `setReuseAddress` | `SO_REUSEADDR` | `SO_REUSEADDR` | Windows 의 SO_REUSEADDR 는 다른 소켓이 같은 포트를 **빼앗을 수** 있다 — 서버는 `setExclusiveAddressUse` 를 권한다 |
| `setExclusiveAddressUse` | `SO_EXCLUSIVEADDRUSE` | `Unsupported` | POSIX 는 기본이 배타적 |
| `setNoDelay` · `setKeepAlive` | `TCP_NODELAY` · `SO_KEEPALIVE` | 같음 | Stream 만 |
| `setBroadcast` | `SO_BROADCAST` | 같음 | Datagram 만 |
| `set/ReceiveBufferSize` · `SendBufferSize` | `SO_RCVBUF` · `SO_SNDBUF` | 같음 | Linux 는 읽으면 요청의 약 2 배 |
| `setIPv6Only` | `IPV6_V6ONLY` | 같음 | bind 전. Windows 기본 on, Linux 기본 off (sysctl) — 명시해서 쓴다 |
| `setReceiveTimeout` · `setSendTimeout` | DWORD ms | `timeval` | 만료 = `Timeout` |
| `setLinger(optional<seconds>)` | `SO_LINGER` | 같음 | Stream 용 |
| `join/leaveMulticastGroup` · `setMulticastTtl` · `setMulticastLoopback` | `IP(V6)_ADD_MEMBERSHIP` 등 | 같음 | |
| `setUdpIgnoreConnectionReset` | `SIO_UDP_CONNRESET` | 성공 (아무것도 안 함) | Windows 만 ICMP 로 UDP 소켓이 "재설정" 된다 |
| SIGPIPE | 해당 없음 | `MSG_NOSIGNAL` (Linux) · `SO_NOSIGPIPE` (macOS) | 끊긴 상대에게 써도 프로세스가 죽지 않는다 |

자식 프로세스 상속 끄기: Windows `SetHandleInformation`, POSIX `FD_CLOEXEC`.

## Buffer — `<nexoryta/buffer/Buffer.hpp>`

`ByteBuffer(maxSize)` (`append` 는 전부 아니면 아무것도), `BufferPool(blockSize, maxBlocks)` → `acquire() →
PooledBuffer` (RAII, 스레드 안전), `MessageQueue({maxMessages, maxBytes})` (`push` · `pop` · `canAccept`), `gather`.

## Udp — `<nexoryta/udp/UdpSocket.hpp>`

`UdpSocket::bind(endpoint, UdpOptions)`, `open(family)`, `sendTo` (크기 > `maxDatagramSize()` 면 시스템 호출 전에
`MessageTooLarge`, 덜 보내면 `PartialTransfer`), `receiveFrom → Datagram{bytes, from, truncated}`, `connect` · `send`,
멀티캐스트. 상수 `kSafeDatagramSize = 1200`, `kEthernetDatagramSizeIPv4 = 1472`.

## Packet — `<nexoryta/packet/Packet.hpp>`

`PacketWriter(out, maxSize)` (넘치면 `error()`), `PacketReader(span)` (빅 엔디안 `be16/32/64`, LE, varint, 상한 있는
`string(max)` · `varU(max)`), `sequenceGreaterThan/LessThan/Difference<U>` (RFC 1982), `crc32(data, prev)`,
`encodePacket(header, payload, withChecksum, out, limits)`, `decodePacket(datagram, expectedProtocolId, limits)`.
형식은 `PROTOCOL_SPECIFICATION.md` 2 장.

## Diagnostics — `<nexoryta/diagnostics/Metrics.hpp>`

`JitterEstimator`, `PacketLossEstimator` (u16 감김, 64 창, 중복 · 순서 바뀜 · 늦음), `ThroughputMeter(windowMs)`,
`LatencyHistogram` (`percentile`), `ConnectionMetrics`, `formatMetricsLine/Json`.

## Transport — `<nexoryta/transport/Transport.hpp>`, `LoopbackTransport.hpp`

`DeliveryMode`, `ChannelLayout` (`legacyThreeChannel()`, `single(mode)`, `validate`), `legacy::kControlChannel/
kSnapshotChannel/kBulkChannel`, `TransportEndpoint::parse(text, defaultPort)`, `DisconnectReason` (★ 값 고정),
`TransportEvent`, `TransportCapabilities`, `ITransport`. `LoopbackNetwork` + `LoopbackTransport(network, options)`.

## Simulation — `<nexoryta/simulation/SimulatedTransport.hpp>`

`SimulatedLinkDesc` (latency · jitter · loss · bandwidth · seed · dup · reorder · burst), `SimulatedTransport(inner,
desc, clock)`, `addOutage(start, duration)`, `simulatedStats()`, `parseSimulatedLink("latency=80,jitter=10,loss=0.05,
kbps=512,dup=0.01,reorder=0.02,reorder_ms=30,burst_enter=0.01,burst_exit=0.3,burst_loss=0.8,seed=7")`,
`describeSimulatedLink`, `wrapSimulated(owned, desc)`.

## Enet — `<nexoryta/enet/EnetTransport.hpp>`

`EnetTransport::create(EnetTransportOptions)` — 기본값이 Genesyra 와 같다 (세 채널, 32/5000/15000, 8 peer, 체크섬 끔,
SIO_UDP_CONNRESET 끔). `connectTimeoutMs` (0 = ENet 기본), `maxPacketSize`, `maxWaitingData`, 대역폭. `enetVersion()`.

## Session — `<nexoryta/session/SessionManager.hpp>`

`SessionManager::create(transport, SessionManagerOptions{limits, extraTransportSlots})`, `listen`, `connect(to, now)`,
`update(now, events)`, `accept`, `reject`, `close`, `closeAll`, `send`, `broadcast`, `find`, `sessionOf`, `stats`.
이벤트: `Opened` · `Message` (상태 포함) · `Closed` (이유, `closedLocally`). 응용이 부른 `close` 는 이벤트를 내지 않는다.
