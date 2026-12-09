# AGENTS.md — Nexoryta 에서 일하는 사람 · 에이전트를 위한 규칙

## 빌드 · 테스트 (Windows)

```powershell
.\build.cmd --preset windows-msvc                       # vcvars64 를 불러 cmake 를 돌린다
.\build.cmd --build --preset windows-msvc-debug
.\build.cmd ctest --preset windows-msvc-debug
```

Genesyra 오라클까지: `cmake -DGENESYRA_REPO=<Sandbox 체크아웃> -P tools/fetch_genesyra.cmake` 뒤
`-DNEXORYTA_GENESYRA_DIR=build/genesyra-oracle` 로 configure.

## 지켜야 할 것

1. **와이어 값을 바꾸지 않는다**: `DisconnectReason` 값, 레거시 채널 번호 · 모드, ENet 기본 옵션, Packet v1 바이트.
   바꾸면 `tests/compatibility` 가 실패해야 정상이다. 새 형식은 새 버전 번호로.
2. **ENet 소스를 고치지 않는다** (`third_party/enet`). 고쳐야 하면 Genesyra 와의 상호운용이 깨지는지 먼저 확인하고
   `enet.sha256` · 접두사 헤더를 함께 갱신한다.
3. **공개 헤더에 OS · 서드파티 헤더 금지** (windows.h · winsock2 · sys/socket · enet 등). `tools/check_module_deps.cmake` 가 막는다.
4. **모듈 그래프** (`cmake/NexorytaModuleGraph.cmake`) 밖의 include 금지. 전송 계층 (Base ~ Enet) 은 Serivexa 를 쓰지 않는다.
5. **가짜 성공 금지**: 미지원은 `Unsupported`, 미구현 모듈은 타깃을 만들지 않는다.
6. 오류는 `NetworkResult<T>` / `NetworkStatus` — 예외를 던지지 않는다. 외부 입력에 단언을 쓰지 않는다.
7. 로그에 인증 정보 · 개인 정보 · 메시지 본문을 남기지 않는다.
8. 자체 암호 알고리즘을 만들지 않는다 (TLS · 암호화는 검증된 라이브러리로 — 로드맵 v0.4).
9. 실행하지 않은 테스트를 성공으로 적지 않는다. 플랫폼 확인 여부는 `docs/COMPATIBILITY.md` 에 사실대로.
10. Genesyra (Sandbox) master 에 직접 병합하지 않는다 — 이관은 `docs/MIGRATION.md` 의 단계와 승인을 따른다.

## 코드 스타일

C++23, 네임스페이스 `nexoryta::inline NEXORYTA_ABI_NAMESPACE`, 4 칸 들여쓰기, 120 열. 주석은 한국어 (Genesyra ·
Axiontela 와 같은 관례), 식별자 · 오류 글은 영어. 테스트 이름 `"<주제>: <행동> <조건>"`.
