# NexorytaDependency.cmake — 소비자 프로젝트가 Nexoryta (와 그 의존 Axiontela) 를 연결하는 도구.
# 이 파일과 AxiontelaDependency.cmake 를 소비자 저장소의 같은 폴더 (예: cmake/) 에 복사해 둔다.
# (바이너리 패키지 안: lib/cmake/Nexoryta/consumer/ 에 두 파일과 이 패키지를 만든 잠금 파일이 들어 있다)
#
#   include(cmake/NexorytaDependency.cmake)
#   nexoryta_dependency(
#       MODE     PACKAGE                        # PACKAGE (권장) | SYSTEM | SOURCE
#       LOCKFILE ${CMAKE_SOURCE_DIR}/nexoryta.lock.json
#       SOURCE_DIR ../Nexoryta                  # SOURCE 모드에서만
#       COMPONENTS Enet Session)                # 선택 — 패키지에 있는지 확인한다
#   target_link_libraries(app PRIVATE Nexoryta::Enet Nexoryta::Session)
#
# 모드
#   PACKAGE  잠금 파일의 sdks.Axiontela · sdks.Nexoryta 정확한 버전 · 플랫폼 패키지를 받아 (또는 캐시에서) SHA-256 을
#            확인하고 find_package 한다. 최신 버전을 자동으로 받지 않는다. 버전 변경 = 잠금 파일 수정, 이전 버전 복구 =
#            잠금 파일을 되돌린다 (캐시에 남아 있으면 다시 받지 않는다).
#   SYSTEM   이미 설치된 SDK (CMAKE_PREFIX_PATH · Nexoryta_DIR · Axiontela_DIR) 를 find_package. 잠금 파일이 있으면
#            두 SDK 의 버전을 잠금 파일과 맞춰 본다.
#   SOURCE   로컬 Nexoryta 저장소를 add_subdirectory (SDK 개발 · 디버깅용). Axiontela 는 그 저장소의 설정을 따른다.
#
# 캐시: NEXORYTA_CACHE_DIR (캐시 변수 또는 환경 변수). 기본 Windows %LOCALAPPDATA%/nexoryta/cache,
#       그 밖 $XDG_CACHE_HOME/nexoryta · ~/.cache/nexoryta. 구조: <cache>/Nexoryta/<version>/<platform>/
#       Axiontela 는 AxiontelaDependency.cmake 의 캐시 (AXIONTELA_CACHE_DIR) 를 그대로 쓴다.
#
# 잠금 파일 (format 1) — Nexoryta 패키지는 자신이 빌드된 Axiontela 버전과 함께 잠근다 (manifest.json 의 dependencies):
#   {
#     "format": 1,
#     "sdks": {
#       "Axiontela": { "version": "0.1.0", "packages": { "<platform>": { "url": "...", "sha256": "..." } } },
#       "Nexoryta":  { "version": "0.1.0", "packages": { "<platform>": { "url": "...", "sha256": "..." } } }
#     }
#   }
#   url 은 https:// 또는 file:// (로컬 미러 · 오프라인).

cmake_minimum_required(VERSION 3.28)

include("${CMAKE_CURRENT_LIST_DIR}/AxiontelaDependency.cmake")

function(_nexoryta_dep_cache_dir out)
    if(NEXORYTA_CACHE_DIR)
        set(dir "${NEXORYTA_CACHE_DIR}")
    elseif(DEFINED ENV{NEXORYTA_CACHE_DIR})
        set(dir "$ENV{NEXORYTA_CACHE_DIR}")
    elseif(WIN32 AND DEFINED ENV{LOCALAPPDATA})
        set(dir "$ENV{LOCALAPPDATA}/nexoryta/cache")
    elseif(DEFINED ENV{XDG_CACHE_HOME})
        set(dir "$ENV{XDG_CACHE_HOME}/nexoryta")
    else()
        set(dir "$ENV{HOME}/.cache/nexoryta")
    endif()
    file(TO_CMAKE_PATH "${dir}" dir)
    set(${out} "${dir}" PARENT_SCOPE)
endfunction()

function(_nexoryta_dep_read_lock lockfile platform out_version out_url out_sha out_axiontela)
    file(READ "${lockfile}" json)
    string(JSON format ERROR_VARIABLE err GET "${json}" format)
    if(err OR NOT format EQUAL 1)
        message(FATAL_ERROR "Nexoryta: unsupported lock file format in ${lockfile}")
    endif()
    string(JSON version ERROR_VARIABLE err GET "${json}" sdks Nexoryta version)
    if(err)
        message(FATAL_ERROR "Nexoryta: ${lockfile} has no sdks.Nexoryta entry")
    endif()
    string(JSON axv ERROR_VARIABLE err GET "${json}" sdks Axiontela version)
    if(err)
        message(FATAL_ERROR "Nexoryta: ${lockfile} must also pin sdks.Axiontela (Nexoryta depends on it)")
    endif()
    string(JSON url ERROR_VARIABLE err GET "${json}" sdks Nexoryta packages ${platform} url)
    if(err)
        set(url "")
    endif()
    string(JSON sha ERROR_VARIABLE err GET "${json}" sdks Nexoryta packages ${platform} sha256)
    if(err)
        set(sha "")
    endif()
    set(${out_version} "${version}" PARENT_SCOPE)
    set(${out_url} "${url}" PARENT_SCOPE)
    set(${out_sha} "${sha}" PARENT_SCOPE)
    set(${out_axiontela} "${axv}" PARENT_SCOPE)
endfunction()

function(nexoryta_dependency)
    cmake_parse_arguments(ARG "" "MODE;LOCKFILE;SOURCE_DIR" "COMPONENTS" ${ARGN})
    if(NOT ARG_MODE)
        set(ARG_MODE PACKAGE)
    endif()
    string(TOUPPER "${ARG_MODE}" ARG_MODE)
    if(TARGET Nexoryta::Base)
        return() # 이미 연결됨
    endif()

    if(ARG_MODE STREQUAL "SOURCE")
        if(NOT ARG_SOURCE_DIR OR NOT EXISTS "${ARG_SOURCE_DIR}/CMakeLists.txt")
            message(FATAL_ERROR "Nexoryta SOURCE mode: SOURCE_DIR '${ARG_SOURCE_DIR}' is not a Nexoryta checkout")
        endif()
        set(NEXORYTA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(NEXORYTA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(NEXORYTA_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
        add_subdirectory("${ARG_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/_deps/nexoryta-build")
        message(STATUS "Nexoryta: SOURCE mode (${ARG_SOURCE_DIR})")
        return()
    endif()

    set(version "")
    set(axiontela_version "")
    if(ARG_LOCKFILE AND EXISTS "${ARG_LOCKFILE}")
        _axiontela_dep_platform_id(platform)
        _nexoryta_dep_read_lock("${ARG_LOCKFILE}" "${platform}" version url sha axiontela_version)
    elseif(ARG_MODE STREQUAL "PACKAGE")
        message(FATAL_ERROR "Nexoryta PACKAGE mode needs LOCKFILE (pinned versions + checksums)")
    endif()

    # 1) Axiontela — 같은 잠금 파일의 sdks.Axiontela (NexorytaConfig 가 정확히 같은 버전을 요구한다)
    if(NOT TARGET Axiontela::Base)
        axiontela_dependency(MODE ${ARG_MODE} LOCKFILE "${ARG_LOCKFILE}")
    endif()

    # 2) Nexoryta
    if(ARG_MODE STREQUAL "PACKAGE")
        if(NOT url OR NOT sha)
            message(FATAL_ERROR "Nexoryta: ${ARG_LOCKFILE} has no Nexoryta package for platform '${platform}'")
        endif()
        _nexoryta_dep_cache_dir(cache)
        set(dir "${cache}/Nexoryta/${version}/${platform}")
        get_filename_component(archive_name "${url}" NAME)
        set(archive "${dir}/${archive_name}")
        set(root "${dir}/Nexoryta-${version}-${platform}")
        set(stamp "${dir}/.verified-${sha}")
        if(NOT EXISTS "${stamp}")
            file(MAKE_DIRECTORY "${dir}")
            if(NOT EXISTS "${archive}")
                message(STATUS "Nexoryta: downloading ${url}")
                file(DOWNLOAD "${url}" "${archive}.part" EXPECTED_HASH SHA256=${sha} STATUS st TLS_VERIFY ON)
                list(GET st 0 code)
                if(NOT code EQUAL 0)
                    file(REMOVE "${archive}.part")
                    message(FATAL_ERROR "Nexoryta: download failed: ${st}")
                endif()
                file(RENAME "${archive}.part" "${archive}")
            endif()
            file(SHA256 "${archive}" actual)
            if(NOT actual STREQUAL sha)
                file(REMOVE "${archive}")
                message(FATAL_ERROR "Nexoryta: checksum mismatch for ${archive} (expected ${sha}, got ${actual})")
            endif()
            file(REMOVE_RECURSE "${root}")
            file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${dir}")
            if(NOT EXISTS "${root}/lib/cmake/Nexoryta/NexorytaConfig.cmake")
                message(FATAL_ERROR "Nexoryta: ${archive} is not a Nexoryta package for ${platform}")
            endif()
            file(TOUCH "${stamp}")
        endif()
        set(Nexoryta_DIR "${root}/lib/cmake/Nexoryta" CACHE PATH "Nexoryta package (PACKAGE mode)" FORCE)
    endif()

    if(version)
        find_package(Nexoryta ${version} EXACT CONFIG REQUIRED COMPONENTS ${ARG_COMPONENTS})
    else()
        find_package(Nexoryta CONFIG REQUIRED COMPONENTS ${ARG_COMPONENTS})
    endif()
    if(axiontela_version AND NOT Nexoryta_AXIONTELA_VERSION STREQUAL axiontela_version)
        message(FATAL_ERROR "Nexoryta ${Nexoryta_VERSION} was built with Axiontela ${Nexoryta_AXIONTELA_VERSION}, "
                            "but the lock file pins Axiontela ${axiontela_version}")
    endif()
    message(STATUS "Nexoryta: ${ARG_MODE} mode, version ${Nexoryta_VERSION} (Axiontela ${Nexoryta_AXIONTELA_VERSION})")
endfunction()
