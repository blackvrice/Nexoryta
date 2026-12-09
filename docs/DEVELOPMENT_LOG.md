# 개발 기록 (v0.1.0)

결정 · 발견 · 문제와 해결. 날짜는 2026-12-09 (v0.1.0 작업 기간).

## 1. 이 기계에서 첫 UDP 데이터그램이 사라진다

- **증상**: UDP 테스트의 `waitReadable` 이 가끔 시간 초과. 실패는 늘 새 소켓으로 보낸 첫 패킷.
- **확인**: 순수 Python (`socket` 모듈) 으로 bind → sendto → recv 를 반복해도 같은 현상. Nexoryta 코드와 관계없다 —
  Windows 의 패킷 필터 (방화벽 · 보안 제품) 가 새 흐름의 첫 패킷을 잡는 것으로 보인다.
- **대응**: 테스트 도우미 `sendUntilReadable` (`tests/support/TestSupport.hpp`) — 읽을 수 있을 때까지 최대 30 번 다시 보낸다.
  실제 응용은 UDP 손실을 늘 견뎌야 하므로 라이브러리는 바꾸지 않았다. 벤치마크의 "시간 초과 1 회" 도 이 현상이다.

## 2. loopback TCP FIN 이 사라진다

- **증상**: `Socket: TCP connect, accept, exchange and orderly shutdown` 이 병렬 ctest 중 가끔 멈춤 (처음엔 시간 제한
  없는 `accept`/`receive` 라 무한 대기).
- **1 차 대응**: 모든 블로킹 호출에 시간 제한 (`waitReadable` 5 s, `setReceiveTimeout`). 그러자 `shutdown(Send)` 뒤 EOF 를
  기다리는 `receive` 가 `Timeout (10060)` 으로 실패.
- **확인**: 같은 순서를 순수 Python 으로 300 번 — 부하가 없어도 30 번 (10 %) FIN 이 오지 않았다. 30 초를 기다려도
  오지 않았다 (재전송으로 늦게 오는 것이 아님). Nexoryta 의 shutdown 매핑 (`SD_SEND` / `SHUT_WR`) 은 맞다.
- **대응**: 테스트가 새 연결로 최대 5 번 시도하고, 질서 있는 EOF 를 한 번은 봐야 통과 (사라진 시도는 MESSAGE 로 남김).
  localhost 를 쓰는 테스트 (Socket · Udp · Enet · Integration · GenesyraOracle · 예제 2 개) 는 `RESOURCE_LOCK
  localhost_network` 로 동시에 돌지 않게 했다. 이후 Debug · Release 각 4 번 연속 통과.

## 3. 오라클이 찾은 파싱 차이

- 초안의 `TransportEndpoint::parse` 는 대괄호 없이 ':' 가 둘 이상이면 IPv6 로 보고 포트를 따로 찾지 않았다.
- Genesyra 는 항상 마지막 ':' 로 나눈다 (`x:80:90` → host `x:80`, port 90). 오라클 테스트가 차이를 잡았다.
- **결정**: Genesyra 규칙으로 되돌림. IPv6 는 `[addr]:port` 대괄호 형식만 추가로 받는다 (Genesyra 가 받지 않던 입력이라
  호환을 깨지 않는다). 대괄호 없는 IPv6 글은 Genesyra 와 똑같이 (잘못) 읽힌다 — 문서에 적었다.

## 4. `connectTimeoutMs` 추가

- ENet 의 접속 시간 초과는 peer 시간 초과 설정 (32 / 5000 / 15000) 을 따라 닫힌 포트로의 접속 실패가 15 초 넘게 걸렸다.
  `ConnectFailed` 테스트 하나가 테스트 전체 시간을 지배했다.
- **결정**: `EnetTransportOptions::connectTimeoutMs` (기본 0 = ENet 기본, Genesyra 와 같음). 0 이 아니면 `enet_host_connect`
  직후 그 peer 에만 `enet_peer_timeout(limit, ms, ms)`. 와이어에는 영향이 없다 (로컬 시간 초과만).

## 5. ENet 심볼 접두사

- Genesyra 의 ENet 과 Nexoryta 의 ENet 을 한 프로세스 (오라클 테스트, 이관 중의 Genesyra) 에 링크하면 같은 이름이 충돌한다.
- **결정**: 소스를 고치지 않고 강제 include 헤더 `nexoryta_enet_prefix.h` 로 공개 함수 · 전역을 `nexoryta_enet_*` 로
  `#define`. ENet 의 리스트 매크로 (`enet_list_begin` 등) 는 이미 매크로라 다시 정의하면 C4005 경고 — 목록에서 뺐다.
  재생성 명령은 `third_party/enet/README.md`.

## 6. 신뢰 채널 흉내의 head-of-line blocking

- 손실 1 %, 지연 250 ms 에서 Control 채널 p50 이 678 ms. 한 패킷의 "재전송 지연" 이 같은 채널의 뒤 패킷을 모두 늦춘다.
- Genesyra 의 SimulatedTransport 와 같은 성질이고 실제 ENet (채널별 순서 보장) 과도 같아 유지했다. 행렬 테스트는 이 값을 기준선으로 둔다.

## 7. 서브넷 파싱은 엄격하게

- `Subnet::parse("10.0.0.1/8")` 처럼 접두사 밖 비트가 있으면 거절한다 (설정 오타를 숨기지 않기 위해). 정규화가 필요하면
  `Subnet::fromAddress(addr, prefix)`.

## 8. 빈 모듈 타깃을 만들지 않는다

- Tls · Tcp · EventLoop · Http · Codec 등 후속 모듈은 `NexorytaModuleGraph.cmake` 에도 없다. 로드맵에만 있다.
- Serivexa 는 잠금 파일에 고정만 하고 (`NEXORYTA_WITH_SERIVEXA=ON` 이면 받아서 연결 확인), 어떤 타깃도 링크하지 않는다.

## 9. 도구 메모

- PowerShell 에서 `ctest` 가 PATH 에 없다 — `.\build.cmd ctest ...` (vcvars 환경).
- Windows 의 `python` 은 스토어 스텁일 수 있다 — `py -3`.
- CMake 정규식에는 `{n}` 반복이 없다 — `fetch_genesyra.cmake` 의 커밋 해시 검사는 길이 + `^[0-9a-f]+$`.
