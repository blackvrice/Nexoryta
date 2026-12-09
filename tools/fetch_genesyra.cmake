# Genesyra (Sandbox) 의 고정 커밋에서 오라클 · 상호운용 테스트에 필요한 파일만 꺼낸다.
#
#   cmake [-DGENESYRA_REPO=<Sandbox git 체크아웃 또는 URL>] [-DOUT=<폴더>] -P tools/fetch_genesyra.cmake
#   (GENESYRA_REPO 가 없으면 nexoryta.lock.json 의 references.Genesyra.repository)
#
# 커밋은 nexoryta.lock.json 의 references.Genesyra.commit 이다 — 작업 트리의 현재 상태가 아니라 그 커밋의 내용을
# git archive 로 꺼내므로 체크아웃이 다른 브랜치 · 수정 중이어도 결과는 같다. 꺼낸 폴더를 NEXORYTA_GENESYRA_DIR 로 준다:
#
#   cmake --preset windows-msvc -DNEXORYTA_GENESYRA_DIR=<OUT>
#
# 꺼내는 것: network/transport (옛 전송 계층), foundation/types · foundation/assert (Axiontela 로 넘기는 얇은 헤더),
# external/enet (Genesyra 가 링크하는 ENet 1.3.18 — 접두사 없는 이름).
cmake_minimum_required(VERSION 3.25)

set(_root "${CMAKE_CURRENT_LIST_DIR}/..")
if(NOT OUT)
    set(OUT "${_root}/build/genesyra-oracle")
endif()

file(READ "${_root}/nexoryta.lock.json" _lock)
string(JSON _commit GET "${_lock}" references Genesyra commit)
if(NOT GENESYRA_REPO)
    string(JSON GENESYRA_REPO GET "${_lock}" references Genesyra repository)
endif()
string(LENGTH "${_commit}" _len)
if(NOT _commit MATCHES "^[0-9a-f]+$" OR NOT _len EQUAL 40)
    message(FATAL_ERROR "nexoryta.lock.json references.Genesyra.commit is not a full SHA-1: ${_commit}")
endif()

find_package(Git REQUIRED)
set(_paths network/transport foundation/types foundation/assert external/enet)

set(_repo "${GENESYRA_REPO}")
if(NOT IS_DIRECTORY "${_repo}")
    # URL — 얕은 bare 복제 후 꺼낸다
    set(_repo "${OUT}.git")
    if(NOT IS_DIRECTORY "${_repo}")
        execute_process(COMMAND "${GIT_EXECUTABLE}" init --bare "${_repo}" COMMAND_ERROR_IS_FATAL ANY)
    endif()
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${_repo}" fetch --depth 1 "${GENESYRA_REPO}" "${_commit}"
                    COMMAND_ERROR_IS_FATAL ANY)
endif()

execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${_repo}" cat-file -t "${_commit}"
                OUTPUT_VARIABLE _type OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0 OR NOT _type STREQUAL "commit")
    message(FATAL_ERROR "commit ${_commit} not found in ${_repo} (git fetch first)")
endif()

file(REMOVE_RECURSE "${OUT}")
file(MAKE_DIRECTORY "${OUT}")
set(_tar "${OUT}/../genesyra-${_commit}.tar")
execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${_repo}" archive --format=tar -o "${_tar}" "${_commit}" ${_paths}
                COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar xf "${_tar}" WORKING_DIRECTORY "${OUT}" COMMAND_ERROR_IS_FATAL ANY)
file(REMOVE "${_tar}")
file(WRITE "${OUT}/GENESYRA_COMMIT" "${_commit}\n")

foreach(_must network/transport/Transport.hpp network/transport/EnetTransport.cpp external/enet/include/enet/enet.h)
    if(NOT EXISTS "${OUT}/${_must}")
        message(FATAL_ERROR "extracted tree is missing ${_must}")
    endif()
endforeach()
message(STATUS "Genesyra ${_commit} extracted to ${OUT}")
