# ENet 1.3.18 (vendored)

- 출처: Genesyra (blackvrice/Sandbox) `external/enet` — 커밋 `24e755ffd4238c2471e02081e3869d9fdce574ec` (ENet 파일 마지막 변경 `286d610e`).
  원본은 http://enet.bespin.org/ · https://github.com/lsalzman/enet 1.3.18.
- 라이선스: MIT (`LICENSE`, 저장소 `THIRD_PARTY_NOTICES.md`).
- 수정: **없음.** 소스는 Genesyra 와 바이트 단위로 같다 — `tests/compatibility` 의 `EnetSourceIdentity` 테스트가
  `third_party/enet.sha256` 과 Genesyra 원본을 비교한다. 와이어 형식 · 재전송 · 순서 · 조각화 규칙이 같다는 근거다.
- 추가 파일: `nexoryta_enet_prefix.h` — 모든 `enet_*` 함수 이름을 `nexoryta_enet_*` 로 바꾸는 강제 include.

`nexoryta_enet_prefix.h` 다시 만들기 (Git Bash, 이 폴더에서):

```bash
macros=$(grep -ohE "#define[[:space:]]+enet_[a-z0-9_]+" *.c include/enet/*.h | awk '{print $2}' | sort -u | tr '\n' ' ')
for n in $(grep -ohE "\benet_[a-z0-9_]+\b" *.c include/enet/*.h | sort -u); do
  case " $macros " in *" $n "*) continue;; esac
  case $n in enet_uint8|enet_uint16|enet_uint32) continue;; esac
  echo "#define $n nexoryta_$n"
done
```
