# 설치된 (또는 압축을 푼) Nexoryta 바이너리 패키지만으로 빌드되는 외부 소비자 프로젝트. Nexoryta 소스 트리를 참조하지 않는다.
#
#   FIND_PACKAGE 모드: cmake -S tests/consumer -B <build> "-DCMAKE_PREFIX_PATH=<Nexoryta 패키지>;<Axiontela 패키지>"
#   LOCKFILE 모드:     cmake -S tests/consumer -B <build> -DNEXORYTA_CONSUMER_MODE=LOCKFILE
#                          -DNEXORYTA_DEPENDENCY_SCRIPT=<.../NexorytaDependency.cmake> -DNEXORYTA_CONSUMER_LOCKFILE=<lock.json>
# tools/test_consumer.cmake 가 두 모드를 모두 돌린다.
cmake_minimum_required(VERSION 3.28)
project(NexorytaConsumer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
    add_compile_options(/utf-8)
endif()

set(NEXORYTA_CONSUMER_MODE "FIND_PACKAGE" CACHE STRING "FIND_PACKAGE | LOCKFILE")
set(NEXORYTA_CONSUMER_VERSION "0.2" CACHE STRING "Requested Nexoryta version for FIND_PACKAGE")
if(NEXORYTA_CONSUMER_MODE STREQUAL "LOCKFILE")
    include("${NEXORYTA_DEPENDENCY_SCRIPT}")
    nexoryta_dependency(MODE PACKAGE LOCKFILE "${NEXORYTA_CONSUMER_LOCKFILE}" COMPONENTS Address Udp Tcp Framing EventLoop Simulation)
else()
    find_package(Nexoryta ${NEXORYTA_CONSUMER_VERSION} CONFIG REQUIRED COMPONENTS Address Udp Tcp Framing EventLoop Simulation)
endif()

# 필요한 모듈만: Address (Base 와 Axiontela 는 자동으로 따라온다)
add_executable(consumer_address address_only.cpp)
target_link_libraries(consumer_address PRIVATE Nexoryta::Address)

# 전체 (Nexoryta::Core = 모든 모듈)
add_executable(consumer_core core.cpp)
target_link_libraries(consumer_core PRIVATE Nexoryta::Core)

enable_testing()
add_test(NAME consumer_address COMMAND consumer_address)
add_test(NAME consumer_core COMMAND consumer_core)
