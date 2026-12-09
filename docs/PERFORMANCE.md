# 성능 (v0.1.0 기준선)

**측정 환경**: Windows 11 Pro (26300), Intel Core i7-14700K, 64 GB, MSVC 19.44 (VS 2022) Release `/O2`, Ninja Multi-Config.
`benchmarks/bench_main.cpp` (`nexoryta_bench`, full 모드) 를 한 번 돌린 값이다. 반복 측정 · 분산 · 다른 기계 비교는 하지
않았다 — **비교용 기준선이며 보증값이 아니다.** localhost 수치는 실제 망의 지연 · 손실을 포함하지 않는다.

## 1. 마이크로 벤치마크

| 항목 | 결과 | 비고 |
|---|---|---|
| Packet v1 encode (CRC 켬) | 0.63 M pkt/s (643 MB/s) | 1,000 B 페이로드 |
| Packet v1 decode (CRC 검사) | 0.66 M pkt/s | |
| CRC-32 | 664 MB/s | 테이블 방식 (바이트 단위). SIMD/슬라이스는 v0.3 후보 |
| BufferPool acquire/release | 23.5 M op/s | 뮤텍스 1 개, 경합 없음 |
| LoopbackTransport send+poll | 10.07 M msg/s (2,577 MB/s) | 256 B 메시지, 같은 스레드 |
| SimulatedTransport send+poll | 0.17 M msg/s | 64 B, 지연 50 · 지터 10 · 손실 5 %. **알려진 문제**: 대기열이 정렬된 deque 에 삽입 (O(n)). 시험용이라 v0.1 은 그대로 |
| UDP localhost RTT (Packet v1 echo) | p50 94 µs, p99 161 µs | 시간 초과 1 회 (아래 3 장) |
| ENet localhost RTT | p50 45 µs, p99 205 µs | `wait(1)` 루프, 같은 프로세스 |

## 2. 통합 측정

**UDP echo** (`tests/integration/test_udp_echo.cpp`, 500 메시지, stop-and-wait):

| | RTT p50 | 재전송 |
|---|---|---|
| IPv4 | 0.126 ms | 1 |
| IPv6 | 0.133 ms | 0 |

**결정적 망 흉내 행렬** (`tests/integration/test_simulation_matrix.cpp`, 손실 0 · 1 · 5 · 10 · 30 % × 지연 10 · 50 · 100 · 250 ms).
흉내 시계라 기계와 관계없이 같은 값이 나온다. 예:

| 설정 | Control (ReliableOrdered) p50 | 비고 |
|---|---|---|
| 손실 0 %, 지연 10 ms | 11.25 ms | 지터 포함 |
| 손실 1 %, 지연 250 ms | 678 ms | 재전송 지연 (2 × 250) + head-of-line blocking — ENet 과 같은 성질 |

측정한 손실률은 모든 칸에서 설정값의 5σ 안 (테스트가 확인).

## 3. 해석과 주의

- UDP RTT 측정의 "시간 초과 1 회" 와 echo 의 재전송 1 회는 이 기계에서 **새 UDP 소켓으로 가는 첫 데이터그램이 버려지는**
  현상 때문이다 (순수 Python 소켓으로도 재현 — `DEVELOPMENT_LOG.md`). Nexoryta 코드의 손실이 아니다.
- ENet RTT 가 UDP stop-and-wait 보다 작은 것은 ENet 쪽이 같은 프로세스 · 바쁜 폴링이고 UDP 쪽은 `waitReadable` 로 잠들기
  때문이다. 두 값을 프로토콜 간 비교로 읽지 않는다.
- Genesyra `bench/NetBench.cpp` 와의 직접 비교는 이관 7 단계 (Adapter) 뒤에 한다 (`MIGRATION.md` 14 단계).

## 4. 다시 재기

```powershell
.\build.cmd --build build/windows-msvc --config Release --target nexoryta_bench
build\windows-msvc\benchmarks\Release\nexoryta_bench.exe          # full
build\windows-msvc\benchmarks\Release\nexoryta_bench.exe quick    # CI 용 짧은 실행
```
