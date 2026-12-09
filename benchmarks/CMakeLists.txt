# 기본 성능 측정 (프레임워크 없음 — 결과를 표준 출력에 한 줄씩). docs/PERFORMANCE.md 에 측정값과 환경을 적는다.
add_executable(nexoryta_bench bench_main.cpp)
target_link_libraries(nexoryta_bench PRIVATE Nexoryta::Core nexoryta_warnings)
set_target_properties(nexoryta_bench PROPERTIES FOLDER "Nexoryta/Benchmarks")
