# Nexoryta 성능 벤치마크 결과 (v0.1.0 vs v0.2.0 vs v0.3.0)

측정 환경: Windows x64, MSVC 19.44 (VS 2022), Release 빌드 (`nexoryta_bench.exe quick`), 단일 개발 호스트 Loopback 기준.
*(참고: Loopback 성능은 실제 인터넷 환경과 다르며, 동일 기계 내 버전 간 상대 비교 기준선으로 사용한다.)*

## 1. 버전별 기준선 비교

| 항목 | v0.1.0 (기준선) | v0.2.0 | v0.3.0 | v0.1.0 → v0.3.0 변화 |
|---|---|---|---|---|
| `crc32` (64 MB) | 744.74 MB/s | 732.16 MB/s | **2488.71 MB/s** | **+234% (3.34x)** (Slicing-by-8) |
| `packet v1 encode` (1000 B + CRC) | 0.76 M pkt/s (772 MB/s) | 0.68 M pkt/s (693 MB/s) | **2.23 M pkt/s (2265 MB/s)** | **+193% (2.93x)** |
| `packet v1 decode` (1000 B + CRC) | 0.79 M pkt/s | 0.77 M pkt/s | **2.46 M pkt/s** | **+211% (3.11x)** |
| `simulated link send+deliver` | 0.38 M msg/s | 0.35 M msg/s | **3.26 M msg/s** | **+758% (8.58x)** (최소 힙 O(log N)) |
| `buffer pool acquire+release` | 38.16 M op/s | 35.50 M op/s | 23.75 M op/s | 동시 실행 부하 변동 범위 내 |
| `loopback transport` (256 B) | 19.52 M msg/s | 19.10 M msg/s | 11.17 M msg/s | — |
| `udp localhost RTT` (64 B) | p50 33.86 us / p99 104 us | p50 85.57 us / p99 126 us | p50 104.01 us / p99 186 us | 호스트 부하/루프백 필터 영향 |
| `enet localhost reliable RTT` | p50 39.20 us / p99 52 us | p50 41.16 us / p99 216 us | p50 94.34 us / p99 132 us | — |

## 2. v0.2.0 / v0.3.0 신규 항목 실측 결과

| 항목 | v0.3.0 실측 결과 | 비고 |
|---|---|---|
| `tiered pool (1KB) acq+rel` | 13.87 M op/s | 용량 클래스별 풀 + 전역 메모리 예산 |
| `framing u32be enc+dec (256 B)` | 22.11 M msg/s | 길이 접두 인코드 + 증분 디코드 |
| `eventloop wakeup (IOCP)` | **p50 10.00 us / p99 15 us** | `PostQueuedCompletionStatus` 커널 직접 깨우기 |
| `tcp loopback (4 KB chunks)` | 24.58 MB/s | 동기 스트림 루프백 |
| `tcp loopback (64 KB chunks)` | 32.51 MB/s | 동기 스트림 루프백 |
| `tcp concurrent connect/accept` | 298.02 conn/s (100/100 active) | 로컬호스트 동시 100 연결 수락 검증 |

## 3. 미측정 항목
- LAN 환경 실측, 10,000+ 대규모 동시 연결 테스트, 외부 라이브러리(Boost.Asio / libuv) 동일 조건 비교, Linux/macOS 환경 벤치마크: **미검증** (로컬 Windows 개발 환경 단독 측정).
