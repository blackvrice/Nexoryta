# check_module_deps.cmake 가 위반을 실제로 잡는지 시험한다: 임시 저장소 복제본에 금지된 include 를 하나씩 넣고 실패를 기대한다.
#   cmake -DNEXORYTA_ROOT=<저장소> -P tools/check_module_deps_selftest.cmake
cmake_minimum_required(VERSION 3.28)
if(NOT NEXORYTA_ROOT)
    set(NEXORYTA_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
endif()
get_filename_component(NEXORYTA_ROOT "${NEXORYTA_ROOT}" ABSOLUTE) # file(RELATIVE_PATH) 는 절대 경로가 필요하다
if(DEFINED ENV{TEMP})
    set(tmp_base "$ENV{TEMP}")
else()
    set(tmp_base "/tmp")
endif()
string(RANDOM LENGTH 8 suffix)
set(work "${tmp_base}/nexoryta-depcheck-${suffix}")

function(expect_violation name file content)
    file(REMOVE_RECURSE "${work}")
    file(MAKE_DIRECTORY "${work}/cmake" "${work}/tools")
    file(COPY "${NEXORYTA_ROOT}/cmake/NexorytaModuleGraph.cmake" DESTINATION "${work}/cmake")
    file(COPY "${NEXORYTA_ROOT}/include" DESTINATION "${work}")
    file(COPY "${NEXORYTA_ROOT}/src" DESTINATION "${work}")
    file(WRITE "${work}/${file}" "${content}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -DNEXORYTA_ROOT=${work} -P "${NEXORYTA_ROOT}/tools/check_module_deps.cmake"
        RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
    if(rc EQUAL 0)
        file(REMOVE_RECURSE "${work}")
        message(FATAL_ERROR "selftest '${name}': violation was not detected")
    endif()
    message(STATUS "selftest '${name}': detected")
endfunction()

expect_violation(upward "include/nexoryta/base/Bad.hpp" "#include <nexoryta/transport/Transport.hpp>
")
expect_violation(sideways "src/udp/Bad.cpp" "#include <nexoryta/enet/EnetTransport.hpp>
")
expect_violation(axiontela "src/address/Bad.cpp" "#include <axiontela/task/JobSystem.hpp>
")
expect_violation(serivexa "src/udp/Bad.cpp" "#include <serivexa/json/Json.hpp>
")
expect_violation(os-header "include/nexoryta/socket/Bad.hpp" "#include <winsock2.h>
")
expect_violation(posix-header "include/nexoryta/udp/Bad.hpp" "#include <sys/socket.h>
")
expect_violation(third-party "include/nexoryta/enet/Bad.hpp" "#include <enet/enet.h>
")
expect_violation(genesyra "src/transport/Bad.cpp" "#include \"network/transport/Transport.hpp\"
")
expect_violation(unknown-dir "include/nexoryta/unknown_mod/X.hpp" "#pragma once
")
file(REMOVE_RECURSE "${work}")
message(STATUS "module dependency checker selftest OK")
