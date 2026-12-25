# 테스트. 모듈별 단위 테스트 실행 파일 NexorytaTests<Module> 은 그 모듈 (과 의존) 만 링크한다 — 모듈 독립 사용 검증.
# 새 테스트는 tests/<종류>/test_<주제>.cpp 를 만들고 아래 표에 넣는다.
# 라벨: unit · integration (실제 소켓 · localhost) · security · fuzz · compatibility · lint

set(NEXORYTA_TESTS_Base        unit/test_base.cpp)
set(NEXORYTA_TESTS_Address     unit/test_address.cpp)
set(NEXORYTA_TESTS_Socket      unit/test_socket.cpp)
set(NEXORYTA_TESTS_Buffer      unit/test_buffer.cpp)
set(NEXORYTA_TESTS_Udp         unit/test_udp.cpp)
set(NEXORYTA_TESTS_Tcp         unit/test_tcp.cpp)
set(NEXORYTA_TESTS_Tls         unit/test_tls.cpp)
set(NEXORYTA_TESTS_Dns         unit/test_dns.cpp)
set(NEXORYTA_TESTS_Framing     unit/test_framing.cpp)
set(NEXORYTA_TESTS_Http        unit/test_http.cpp)
set(NEXORYTA_TESTS_WebSocket   unit/test_websocket.cpp)
set(NEXORYTA_TESTS_Rpc         unit/test_rpc.cpp)
set(NEXORYTA_TESTS_EventLoop   unit/test_eventloop.cpp)
set(NEXORYTA_TESTS_Async       unit/test_async.cpp)
set(NEXORYTA_TESTS_Packet      unit/test_packet.cpp)
set(NEXORYTA_TESTS_Diagnostics unit/test_diagnostics.cpp)
set(NEXORYTA_TESTS_Transport   unit/test_transport.cpp)
set(NEXORYTA_TESTS_Simulation  unit/test_simulation.cpp)
set(NEXORYTA_TESTS_Enet        unit/test_enet.cpp)
set(NEXORYTA_TESTS_Session     unit/test_session.cpp)

add_library(nexoryta_doctest_main STATIC main.cpp)
target_include_directories(nexoryta_doctest_main SYSTEM PUBLIC third_party)
target_compile_definitions(nexoryta_doctest_main PUBLIC DOCTEST_CONFIG_USE_STD_HEADERS)
target_compile_features(nexoryta_doctest_main PUBLIC cxx_std_23)
target_compile_options(nexoryta_doctest_main PUBLIC "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
target_link_libraries(nexoryta_doctest_main PUBLIC nexoryta_sanitizers)

function(nexoryta_add_test_exe exe)
    cmake_parse_arguments(ARG "" "" "SOURCES;LIBS" ${ARGN})
    add_executable(${exe} ${ARG_SOURCES})
    target_link_libraries(${exe} PRIVATE ${ARG_LIBS} nexoryta_doctest_main nexoryta_warnings)
    target_include_directories(${exe} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    set_target_properties(${exe} PROPERTIES FOLDER "Nexoryta/Tests")
endfunction()

foreach(module IN LISTS NEXORYTA_ENABLED_MODULES)
    if(NOT NEXORYTA_TESTS_${module})
        message(FATAL_ERROR "Nexoryta: module ${module} has no unit tests (tests/CMakeLists.txt)")
    endif()
    nexoryta_add_test_exe(NexorytaTests${module} SOURCES ${NEXORYTA_TESTS_${module}} LIBS Nexoryta::${module})
    add_test(NAME ${module} COMMAND NexorytaTests${module} --no-intro=true)
    set_tests_properties(${module} PROPERTIES LABELS "unit;${module}")
endforeach()

# 여러 모듈을 함께 쓰는 테스트 (통합 · 보안 · 퍼즈 · 호환성) — 모든 모듈이 켜져 있을 때만
set(_all_modules Base Address Socket Buffer Udp Packet Diagnostics Transport Simulation Enet Session)
set(_have_all TRUE)
foreach(_m IN LISTS _all_modules)
    if(NOT TARGET Nexoryta${_m})
        set(_have_all FALSE)
    endif()
endforeach()

if(_have_all)
    # 실제 localhost 소켓을 쓴다 — 방화벽 · 샌드박스가 막으면 실패한다 (docs/DEVELOPMENT_LOG.md)
    nexoryta_add_test_exe(NexorytaTestsIntegration
        SOURCES integration/test_udp_echo.cpp integration/test_enet_session.cpp integration/test_simulation_matrix.cpp
        LIBS Nexoryta::Udp Nexoryta::Packet Nexoryta::Diagnostics Nexoryta::Enet Nexoryta::Session Nexoryta::Simulation)
    add_test(NAME Integration COMMAND NexorytaTestsIntegration --no-intro=true)
    set_tests_properties(Integration PROPERTIES LABELS "integration" TIMEOUT 300)

    nexoryta_add_test_exe(NexorytaTestsSecurity
        SOURCES security/test_malformed_input.cpp
        LIBS Nexoryta::Address Nexoryta::Packet Nexoryta::Session Nexoryta::Simulation Axiontela::Random)
    add_test(NAME Security COMMAND NexorytaTestsSecurity --no-intro=true)
    set_tests_properties(Security PROPERTIES LABELS "security")

    add_executable(NexorytaFuzzSmoke fuzz/fuzz_smoke.cpp)
    target_link_libraries(NexorytaFuzzSmoke PRIVATE Nexoryta::Address Nexoryta::Packet Nexoryta::Simulation
        Axiontela::Random nexoryta_warnings nexoryta_sanitizers)
    set_target_properties(NexorytaFuzzSmoke PROPERTIES FOLDER "Nexoryta/Tests")
    add_test(NAME FuzzSmoke COMMAND NexorytaFuzzSmoke 20000 1)
    set_tests_properties(FuzzSmoke PROPERTIES LABELS "fuzz")

    nexoryta_add_test_exe(NexorytaTestsCompatibility
        SOURCES compatibility/test_wire_golden.cpp
        LIBS Nexoryta::Packet Nexoryta::Transport Nexoryta::Enet)
    add_test(NAME Compatibility COMMAND NexorytaTestsCompatibility --no-intro=true)
    set_tests_properties(Compatibility PROPERTIES LABELS "compatibility")

    # 들여온 ENet 이 그대로인지 (+ Genesyra 트리가 있으면 그것과 바이트 단위로 같은지)
    add_test(NAME EnetSourceIdentity
        COMMAND ${CMAKE_COMMAND} -DNEXORYTA_ROOT=${PROJECT_SOURCE_DIR} "-DGENESYRA_DIR=${NEXORYTA_GENESYRA_DIR}"
                -P ${PROJECT_SOURCE_DIR}/tools/check_enet_identity.cmake)
    set_tests_properties(EnetSourceIdentity PROPERTIES LABELS "compatibility")

    # Genesyra 고정 커밋의 실제 코드와 견주는 오라클 (tools/fetch_genesyra.cmake 결과가 있을 때만)
    if(NEXORYTA_GENESYRA_DIR)
        set(_g "${NEXORYTA_GENESYRA_DIR}")
        if(NOT EXISTS "${_g}/network/transport/Transport.hpp" OR NOT EXISTS "${_g}/GENESYRA_COMMIT")
            message(FATAL_ERROR "NEXORYTA_GENESYRA_DIR=${_g} is not a tools/fetch_genesyra.cmake output")
        endif()
        file(READ "${_g}/GENESYRA_COMMIT" _gcommit)
        string(STRIP "${_gcommit}" _gcommit)
        file(READ "${PROJECT_SOURCE_DIR}/nexoryta.lock.json" _lock)
        string(JSON _want GET "${_lock}" references Genesyra commit)
        if(NOT _gcommit STREQUAL _want)
            message(FATAL_ERROR "Genesyra tree is ${_gcommit}, lock file pins ${_want} — run tools/fetch_genesyra.cmake again")
        endif()

        # 옛 ENet (접두사 없는 이름 — Nexoryta 의 nexoryta_enet_* 와 한 프로세스에 공존한다)
        file(GLOB _genet "${_g}/external/enet/*.c")
        add_library(nexoryta_genesyra_oracle STATIC ${_genet}
            "${_g}/network/transport/Transport.cpp" "${_g}/network/transport/LoopbackTransport.cpp"
            "${_g}/network/transport/SimulatedTransport.cpp" "${_g}/network/transport/EnetTransport.cpp")
        target_include_directories(nexoryta_genesyra_oracle SYSTEM PUBLIC "${_g}" "${_g}/external/enet/include")
        target_compile_features(nexoryta_genesyra_oracle PUBLIC cxx_std_23)
        target_compile_options(nexoryta_genesyra_oracle PRIVATE
            "$<$<CXX_COMPILER_ID:MSVC>:/utf-8;/W0>" "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w>")
        target_link_libraries(nexoryta_genesyra_oracle PUBLIC Axiontela::Base Axiontela::Diagnostics nexoryta_sanitizers)
        if(WIN32)
            target_link_libraries(nexoryta_genesyra_oracle PUBLIC ws2_32 winmm)
        elseif(NOT MSVC)
            target_compile_definitions(nexoryta_genesyra_oracle PRIVATE HAS_SOCKLEN_T=1)
        endif()
        set_target_properties(nexoryta_genesyra_oracle PROPERTIES FOLDER "Nexoryta/Tests")

        nexoryta_add_test_exe(NexorytaTestsGenesyraOracle
            SOURCES compatibility/test_genesyra_oracle.cpp
            LIBS nexoryta_genesyra_oracle Nexoryta::Enet Nexoryta::Simulation)
        add_test(NAME GenesyraOracle COMMAND NexorytaTestsGenesyraOracle --no-intro=true)
        set_tests_properties(GenesyraOracle PROPERTIES LABELS "compatibility;integration" TIMEOUT 300)
        message(STATUS "Nexoryta: Genesyra oracle tests enabled (${_gcommit})")
    endif()
endif()

# 모듈 의존 검사 (include 방향 · 전송 계층의 Serivexa 금지 · 공개 헤더의 OS 헤더) — cmake/NexorytaModuleGraph.cmake 와 비교
add_test(NAME ModuleDependencies
    COMMAND ${CMAKE_COMMAND} -DNEXORYTA_ROOT=${PROJECT_SOURCE_DIR} -P ${PROJECT_SOURCE_DIR}/tools/check_module_deps.cmake)
set_tests_properties(ModuleDependencies PROPERTIES LABELS "lint")
add_test(NAME ModuleDependenciesSelftest
    COMMAND ${CMAKE_COMMAND} -DNEXORYTA_ROOT=${PROJECT_SOURCE_DIR} -P ${PROJECT_SOURCE_DIR}/tools/check_module_deps_selftest.cmake)
set_tests_properties(ModuleDependenciesSelftest PROPERTIES LABELS "lint")

# 실제 localhost 소켓을 쓰는 테스트는 동시에 돌리지 않는다. 일부 호스트 (이 개발 기계 — docs/DEVELOPMENT_LOG.md) 의 패킷
# 필터가 부하 중 loopback 패킷 (새 흐름의 첫 데이터그램, TCP FIN) 을 버린다 — 순수 Python 소켓으로도 재현된다
set(NEXORYTA_LOCALHOST_TESTS Socket Udp Tcp EventLoop Async Enet Integration GenesyraOracle)
foreach(_t IN LISTS NEXORYTA_LOCALHOST_TESTS)
    if(TEST ${_t})
        set_tests_properties(${_t} PROPERTIES RESOURCE_LOCK localhost_network)
    endif()
endforeach()
