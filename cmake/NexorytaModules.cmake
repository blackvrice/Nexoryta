# 모듈 타깃 생성 (Axiontela · Serivexa 와 같은 규칙). 그래프는 cmake/NexorytaModuleGraph.cmake.
#
#   모듈 <Name> → 타깃 Nexoryta<Name> (별칭 · export 이름 Nexoryta::<Name>), 라이브러리 파일 Nexoryta<Name>[d].lib/.a
#   헤더  include/nexoryta/<name>/*.hpp         (공개 · 설치)
#   소스  src/<name>/*.cpp                      (모든 플랫폼)
#         src/<name>/windows|posix|linux|macos/*.cpp  (해당 플랫폼만)
#   소스가 없으면 INTERFACE (헤더 전용) 라이브러리다.
#
# 옵션 NEXORYTA_MODULE_<NAME> (대문자) 로 모듈을 끈다. 켜진 모듈이 의존하는 모듈은 자동으로 켜진다.

foreach(_module IN LISTS NEXORYTA_MODULES)
    string(TOUPPER "${_module}" _upper)
    option(NEXORYTA_MODULE_${_upper} "Build the Nexoryta ${_module} module" ON)
endforeach()

function(nexoryta_resolve_enabled_modules)
    set(required "")
    foreach(module IN LISTS NEXORYTA_MODULES)
        string(TOUPPER "${module}" upper)
        if(NEXORYTA_MODULE_${upper})
            list(APPEND required ${module})
        endif()
    endforeach()
    set(reversed ${NEXORYTA_MODULES})
    list(REVERSE reversed)
    foreach(module IN LISTS reversed)
        if(module IN_LIST required)
            foreach(dep IN LISTS NEXORYTA_MODULE_DEPS_${module})
                if(NOT dep IN_LIST required)
                    message(STATUS "Nexoryta: enabling ${dep} (required by ${module})")
                    list(APPEND required ${dep})
                endif()
            endforeach()
        endif()
    endforeach()
    set(enabled "")
    foreach(module IN LISTS NEXORYTA_MODULES)
        if(module IN_LIST required)
            list(APPEND enabled ${module})
        endif()
    endforeach()
    set(NEXORYTA_ENABLED_MODULES ${enabled} PARENT_SCOPE)
endfunction()

function(nexoryta_module_dir module out)
    string(TOLOWER "${module}" lower)
    set(${out} ${lower} PARENT_SCOPE)
endfunction()

function(nexoryta_add_module module)
    nexoryta_module_dir(${module} dir)
    set(target Nexoryta${module})

    foreach(dep IN LISTS NEXORYTA_MODULE_DEPS_${module})
        if(NOT TARGET Nexoryta${dep})
            message(FATAL_ERROR "Nexoryta: module ${module} depends on ${dep}, which is not defined before it "
                "(cmake/NexorytaModuleGraph.cmake must be topologically ordered)")
        endif()
    endforeach()

    file(GLOB headers CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/include/nexoryta/${dir}/*.hpp")
    file(GLOB sources CONFIGURE_DEPENDS
        "${PROJECT_SOURCE_DIR}/src/${dir}/*.cpp"
        "${PROJECT_SOURCE_DIR}/src/${dir}/*.hpp"
        "${PROJECT_SOURCE_DIR}/src/${dir}/common/*.cpp"
        "${PROJECT_SOURCE_DIR}/src/${dir}/common/*.hpp"
        "${PROJECT_SOURCE_DIR}/src/${dir}/portable/*.cpp"
        "${PROJECT_SOURCE_DIR}/src/${dir}/portable/*.hpp")
    set(platform_dirs "")
    if(WIN32)
        list(APPEND platform_dirs windows)
    else()
        list(APPEND platform_dirs posix)
        if(APPLE)
            list(APPEND platform_dirs macos)
        elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            list(APPEND platform_dirs linux)
        endif()
    endif()
    foreach(pdir IN LISTS platform_dirs)
        file(GLOB psources CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/src/${dir}/${pdir}/*.cpp"
            "${PROJECT_SOURCE_DIR}/src/${dir}/${pdir}/*.hpp")
        list(APPEND sources ${psources})
    endforeach()

    set(private_headers ${sources})
    list(FILTER private_headers INCLUDE REGEX "\\.hpp$")
    list(FILTER sources INCLUDE REGEX "\\.cpp$")
    if(sources)
        add_library(${target} ${sources} ${private_headers} ${headers})
        set(scope PUBLIC)
        target_link_libraries(${target} PRIVATE $<BUILD_INTERFACE:nexoryta_warnings> $<BUILD_INTERFACE:nexoryta_sanitizers>)
        target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/src")
        if(MSVC)
            target_compile_options(${target} PRIVATE "$<$<CONFIG:Release>:/Zi>")
            set_target_properties(${target} PROPERTIES
                COMPILE_PDB_NAME ${target}
                COMPILE_PDB_NAME_DEBUG ${target}d
                COMPILE_PDB_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/pdb/$<CONFIG>")
        endif()
    else()
        add_library(${target} INTERFACE ${headers})
        set(scope INTERFACE)
    endif()
    add_library(Nexoryta::${module} ALIAS ${target})
    set_target_properties(${target} PROPERTIES EXPORT_NAME ${module} FOLDER "Nexoryta")
    target_compile_features(${target} ${scope} cxx_std_23)
    target_include_directories(${target} ${scope}
        "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
    target_compile_options(${target} ${scope} "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
    foreach(dep IN LISTS NEXORYTA_MODULE_DEPS_${module})
        target_link_libraries(${target} ${scope} Nexoryta${dep})
    endforeach()
    foreach(dep IN LISTS NEXORYTA_MODULE_AXIONTELA_DEPS_${module})
        if(NOT TARGET Axiontela::${dep})
            message(FATAL_ERROR "Nexoryta: module ${module} needs Axiontela::${dep}, which the Axiontela package does not provide")
        endif()
        target_link_libraries(${target} ${scope} Axiontela::${dep})
    endforeach()
    foreach(dep IN LISTS NEXORYTA_MODULE_SERIVEXA_DEPS_${module})
        if(NOT TARGET Serivexa::${dep})
            message(FATAL_ERROR "Nexoryta: module ${module} needs Serivexa::${dep} (configure with NEXORYTA_WITH_SERIVEXA=ON)")
        endif()
        target_link_libraries(${target} ${scope} Serivexa::${dep})
    endforeach()
    if(WIN32 AND NEXORYTA_MODULE_SYSTEM_LIBS_WINDOWS_${module})
        target_link_libraries(${target} ${scope} ${NEXORYTA_MODULE_SYSTEM_LIBS_WINDOWS_${module}})
    endif()

    set_property(GLOBAL APPEND PROPERTY NEXORYTA_BUILT_TARGETS ${target})
endfunction()
