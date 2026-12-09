# 컴파일러 공통 설정 (Axiontela · Serivexa 와 같은 규칙 — 같은 CRT · 같은 postfix 여야 한 프로세스에 같이 링크된다).
# 경고 플래그는 빌드 트리 전용 (소비자에게 전파하지 않는다).

if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 23)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

set(CMAKE_DEBUG_POSTFIX d)

# Windows CRT: 기본 동적 CRT (/MD · /MDd) — Axiontela 패키지와 같아야 한다.
option(NEXORYTA_MSVC_STATIC_RUNTIME "Use the static MSVC runtime (/MT)" OFF)
if(NEXORYTA_MSVC_STATIC_RUNTIME)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

add_library(nexoryta_warnings INTERFACE)
if(MSVC)
    # C (서드파티 ENet) 에는 걸지 않는다 — Nexoryta 의 C++ 코드만
    target_compile_options(nexoryta_warnings INTERFACE
        "$<$<COMPILE_LANGUAGE:CXX>:/W4;/permissive-;/Zc:__cplusplus;/Zc:preprocessor>")
    if(NEXORYTA_WARNINGS_AS_ERRORS)
        target_compile_options(nexoryta_warnings INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:/WX>")
    endif()
else()
    target_compile_options(nexoryta_warnings INTERFACE
        "$<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Wpedantic;-Wshadow;-Wconversion;-Wsign-conversion;-Wnon-virtual-dtor;-Wold-style-cast;-Woverloaded-virtual>")
    # GCC 12+ 는 -O2/-O3 에서 std::variant 이동 경로에 거짓 maybe-uninitialized 를 낸다
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(nexoryta_warnings INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:-Wno-maybe-uninitialized>")
    endif()
    if(NEXORYTA_WARNINGS_AS_ERRORS)
        target_compile_options(nexoryta_warnings INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:-Werror>")
    endif()
endif()

add_library(nexoryta_sanitizers INTERFACE)
if(NEXORYTA_ENABLE_SANITIZERS)
    if(MSVC)
        add_compile_options(/fsanitize=address)
    else()
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
        add_link_options(-fsanitize=address,undefined)
    endif()
endif()
if(NEXORYTA_ENABLE_TSAN)
    if(MSVC)
        message(FATAL_ERROR "NEXORYTA_ENABLE_TSAN: ThreadSanitizer is not available with MSVC")
    endif()
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
    add_link_options(-fsanitize=thread)
endif()
