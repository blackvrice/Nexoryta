# 의존성 (v0.3.0)

| 의존 | 버전 | 필수 | 어디서 | 쓰는 모듈 |
|---|---|---|---|---|
| Axiontela | 0.3.0 | 예 | 바이너리 패키지 (잠금 파일) | Base (`Base`), Buffer (`Memory`), EventLoop (`Threading`, `Task`, `Profiling`), Packet (`Serialization`), Simulation (`Random`), Session (`Random`), Diagnostics (`Profiling`) |
| Serivexa | 0.2.0 | 아니오 | 바이너리 패키지 (잠금 파일, `optional: true`) | 없음 (v0.3.0 — `NEXORYTA_WITH_SERIVEXA=ON`으로 Axiontela 0.3.0 ABI 일치 검증) |
| ENet | 1.3.18 | 예 (Enet 모듈) | `third_party/enet` 에 포함 | Enet |
| doctest | 2.5.0 | 테스트만 | `tests/third_party/doctest` | 테스트 |

운영체제 라이브러리: Windows `ws2_32` (Socket · Enet) · `winmm` (Enet), POSIX 는 libc 만.

## 1. 잠금 파일 `nexoryta.lock.json`

```json
{
  "format": 1,
  "sdks": {
    "Axiontela": { "version": "0.1.0", "packages": { "<platform>": { "url": "...", "sha256": "..." } } },
    "Serivexa":  { "version": "0.1.0", "optional": true, "packages": { ... } }
  },
  "references": { "Genesyra": { "repository": "...", "commit": "<40 자리>" } }
}
```

- 플랫폼 id: `windows-x64-msvc`, `linux-x64-gnu`, `macos-arm64-appleclang` (`cmake/NexorytaPlatformId.cmake`).
- 정확한 버전 · 정확한 아카이브 SHA-256 만 받는다. "최신" 을 자동으로 받지 않는다. 버전을 올리는 것 = 잠금 파일 수정
  (코드 리뷰를 거친다), 되돌리기 = 잠금 파일을 되돌린다 (캐시에 남은 버전은 다시 받지 않는다).
- 캐시: `AXIONTELA_CACHE_DIR` (기본 Windows `%LOCALAPPDATA%\axiontela\cache`, 그 밖 `$XDG_CACHE_HOME/axiontela` ·
  `~/.cache/axiontela`), 구조 `<cache>/<sdk>/<version>/<platform>/`.
- `references.Genesyra` 는 빌드 의존이 아니다. 오라클 테스트가 비교할 Genesyra 커밋을 고정한다 (`tools/fetch_genesyra.cmake`).

## 2. Axiontela 를 얻는 세 모드 (`NEXORYTA_AXIONTELA_MODE`)

| 모드 | 동작 | 용도 |
|---|---|---|
| `PACKAGE` (기본) | 잠금 파일의 URL 에서 받아 (또는 캐시) SHA-256 확인 → `find_package(Axiontela CONFIG)` | 일반 빌드 · CI · 릴리스 |
| `SYSTEM` | 이미 설치된 패키지 (`CMAKE_PREFIX_PATH`, `Axiontela_DIR`) 를 찾고 잠금 파일 버전과 맞춘다 | 배포판 · 사내 미러 |
| `SOURCE` | `NEXORYTA_AXIONTELA_SOURCE_DIR` (기본 `../Axiontela`) 를 `add_subdirectory` | SDK 개발 · 새니타이저 (의존까지 계측) |

어느 모드든 타깃 이름은 `Axiontela::<Module>` 로 같고, 연결된 버전이 잠금 파일과 다르면 configure 가 실패한다.
CRT (`/MD` · `/MDd`) 와 Debug postfix 는 Axiontela 와 같은 규칙이어야 한 프로세스에 링크된다
(`cmake/NexorytaCompilerSettings.cmake`).

## 3. Serivexa — 선택 통합 설계

Serivexa (직렬화 · 설정 · 메시지 스키마 SDK) 는 **상위 계층 전용**이다.

- 전송 계층 모듈 (Base · Address · Socket · Buffer · Udp · Packet · Diagnostics · Transport · Simulation · Enet ·
  Session) 은 Serivexa 를 include 하지도 링크하지도 않는다 — `cmake/NexorytaModuleGraph.cmake` 와
  `tools/check_module_deps.cmake` 가 막는다. 이 계층은 바이트 (`std::span<const std::byte>`) 만 다룬다.
- v0.1.0 은 잠금 파일에 버전 · SHA-256 만 고정한다. `-DNEXORYTA_WITH_SERIVEXA=ON` 이면 같은 잠금 파일로 패키지를 받아
  `Serivexa::Binary` · `Serivexa::Json` 이 연결되는지만 확인한다 (아무 타깃도 링크하지 않는다).
- 계획 (로드맵): `Nexoryta::Codec` (v0.6) 이 Serivexa 스키마로 메시지를 인코드해 `ITransport` 에 싣고,
  `Nexoryta::Config` 가 `NetworkLimits` · `EnetTransportOptions` 를 Serivexa JSON 으로 읽는다. 이 모듈들은 그 버전에서
  타깃이 생긴다 — 지금은 빈 타깃을 만들지 않는다.
- Serivexa 가 없을 때: 전송 계층은 영향이 없다. 상위 모듈은 configure 단계에서 꺼진다 (`find_package` 실패를 숨기지 않고
  옵션이 ON 이면 오류).

## 4. 소비자가 Nexoryta 를 얻는 방법

바이너리 패키지 (`tools/package.cmake` 산출물) 안의 `lib/cmake/Nexoryta/consumer/` 에 `NexorytaDependency.cmake` ·
`AxiontelaDependency.cmake` 와 패키지를 만든 잠금 파일 (`nexoryta.lock.json` — Axiontela · Serivexa 고정) 이 있다. 소비자 저장소에 복사해 두고:

```cmake
include(cmake/NexorytaDependency.cmake)
nexoryta_dependency(MODE PACKAGE LOCKFILE ${CMAKE_SOURCE_DIR}/nexoryta.lock.json COMPONENTS Enet Session)
target_link_libraries(app PRIVATE Nexoryta::Enet Nexoryta::Session)
```

소비자 잠금 파일에는 `sdks.Nexoryta` 와 `sdks.Axiontela` 가 함께 있어야 한다 (Nexoryta 패키지가 Axiontela 를 포함하지
않는다). `tools/test_consumer.cmake` 가 이 경로 (설치 패키지 `find_package` 와 잠금 파일 내려받기 둘 다) 를 확인한다.

## 5. ENet 포함 규칙

- `third_party/enet` 은 Genesyra `external/enet` 과 바이트 단위로 같다. `third_party/enet.sha256` 에 파일별 해시.
- 심볼은 강제 include 헤더 `nexoryta_enet_prefix.h` 로 `nexoryta_enet_*` 가 된다 (함수 · 전역). 같은 프로세스에 다른
  ENet (Genesyra) 이 있어도 충돌하지 않는다. ENet 헤더는 공개 헤더에 나오지 않는다.
- 업데이트 절차는 `third_party/enet/README.md` (접두사 헤더 재생성 명령 포함).
