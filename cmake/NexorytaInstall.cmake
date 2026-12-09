# 설치 · export. 빌드 트리와 설치 트리가 같은 타깃 이름 (Nexoryta::<Module>, Nexoryta::Core) 을 쓴다.

set(NEXORYTA_CMAKE_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/Nexoryta")

get_property(_nexoryta_targets GLOBAL PROPERTY NEXORYTA_BUILT_TARGETS)
install(TARGETS ${_nexoryta_targets} NexorytaCore
    EXPORT NexorytaTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT Development
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT Development
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Development
    INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")

foreach(_module IN LISTS NEXORYTA_ENABLED_MODULES)
    nexoryta_module_dir(${_module} _dir)
    install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/nexoryta/${_dir}"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/nexoryta" COMPONENT Development
        FILES_MATCHING PATTERN "*.hpp")
endforeach()
install(FILES "${NEXORYTA_GENERATED_INCLUDE_DIR}/nexoryta/base/Version.hpp"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/nexoryta/base" COMPONENT Development)

if(MSVC)
    install(DIRECTORY "${PROJECT_BINARY_DIR}/pdb/$<CONFIG>/"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT Symbols
        FILES_MATCHING PATTERN "*.pdb")
endif()

install(EXPORT NexorytaTargets
    NAMESPACE Nexoryta::
    DESTINATION "${NEXORYTA_CMAKE_INSTALL_DIR}"
    COMPONENT Development)

set(NEXORYTA_INSTALLED_MODULES ${NEXORYTA_ENABLED_MODULES})
list(JOIN NEXORYTA_AXIONTELA_COMPONENTS " " NEXORYTA_AXIONTELA_COMPONENTS_STR)
configure_package_config_file(cmake/NexorytaConfig.cmake.in
    "${PROJECT_BINARY_DIR}/NexorytaConfig.cmake"
    INSTALL_DESTINATION "${NEXORYTA_CMAKE_INSTALL_DIR}")
# 0.x: MINOR 가 같아야 호환
write_basic_package_version_file("${PROJECT_BINARY_DIR}/NexorytaConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMinorVersion)
install(FILES
    "${PROJECT_BINARY_DIR}/NexorytaConfig.cmake"
    "${PROJECT_BINARY_DIR}/NexorytaConfigVersion.cmake"
    DESTINATION "${NEXORYTA_CMAKE_INSTALL_DIR}"
    COMPONENT Development)

install(FILES LICENSE THIRD_PARTY_NOTICES.md DESTINATION "." COMPONENT Development)
install(FILES docs/API.md docs/QUICKSTART.md docs/PROTOCOL_SPECIFICATION.md docs/COMPATIBILITY.md DESTINATION "docs" COMPONENT Development)
# 소비자가 PACKAGE 모드로 Nexoryta (+ Axiontela) 를 받는 도구 · 이 패키지를 만든 잠금 파일 (Axiontela · Serivexa 고정)
install(FILES packaging/consumer/NexorytaDependency.cmake cmake/AxiontelaDependency.cmake nexoryta.lock.json
    DESTINATION "${NEXORYTA_CMAKE_INSTALL_DIR}/consumer" COMPONENT Development)

include(cmake/NexorytaPlatformId.cmake)
nexoryta_platform_id(_nexoryta_platform)
string(REGEX MATCH "^[a-z]+" _nexoryta_os "${_nexoryta_platform}")
string(REGEX REPLACE "^[a-z]+-([a-z0-9_]+)-.*$" "\\1" _nexoryta_arch "${_nexoryta_platform}")
if(MSVC)
    set(_nexoryta_is_msvc 1)
else()
    set(_nexoryta_is_msvc "")
endif()
file(WRITE "${PROJECT_BINARY_DIR}/CMakeFiles/nexoryta-package-info.txt"
"VERSION=${PROJECT_VERSION}
PLATFORM=${_nexoryta_platform}
OS=${_nexoryta_os}
ARCH=${_nexoryta_arch}
COMPILER_ID=${CMAKE_CXX_COMPILER_ID}
COMPILER_VERSION=${CMAKE_CXX_COMPILER_VERSION}
ABI_TAG=${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
GIT_COMMIT=${NEXORYTA_GIT_COMMIT}
MODULES=${NEXORYTA_ENABLED_MODULES}
MSVC=${_nexoryta_is_msvc}
AXIONTELA_VERSION=${NEXORYTA_AXIONTELA_VERSION}
AXIONTELA_MODE=${NEXORYTA_AXIONTELA_MODE}
AXIONTELA_COMPONENTS=${NEXORYTA_AXIONTELA_COMPONENTS}
SERIVEXA_VERSION=${NEXORYTA_SERIVEXA_VERSION}
WITH_SERIVEXA=${NEXORYTA_WITH_SERIVEXA}
")
