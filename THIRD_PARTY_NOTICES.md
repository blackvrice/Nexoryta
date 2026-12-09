# Third-party notices

Nexoryta 바이너리 패키지에 들어가거나 빌드에 쓰이는 외부 코드.

## ENet 1.3.18 — 라이브러리에 포함 (Nexoryta::Enet)

- 출처: http://enet.bespin.org/ (Genesyra `external/enet` 와 바이트 단위로 같다 — `tools/check_enet_identity.cmake`)
- 위치: `third_party/enet/` (수정 없음. 심볼 이름만 강제 include 헤더로 `nexoryta_enet_*` 로 바뀐다)
- 라이선스: MIT

```
Copyright (c) 2002-2024 Lee Salzman

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

(정확한 원문은 `third_party/enet/LICENSE`.)

## doctest — 테스트 전용 (패키지에 들어가지 않는다)

- 위치: `tests/third_party/doctest/` · 라이선스: MIT (`tests/third_party/doctest/LICENSE.txt`)

## 의존 SDK (별도 패키지 — 포함하지 않는다)

- **Axiontela** 0.1.0 (MIT) — 필수. `nexoryta.lock.json` 의 URL · SHA-256 으로 받는다.
- **Serivexa** 0.1.0 (MIT) — 선택, v0.1.0 의 어떤 모듈도 링크하지 않는다 (`docs/DEPENDENCIES.md`).
