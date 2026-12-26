cmake_minimum_required(VERSION 3.28)
project(Nexoryta VERSION 0.6.0 DESCRIPTION "Cross-platform C++23 network SDK" LANGUAGES C CXX)

# Nexoryta — 독립 C++23 네트워크 SDK (Axiontela 기반, Serivexa 선택). docs/ARCHITECTURE.md
# 모듈 그래프: cmake/NexorytaModuleGraph.cmake (단일 진실원)

set(NEXORYTA_IS_TOP_LEVEL ${PROJECT_IS_TOP_LEVEL})

option(NEXORYTA_BUILD_TESTS "Build Nexoryta tests" ${NEXORYTA_IS_TOP_LEVEL})
option(NEXORYTA_BUILD_EXAMPLES "Build Nexoryta examples" ${NEXORYTA_IS_TOP_LEVEL})
option(NEXORYTA_BUILD_BENCHMARKS "Build Nexoryta benchmarks" ${NEXORYTA_IS_TOP_LEVEL})
option(NEXORYTA_INSTALL "Generate Nexoryta install rules" ON)
option(NEXORYTA_WARNINGS_AS_ERRORS "Treat warnings as errors" OFF)
option(NEXORYTA_ENABLE_SANITIZERS "Build with ASan + UBSan (GCC/Clang) or ASan (MSVC)" OFF)
option(NEXORYTA_ENABLE_TSAN "Build with ThreadSanitizer (GCC/Clang only)" OFF)
# Sandbox (Genesyra) 원본 네트워크 소스 — 있으면 Oracle · 상호운용 테스트를 만든다 (tools/fetch_genesyra.cmake 가 고정 커밋을 푼다)
set(NEXORYTA_GENESYRA_DIR "" CACHE PATH "Genesyra (Sandbox) source tree for oracle/interop tests (optional, tests only)")

# 정적 라이브러리가 기본이다. BUILD_SHARED_LIBS=ON 이면 모듈마다 동적 라이브러리 (Axiontela · Serivexa 와 같은 규칙):
# Windows 는 WINDOWS_EXPORT_ALL_SYMBOLS — 공개 헤더에 내보내야 하는 전역 데이터를 두지 않는다.
# 동적 라이브러리 바이너리 패키지는 [계획] v0.8 — tools/package.cmake 는 정적만 만든다.
if(BUILD_SHARED_LIBS)
    set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    if(NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
        set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
    endif()
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(cmake/NexorytaModuleGraph.cmake)
include(cmake/NexorytaCompilerSettings.cmake)
include(cmake/NexorytaModules.cmake)

# --- Axiontela (필수) ----------------------------------------------------------
# PACKAGE (기본): nexoryta.lock.json 의 정확한 버전 · SHA-256 으로 바이너리 패키지를 받는다 (최신을 자동으로 받지 않는다).
# SYSTEM: 설치된 패키지 (CMAKE_PREFIX_PATH). SOURCE: 로컬 체크아웃 add_subdirectory (SDK 개발 전용).
set(NEXORYTA_AXIONTELA_MODE "PACKAGE" CACHE STRING "How to obtain Axiontela (PACKAGE | SYSTEM | SOURCE)")
set_property(CACHE NEXORYTA_AXIONTELA_MODE PROPERTY STRINGS PACKAGE SYSTEM SOURCE)
set(_nexoryta_axiontela_default "${PROJECT_SOURCE_DIR}/../Axiontela")
if(NOT EXISTS "${_nexoryta_axiontela_default}/CMakeLists.txt" AND EXISTS "${PROJECT_SOURCE_DIR}/../CoreSDK/CMakeLists.txt")
    set(_nexoryta_axiontela_default "${PROJECT_SOURCE_DIR}/../CoreSDK")
endif()
set(NEXORYTA_AXIONTELA_SOURCE_DIR "${_nexoryta_axiontela_default}" CACHE PATH "Axiontela checkout (SOURCE mode)")
set(NEXORYTA_LOCKFILE "${PROJECT_SOURCE_DIR}/nexoryta.lock.json")
include(cmake/AxiontelaDependency.cmake)
axiontela_dependency(
    MODE ${NEXORYTA_AXIONTELA_MODE}
    LOCKFILE "${NEXORYTA_LOCKFILE}"
    SOURCE_DIR "${NEXORYTA_AXIONTELA_SOURCE_DIR}"
    COMPONENTS ${NEXORYTA_AXIONTELA_COMPONENTS})
file(READ "${NEXORYTA_LOCKFILE}" _nexoryta_lock)
string(JSON NEXORYTA_AXIONTELA_VERSION GET "${_nexoryta_lock}" sdks Axiontela version)
string(JSON NEXORYTA_SERIVEXA_VERSION GET "${_nexoryta_lock}" sdks Serivexa version)
# 실제로 연결된 Axiontela 버전 (axiontela_dependency 는 함수라 Axiontela_VERSION 이 여기까지 오지 않는다)
if(NEXORYTA_AXIONTELA_MODE STREQUAL "SOURCE")
    file(STRINGS "${NEXORYTA_AXIONTELA_SOURCE_DIR}/CMakeLists.txt" _ax_project REGEX "^project\\(Axiontela VERSION")
    string(REGEX MATCH "VERSION ([0-9.]+)" _ax_match "${_ax_project}")
    set(Axiontela_VERSION "${CMAKE_MATCH_1}")
else()
    set(PACKAGE_FIND_VERSION "${NEXORYTA_AXIONTELA_VERSION}")
    include("${Axiontela_DIR}/AxiontelaConfigVersion.cmake")
    set(Axiontela_VERSION "${PACKAGE_VERSION}")
endif()
string(REGEX REPLACE "^([0-9]+\\.[0-9]+).*$" "\\1" _nexoryta_ax_got_abi "${Axiontela_VERSION}")
string(REGEX REPLACE "^([0-9]+\\.[0-9]+).*$" "\\1" _nexoryta_ax_req_abi "${NEXORYTA_AXIONTELA_VERSION}")
if(NOT _nexoryta_ax_got_abi STREQUAL _nexoryta_ax_req_abi)
    message(FATAL_ERROR "Nexoryta: Axiontela ${Axiontela_VERSION} (ABI ${_nexoryta_ax_got_abi}) found, lock file requires ABI ${_nexoryta_ax_req_abi}")
endif()

# --- Serivexa (선택) -----------------------------------------------------------
# v0.2.0 에는 Serivexa 를 쓰는 모듈이 없다 (cmake/NexorytaModuleGraph.cmake). 잠금 파일에 버전 · SHA-256 을 고정해 두고,
# NEXORYTA_WITH_SERIVEXA=ON 이면 같은 잠금 파일로 패키지를 받아 연결 가능 여부를 확인한다 (상위 Codec 모듈 준비 — v0.6).
option(NEXORYTA_WITH_SERIVEXA "Resolve the optional Serivexa SDK from the lock file (no v0.2 module uses it yet)" OFF)
if(NEXORYTA_WITH_SERIVEXA)
    include(cmake/SerivexaDependency.cmake)
    serivexa_dependency(MODE PACKAGE LOCKFILE "${NEXORYTA_LOCKFILE}" COMPONENTS Binary Json)
endif()

# --- 버전 헤더 (설치된다) -------------------------------------------------
set(NEXORYTA_GENERATED_INCLUDE_DIR "${PROJECT_BINARY_DIR}/generated/include")
if(NOT DEFINED NEXORYTA_GIT_COMMIT)
    find_package(Git QUIET)
    set(NEXORYTA_GIT_COMMIT "unknown")
    if(GIT_FOUND AND EXISTS "${PROJECT_SOURCE_DIR}/.git")
        execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            OUTPUT_VARIABLE NEXORYTA_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(NOT NEXORYTA_GIT_COMMIT)
            set(NEXORYTA_GIT_COMMIT "unknown")
        endif()
    endif()
endif()
configure_file(cmake/Version.hpp.in "${NEXORYTA_GENERATED_INCLUDE_DIR}/nexoryta/base/Version.hpp" @ONLY)

# --- 모듈 ------------------------------------------------------------------
nexoryta_resolve_enabled_modules()
foreach(module IN LISTS NEXORYTA_MODULES)
    if(module IN_LIST NEXORYTA_ENABLED_MODULES)
        nexoryta_add_module(${module})
    endif()
endforeach()
target_include_directories(NexorytaBase PUBLIC "$<BUILD_INTERFACE:${NEXORYTA_GENERATED_INCLUDE_DIR}>")

# Enet 모듈: Genesyra 와 같은 ENet 1.3.18 (MIT) 을 라이브러리 안에 넣는다. 심볼은 nexoryta_enet_ 접두사로 바꿔
# (third_party/enet/nexoryta_enet_prefix.h) Genesyra 처럼 자기 ENet 을 링크한 프로그램과 한 프로세스에 섞여도 충돌하지 않는다.
if(TARGET NexorytaEnet)
    file(GLOB _nexoryta_enet_c CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/third_party/enet/*.c")
    target_sources(NexorytaEnet PRIVATE ${_nexoryta_enet_c})
    target_include_directories(NexorytaEnet PRIVATE "${PROJECT_SOURCE_DIR}/third_party/enet/include")
    set(_nexoryta_enet_prefix "${PROJECT_SOURCE_DIR}/third_party/enet/nexoryta_enet_prefix.h")
    if(MSVC)
        target_compile_options(NexorytaEnet PRIVATE "/FI${_nexoryta_enet_prefix}")
        set_source_files_properties(${_nexoryta_enet_c} PROPERTIES COMPILE_OPTIONS "/W0")
    else()
        target_compile_options(NexorytaEnet PRIVATE "SHELL:-include ${_nexoryta_enet_prefix}")
        set(_nexoryta_enet_options -w)
        if(NEXORYTA_ENABLE_SANITIZERS)
            # ENet 은 필드 오프셋을 & ((T *) 0) -> field 로 구한다 (UBSan null). 원본을 고치지 않으므로 UBSan 만 끈다 — ASan 은 그대로
            list(APPEND _nexoryta_enet_options -fno-sanitize=undefined)
        endif()
        set_source_files_properties(${_nexoryta_enet_c} PROPERTIES COMPILE_OPTIONS "${_nexoryta_enet_options}")
        target_compile_definitions(NexorytaEnet PRIVATE HAS_SOCKLEN_T=1)
    endif()
endif()

# Nexoryta::Core — 켜진 모든 모듈
add_library(NexorytaCore INTERFACE)
add_library(Nexoryta::Core ALIAS NexorytaCore)
set_target_properties(NexorytaCore PROPERTIES EXPORT_NAME Core)
foreach(module IN LISTS NEXORYTA_ENABLED_MODULES)
    target_link_libraries(NexorytaCore INTERFACE Nexoryta${module})
endforeach()

message(STATUS "Nexoryta ${PROJECT_VERSION}: modules = ${NEXORYTA_ENABLED_MODULES}, Axiontela ${Axiontela_VERSION} (${NEXORYTA_AXIONTELA_MODE})")

# --- 테스트 · 예제 · 벤치마크 --------------------------------------------
if(NEXORYTA_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
if(NEXORYTA_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
if(NEXORYTA_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()

# --- 설치 · 패키지 --------------------------------------------------------
if(NEXORYTA_INSTALL)
    include(cmake/NexorytaInstall.cmake)
endif()
