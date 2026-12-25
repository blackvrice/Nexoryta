# Nexoryta 모듈 의존 그래프 — 단일 진실원.
#
# CMakeLists.txt (타깃 생성) 와 tools/check_module_deps.cmake (include 검사) 가 같이 읽는다.
# 규칙
#   - NEXORYTA_MODULES 는 위상 순서다: 모듈은 자기보다 앞에 있는 모듈에만 의존할 수 있다 (순환 금지).
#   - NEXORYTA_MODULE_DEPS_<M>           : 직접 include 하는 Nexoryta 모듈.
#   - NEXORYTA_MODULE_AXIONTELA_DEPS_<M> : 직접 include 하는 Axiontela 모듈 (Axiontela::<Name>).
#   - NEXORYTA_MODULE_SERIVEXA_DEPS_<M>  : 직접 include 하는 Serivexa 모듈. 전송 계층 (NEXORYTA_TRANSPORT_LAYER_MODULES)
#                                          은 비워 둔다 — 바이트만 다룬다 (tools/check_module_deps.cmake 가 검사).
#   - NEXORYTA_MODULE_SYSTEM_LIBS_WINDOWS_<M> : Windows 에서 링크할 시스템 라이브러리 (ws2_32 등).
#   - 모듈 이름은 PascalCase (타깃 Nexoryta::<Name>), 디렉터리는 소문자 (include/nexoryta/<name>, src/<name>).
#   - Nexoryta 는 Axiontela (필수) 와 Serivexa (선택) 에만 의존한다. 두 SDK 는 Nexoryta 를 모른다 (순환 금지).
#
# 구현된 모듈만 여기에 있다. 계획된 모듈 (EventLoop · Tcp · Framing · Dns · Reliability · Channel · Fragmentation ·
# Message · Tls · Http · WebSocket · Rpc · Quic · Realtime) 은 docs/roadmap/ROADMAP.md 에 있고, 구현될 때 이 표에
# 들어온다 — 빈 타깃을 미리 만들지 않는다.

set(NEXORYTA_MODULES
    Base
    Address
    Socket
    Buffer
    Udp
    Tcp
    Tls
    Dns
    Framing
    Http
    WebSocket
    Rpc
    EventLoop
    Async
    Packet
    Diagnostics
    Transport
    Simulation
    Enet
    Session
)

set(NEXORYTA_MODULE_DEPS_Base "")
set(NEXORYTA_MODULE_DEPS_Address Base)
set(NEXORYTA_MODULE_DEPS_Socket Base Address)
set(NEXORYTA_MODULE_DEPS_Buffer Base)
set(NEXORYTA_MODULE_DEPS_Udp Base Address Socket)
set(NEXORYTA_MODULE_DEPS_Tcp Base Address Socket)
set(NEXORYTA_MODULE_DEPS_Tls Base Address Socket Buffer Tcp)
set(NEXORYTA_MODULE_DEPS_Dns Base Address)
set(NEXORYTA_MODULE_DEPS_Framing Base Buffer)
set(NEXORYTA_MODULE_DEPS_Http Base Address Socket Buffer Tcp Tls Dns)
set(NEXORYTA_MODULE_DEPS_WebSocket Base Address Socket Buffer Tcp Tls Http)
set(NEXORYTA_MODULE_DEPS_Rpc Base Address Socket Buffer Framing Tcp Tls)
set(NEXORYTA_MODULE_DEPS_EventLoop Base Address Socket)
set(NEXORYTA_MODULE_DEPS_Async Base Address Socket Tcp Udp Dns EventLoop)
set(NEXORYTA_MODULE_DEPS_Packet Base)
set(NEXORYTA_MODULE_DEPS_Diagnostics Base)
set(NEXORYTA_MODULE_DEPS_Transport Base)
set(NEXORYTA_MODULE_DEPS_Simulation Base Transport)
set(NEXORYTA_MODULE_DEPS_Enet Base Address Transport)
set(NEXORYTA_MODULE_DEPS_Session Base Transport)

set(NEXORYTA_MODULE_AXIONTELA_DEPS_Base Base)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Address Base)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Socket Base)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Buffer Base Memory Diagnostics)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Udp Base)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Tcp Base)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Tls Base)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Dns Base)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Framing Base)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Http Base)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_WebSocket Base)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Rpc Base)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_EventLoop Base Threading Task Profiling)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Async Base)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Packet Base Serialization)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Diagnostics Base Profiling)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Transport Base Diagnostics)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Simulation Base Random)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Enet Base)
set(NEXORYTA_MODULE_AXIONTELA_DEPS_Session Base Random)

# Serivexa 를 쓰는 모듈은 아직 없다 (Message · Rpc 의 Codec Adapter — [계획] v0.6, docs/DEPENDENCIES.md)
foreach(_m IN LISTS NEXORYTA_MODULES)
    set(NEXORYTA_MODULE_SERIVEXA_DEPS_${_m} "")
endforeach()

set(NEXORYTA_MODULE_SYSTEM_LIBS_WINDOWS_Socket ws2_32)
set(NEXORYTA_MODULE_SYSTEM_LIBS_WINDOWS_Dns ws2_32)
set(NEXORYTA_MODULE_SYSTEM_LIBS_WINDOWS_EventLoop ws2_32)
set(NEXORYTA_MODULE_SYSTEM_LIBS_WINDOWS_Enet ws2_32 winmm)
set(NEXORYTA_MODULE_SYSTEM_LIBS_WINDOWS_Tls ws2_32 secur32 crypt32)
set(NEXORYTA_MODULE_SYSTEM_LIBS_WINDOWS_WebSocket crypt32)

# 바이트만 다루는 전송 · 저수준 계층 — Serivexa 를 include 할 수 없다
set(NEXORYTA_TRANSPORT_LAYER_MODULES Base Address Socket Buffer Udp Tcp Tls Dns Framing Http WebSocket Rpc EventLoop Async Packet Diagnostics Transport Simulation Enet Session)

# 이 SDK 가 쓰는 Axiontela 모듈 전체 (find_package COMPONENTS)
set(NEXORYTA_AXIONTELA_COMPONENTS Base Diagnostics Memory Serialization Random Threading Task Profiling)
