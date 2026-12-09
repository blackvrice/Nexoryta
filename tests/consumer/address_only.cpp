// Nexoryta::Address 만 링크하는 소비자 — 다른 모듈 (Socket 등) 없이 빌드 · 실행되어야 한다.
#include <nexoryta/address/Endpoint.hpp>

#include <cstdio>

int main() {
    auto ep = nexoryta::Endpoint::parse("[2001:db8::1]:7777");
    if (!ep || ep->toString() != "[2001:db8::1]:7777") {
        std::puts("endpoint parse failed");
        return 1;
    }
    auto net = nexoryta::Subnet::parse("10.0.0.0/8");
    if (!net || !net->contains(*nexoryta::IpAddress::parse("10.1.2.3"))) {
        std::puts("subnet failed");
        return 1;
    }
    std::printf("consumer_address OK: %s\n", ep->toString().c_str());
    return 0;
}
