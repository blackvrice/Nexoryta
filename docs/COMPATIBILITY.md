# 호환성 · 검증 현황 (v0.3.0, 2026-12-16)

"구현" · "빌드" · "테스트" · "플랫폼 확인" 을 나눠 적는다. **실행하지 않은 것은 확인으로 적지 않는다.**

## 1. 플랫폼

| 플랫폼 | EventLoop 백엔드 | 구현 | 로컬 빌드 | 로컬 테스트 | 소비자 검증 |
|---|---|---|---|---|---|
| Windows x64, MSVC 19.44 (VS 2022), Debug | IOCP + Poll | 예 | 예 (경고 0) | 예 — 27/27 (100%) | 예 (FIND_PACKAGE + LOCKFILE) |
| Windows x64, MSVC 19.44, Release | IOCP + Poll | 예 | 예 (경고 0) | 예 — 27/27 (100%) | 예 (FIND_PACKAGE + LOCKFILE) |
| Windows x64, 동적 라이브러리 (`BUILD_SHARED_LIBS=ON`) | IOCP + Poll | 예 | **미검증** | **미검증** | — |
| Linux x64, GCC 14 / Clang 19 | epoll + Poll | 예 | **미검증** | **미검증** | **미검증** |
| macOS arm64, Apple Clang | kqueue + Poll | 예 | **미검증** | **미검증** | **미검증** |
| ARM64 Windows · Linux | — | 설계상 문제 없음 | **미검증** | **미검증** | — |

POSIX · Linux(`epoll`) · macOS(`kqueue`) 코드는 Windows 로컬 환경에서 컴파일/실행되지 않았으므로 **미검증**으로 기록한다.

Windows 로컬 테스트 27 개 = 모듈별 단위 16 (`Base`, `Address`, `Socket`, `Buffer`, `Udp`, `Tcp`, `Dns`, `Framing`, `EventLoop`, `Async`, `Packet`, `Diagnostics`, `Transport`, `Simulation`, `Enet`, `Session`) + Integration + Security + FuzzSmoke + Compatibility + EnetSourceIdentity + 모듈 의존 검사 2 + 예제 4 (`example_*`). v0.2.0 및 v0.3.0 모두 Debug · Release 27/27 통과, 바이너리 패키지 및 외부 소비자 테스트(FIND_PACKAGE + LOCKFILE) 통과.

## 2. Genesyra 호환

| 항목 | 방법 | 결과 (Windows Debug · Release) |
|---|---|---|
| ENet 소스 동일 | SHA-256 목록 + Genesyra `external/enet` 와 바이트 비교 | 같음 |
| 고정 와이어 값 | `test_wire_golden` (끊기 이유 · 채널 · ENet 옵션 · Packet v1 바이트 · CRC) | 통과 |
| `Endpoint` 파싱 | 오라클 — 같은 입력 목록을 두 구현에 | 같음 (대괄호 IPv6 는 Nexoryta 만 받음 — 의도된 확장) |
| Loopback 이벤트 열 | 오라클 | 같음 |
| Simulated 도착 시각 | 오라클 — 7 가지 설정 (지연 · 지터 · 손실 · 대역폭 · seed) | 같음 |
| ENet 상호운용 | 오라클 — 옛 서버 ↔ 새 클라이언트, 새 서버 ↔ 옛 클라이언트 (3 채널, 끊기 이유 전달) | 통과 |
| 앱 수준 (GenesyraServer ↔ GenesyraClient) | 이관 7 단계 뒤 | **미확인** |

오라클은 Genesyra 커밋 `24e755ff` 의 실제 소스 (`tools/fetch_genesyra.cmake`) 를 함께 빌드한다. 그 저장소를 읽을 수 없는
환경 (CI 에 토큰이 없을 때) 에서는 이 테스트가 만들어지지 않는다 — 통과로 치지 않는다.

## 3. 소켓 옵션의 플랫폼 차이

`API.md` 의 표. 요약: `setExclusiveAddressUse` 는 Windows 만 (POSIX `Unsupported`), `setUdpIgnoreConnectionReset` 은
POSIX 에서 아무것도 하지 않고 성공 (해당 동작이 없다), `IPV6_V6ONLY` 기본값이 플랫폼마다 달라 Nexoryta 는 항상 명시한다.

## 4. 이 개발 기계의 특이 사항 (테스트에 영향)

- 새로 bind 한 UDP 소켓으로 가는 첫 데이터그램이 버려진다.
- loopback TCP 의 FIN 이 약 10 % 확률로 사라진다 (30 초를 기다려도 오지 않는다).
- 둘 다 순수 Python 소켓으로 재현되어 Nexoryta 의 결함이 아니다. 테스트는 다시 보내기 · 새 연결로 다시 시도하고,
  localhost 테스트는 `RESOURCE_LOCK localhost_network` 로 동시에 돌리지 않는다. 다른 기계 · CI 에서는 나타나지 않을 수 있다.

## 5. ABI · 버전 정책

- 인라인 네임스페이스 `nexoryta::abi_v0_1` → `abi_v0_2` → `abi_v0_3`. 0.x 동안 마이너 버전이 바뀌면 ABI 가 바뀔 수 있다
  (`NexorytaConfigVersion.cmake` 는 `SameMinorVersion`).
- 와이어: 레거시 형식은 Genesyra 와 같게 고정. Packet v1 은 고정, 바꾸려면 v2.
- 컴파일러 · CRT: Axiontela 0.3.0 과 같은 MSVC 툴셋 계열 · 같은 CRT (`/MD`, Debug `/MDd` + 접미사 `d`).
