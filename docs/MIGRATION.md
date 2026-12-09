# Genesyra → Nexoryta 이관 계획

**원칙**: Nexoryta 를 독립적으로 개발 · 검증한 뒤 Genesyra 에 **바이너리 패키지**로 넣는다. 작업은
`feature/nexoryta-integration` 브랜치에서 하고, **사용자 승인 없이 Genesyra master 에 병합하지 않는다**. 기존 프로토콜을
바꿔야 하면 새 프로토콜 버전 (`kProtocolVersion` 증가) 으로 한다.

## 단계와 상태 (2026-12-09)

| # | 단계 | 상태 | 근거 · 산출물 |
|---|---|---|---|
| 1 | 기존 네트워크 기능 · 테스트 기준선 확보 | 완료 | `analysis/GENESYRA_NETWORK_ANALYSIS.md`, 고정 커밋 `24e755ff` (잠금 파일) |
| 2 | 기존 네트워크 프로토콜 명세 작성 | 완료 | `PROTOCOL_SPECIFICATION.md` 1 장 |
| 3 | 기존 코드와 Nexoryta 의 오라클 테스트 | 완료 (Windows) | `tests/compatibility/test_genesyra_oracle.cpp` — Genesyra 코드를 그대로 빌드해 견준다 |
| 4 | Nexoryta 바이너리 패키지 배포 | 완료 (Windows x64) | GitHub Release v0.1.0 — ZIP · 심볼 · .sha256. Linux · macOS 패키지 없음 |
| 5 | `feature/nexoryta-integration` 브랜치 생성 | 완료 | blackvrice/Sandbox PR #9 (사용자 승인 — PR 까지만) |
| 6 | SDK 잠금 파일 추가 | 완료 (PR #9) | Genesyra `nexoryta.lock.json` — sdks.Axiontela 는 axiontela.lock.json 과 같아야 |
| 7 | Socket · Transport API 를 Adapter 로 연결 | 완료 (PR #9) | Genesyra `network/transport` 의 pimpl 어댑터 · `NexorytaInterop` — 공개 API 그대로 |
| 8 | Reliability · Channel 이전 | 완료 (PR #9) | ENet 을 Nexoryta 패키지에서 — 채널은 `legacyThreeChannel()` |
| 9 | Session · Message 처리 이전 | 미착수 | ServerHost 의 연결 표 → `SessionManager`. 메시지 카탈로그는 Genesyra 에 남음 |
| 10 | 기존 네트워크 데이터 바이트 비교 | 미착수 | 오라클의 상호운용 시험을 Genesyra 쪽 CI 로 |
| 11 | 기존 Client/Server 상호운용성 검증 | 일부 (전송 계층만) | 옛 EnetTransport ↔ 새 EnetTransport 양방향 확인. 앱 수준 (GenesyraServer ↔ 클라이언트) 은 7 단계 뒤 |
| 12 | 손실 · 지연 환경 회귀 테스트 | Nexoryta 쪽 완료 | `test_simulation_matrix` (손실 0–30 % × 지연 10–250 ms). Genesyra 수렴 시험은 7 단계 뒤 |
| 13 | WorldHash · 결정론 검증 | 완료 (Windows Debug, 로컬) | PR #9 브랜치에서 Genesyra 전체 ctest 142/143 (실패 1 은 master 에서도 — 무관) — net_convergence · replay_record · 골든 포함 |
| 14 | 성능 회귀 검사 | 기준 수치만 | `PERFORMANCE.md`. Genesyra `NetBench` 와 비교는 7 단계 뒤 |
| 15 | 중복 코드 단계적 제거 | 전송 계층 완료 (PR #9) | 옛 Loopback · Simulated · ENet 구현 · `external/enet` 삭제 (Genesyra ADR-0293). 세션 · 메시지는 9 단계 |
| 16 | 바이너리 패키지 기본 활성화 | 완료 (PR #9) | 기본 PACKAGE — 옛 구현이 없어 유일한 길 |
| 17 | Windows CI 통과 후 master 병합 검토 | 미착수 | **사용자 승인 필요** |

## Adapter (7 단계 설계)

Genesyra 의 `sbx::net::INetworkTransport` 를 그대로 두고, 구현만 Nexoryta 로 바꾼다 (호출자 수정 없음).

```cpp
// Genesyra 쪽: network/transport/NexorytaTransportAdapter.hpp (새 파일)
class NexorytaTransportAdapter final : public sbx::net::INetworkTransport {
    std::unique_ptr<nexoryta::ITransport> m_impl;   // EnetTransport / LoopbackTransport / SimulatedTransport
    // send(conn, Channel c, bytes)  → m_impl->send(conn, static_cast<ChannelId>(c), bytes)  (결과는 버린다 = 옛 동작)
    // poll(out)                     → 이벤트 변환 (필드가 같다: type · connection · channel · reason · data)
    // stats(conn)                   → NetworkStatistics → TransportStats (같은 필드)
};
```

| Genesyra | Nexoryta |
|---|---|
| `sbx::net::Endpoint` | `TransportEndpoint` (같은 필드 · 같은 parse 규칙) |
| `Channel::Control/Snapshot/Bulk` | `legacy::kControlChannel/kSnapshotChannel/kBulkChannel` |
| `DisconnectReason` | 같은 값 (`static_cast`) |
| `TransportEvent` · `TransportStats` | `TransportEvent` · `NetworkStatistics` |
| `EnetTransport::create()` | `EnetTransport::create(EnetTransportOptions{})` (기본 옵션 = 같다) |
| `SimulatedLinkDesc` · `--netsim` 문자열 | `SimulatedLinkDesc` · `parseSimulatedLink` (같은 키 + 확장 키) |

Legacy Adapter (Genesyra 프로토콜 유지) 와 Nexoryta 신규 프로토콜 (Packet v1 등) 은 섞지 않는다. Genesyra 의 와이어는
이관 중에도 ENet + Genesyra 메시지 그대로다.

## 되돌리기

각 단계는 CMake 옵션 (`GENESYRA_USE_NEXORYTA`, 기본 OFF → 16 단계에서 ON) 으로 켜고 끈다. 문제가 생기면 옵션을 끄거나
잠금 파일을 이전 버전으로 되돌린다. Genesyra 의 기존 transport 코드는 15 단계까지 지우지 않는다.

## 승인이 필요한 결정

- 5 단계 브랜치 생성과 Genesyra 저장소에 대한 모든 푸시
- 17 단계 master 병합
- 프로토콜 버전 변경이 필요해지는 경우
