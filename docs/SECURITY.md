# 보안 (v0.1.0)

## 1. 위협 모델과 범위

v0.1.0 은 **암호화 · 인증을 제공하지 않는다.** ENet 전송과 Packet v1 은 평문이며, 같은 경로의 누구나 엿보거나 바꾸거나
위조할 수 있다. 신뢰하는 네트워크 (LAN · VPN · 개발 환경) 에서만 쓰고, 인터넷에 노출하려면 v0.4 (TLS/DTLS) 를 기다리거나
그 아래에 검증된 보안 터널을 둔다. Packet v1 의 CRC-32 는 **우발적 손상 검출용**이며 위조를 막지 못한다.

자체 암호 알고리즘은 만들지 않는다. TLS · 서명 · 키 교환은 검증된 라이브러리 (OpenSSL / SChannel / mbedTLS 중 선택 —
로드맵 v0.4) 로만 넣는다.

## 2. 외부 입력 처리 규칙

- 원격에서 온 모든 바이트는 신뢰하지 않는다. 길이 필드는 할당 전에 남은 바이트 · 상한과 비교한다 (`PacketReader`,
  `decodePacket`). 넘으면 오류 상태 — 예외 · 단언 · 정의되지 않은 동작이 없다.
- 상한 (`NetworkLimits`): 연결 수, 주소당 연결, 대기 핸드셰이크, 패킷 · 메시지 크기, 큐 메시지 · 바이트, 메모리, 초당
  패킷, 핸드셰이크 · 유휴 시간 초과. `SessionManager` 가 넘친 상대를 `ServerFull` · `Rejected` · `ProtocolError` ·
  `Timeout` 으로 끊는다.
- UDP 크기는 시스템 호출 전에 검사한다 (`MessageTooLarge`). 받기는 잘림 (`truncated`) 을 알려 준다.
- 주소 파싱은 엄격하다 (선행 0, 짧은 IPv4 형식, 이름 zone, 접두사 밖 비트 거절).
- POSIX 에서 끊긴 상대에게 써도 SIGPIPE 로 죽지 않는다. 소켓은 자식 프로세스에 상속되지 않는다.
- Windows UDP 소켓은 ICMP "포트 닿지 않음" 으로 재설정되지 않게 한다 (`SIO_UDP_CONNRESET` 끔 — 상대가 위조 ICMP 로
  서버 소켓을 끊는 것을 막는다).

## 3. 검증

| 시험 | 내용 |
|---|---|
| `tests/security/test_malformed_input.cpp` | 유효 패킷의 모든 잘림, 무작위 데이터그램, 과대 길이 필드, 적대적 읽기 입력 (할당 · 넘침 없음), 적대적 주소 글, 망 흉내 설정 상한, 접속 폭주가 세션 상한에 막힘 |
| `tests/fuzz/fuzz_smoke.cpp` (CTest `FuzzSmoke`) | 무작위 · 변이 입력 20,000 회를 디코더 · 파서에 (seed 고정). 충돌 · 새니타이저 오류 없음이 통과 조건 |
| 세션 상한 테스트 | ServerFull · 주소당 · 대기 핸드셰이크 · 크기 · 속도 · 시간 초과 |
| ASan + UBSan · TSan | CI 의 `linux-clang-asan` · `linux-clang-tsan` (로컬에서 돌리지 않음 — `COMPATIBILITY.md`) |

FuzzSmoke 는 커버리지 기반 퍼저가 아니다. libFuzzer 대상은 로드맵 v0.9 (보안 검사).

## 4. 로그와 개인 정보

라이브러리는 로그를 직접 쓰지 않는다. 오류 글 (`NetworkError::message/context`) 에는 연산 이름 · 크기 · 운영체제 코드만
넣고, **메시지 본문 · 인증 정보 · 개인 정보를 넣지 않는다.** 주소는 오류 맥락에 들어갈 수 있다 (응용이 로그로 보낼 때
판단한다). `formatMetricsLine/Json` 은 수치만 낸다.

## 5. 취약점 신고

공개 이슈 대신 저장소의 GitHub Security Advisory (private vulnerability reporting) 로 알린다.
