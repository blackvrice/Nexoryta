# 예제 — 각 예제는 필요한 모듈만 링크한다.
function(nexoryta_add_example name)
    add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE ${ARGN} nexoryta_warnings)
    set_target_properties(${name} PROPERTIES FOLDER "Nexoryta/Examples")
endfunction()

nexoryta_add_example(udp_echo Nexoryta::Udp Nexoryta::Packet)
nexoryta_add_example(loopback_chat Nexoryta::Session)
nexoryta_add_example(net_sim Nexoryta::Simulation Nexoryta::Diagnostics)
nexoryta_add_example(enet_ping Nexoryta::Enet Nexoryta::Diagnostics)

if(NEXORYTA_BUILD_TESTS)
    # 예제가 실제로 도는지 (짧은 자가 실행 모드)
    add_test(NAME example_udp_echo COMMAND udp_echo selftest)
    add_test(NAME example_loopback_chat COMMAND loopback_chat)
    add_test(NAME example_net_sim COMMAND net_sim "latency=50,jitter=10,loss=0.05")
    add_test(NAME example_enet_ping COMMAND enet_ping selftest)
    set_tests_properties(example_udp_echo example_loopback_chat example_net_sim example_enet_ping
        PROPERTIES LABELS "example" TIMEOUT 60)
    set_tests_properties(example_udp_echo example_enet_ping PROPERTIES RESOURCE_LOCK localhost_network)
endif()
