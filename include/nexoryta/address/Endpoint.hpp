#pragma once
// IP 주소 + 포트 · 서브넷 · 호스트 이름 검사 (Address 모듈).
//
//   auto ep = nexoryta::Endpoint::parse("[::1]:8080");   // IPv6 는 대괄호
//   nexoryta::Endpoint::anyIPv4(9000).toString();        // "0.0.0.0:9000"
//   auto net = nexoryta::Subnet::parse("10.0.0.0/8");  net->contains(*IpAddress::parse("10.1.2.3"));
//
// 이름 ("example.com:80") 은 Endpoint 가 아니다 — 이름을 그대로 두는 TransportEndpoint (Transport 모듈) 를 쓰거나
// [계획] Dns 모듈로 해석한다. 스레드 안전: 값 타입.

#include <compare>
#include <string>
#include <string_view>

#include <nexoryta/address/IpAddress.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

using Port = u16;

// 10 진 0 ~ 65535, 숫자만 (부호 · 공백 · 빈 글 거부)
[[nodiscard]] NetworkResult<Port> parsePort(std::string_view text);

struct Endpoint {
    IpAddress address{};
    Port port = 0;

    // "1.2.3.4:80" · "[2001:db8::1]:443" · "[fe80::1%3]:80". 포트는 반드시 있어야 한다
    [[nodiscard]] static NetworkResult<Endpoint> parse(std::string_view text);
    [[nodiscard]] static Endpoint anyIPv4(Port port) noexcept { return {IPv4Address::any(), port}; }
    [[nodiscard]] static Endpoint anyIPv6(Port port) noexcept { return {IPv6Address::any(), port}; }
    // 듀얼 스택 서버 바인드용 ([::]:port). 소켓에서 setIPv6Only(false) 와 함께 사용한다
    [[nodiscard]] static Endpoint dualStack(Port port) noexcept { return {IPv6Address::any(), port}; }
    [[nodiscard]] static Endpoint loopbackIPv4(Port port) noexcept { return {IPv4Address::loopback(), port}; }
    [[nodiscard]] static Endpoint loopbackIPv6(Port port) noexcept { return {IPv6Address::loopback(), port}; }

    [[nodiscard]] AddressFamily family() const noexcept { return address.family(); }
    // IPv4-mapped IPv6 주소를 IPv4 로 정규화한 Endpoint
    [[nodiscard]] Endpoint normalized() const noexcept { return {address.unmapped(), port}; }
    // IPv6 는 "[addr]:port"
    [[nodiscard]] std::string toString() const;

    friend constexpr auto operator<=>(const Endpoint&, const Endpoint&) noexcept = default;
};

// CIDR 블록. network 는 접두 길이 뒤의 비트를 0 으로 맞춘 값이다
class Subnet {
public:
    // "192.168.0.0/16" · "2001:db8::/32". 접두 밖의 비트가 1 이면 (예: "10.0.0.1/8") 거부한다 — 오타를 숨기지 않게
    [[nodiscard]] static NetworkResult<Subnet> parse(std::string_view text);
    // 접두 밖의 비트를 지운다 (호스트 주소에서 네트워크 구하기)
    [[nodiscard]] static NetworkResult<Subnet> fromAddress(const IpAddress& address, u8 prefixLength);

    [[nodiscard]] const IpAddress& network() const noexcept { return m_network; }
    [[nodiscard]] u8 prefixLength() const noexcept { return m_prefix; }
    [[nodiscard]] bool contains(const IpAddress& address) const noexcept;
    // IPv4 만: 서브넷 브로드캐스트 주소 (예: 192.168.1.255). IPv6 는 InvalidArgument
    [[nodiscard]] NetworkResult<IPv4Address> broadcastAddress() const;
    [[nodiscard]] std::string toString() const;

    friend bool operator==(const Subnet&, const Subnet&) noexcept = default;

private:
    IpAddress m_network{};
    u8 m_prefix = 0;
};

// RFC 1123 호스트 이름: 라벨 1 ~ 63 자 (영숫자 · '-', 앞뒤 '-' 금지), 전체 1 ~ 253 자, 끝 '.' 하나 허용
[[nodiscard]] bool isValidHostname(std::string_view name) noexcept;

// 검증된 호스트 이름 값 타입
class Hostname {
public:
    Hostname() = default;
    [[nodiscard]] static NetworkResult<Hostname> parse(std::string_view text) {
        if (!isValidHostname(text)) {
            return makeNetworkError(NetworkErrorCode::InvalidArgument, "invalid hostname", std::string(text));
        }
        return Hostname(std::string(text));
    }

    [[nodiscard]] std::string_view view() const noexcept { return m_value; }
    [[nodiscard]] const std::string& toString() const noexcept { return m_value; }
    [[nodiscard]] bool empty() const noexcept { return m_value.empty(); }

    friend bool operator==(const Hostname&, const Hostname&) = default;
    friend auto operator<=>(const Hostname&, const Hostname&) = default;

private:
    explicit Hostname(std::string value) : m_value(std::move(value)) {}
    std::string m_value;
};

} // namespace nexoryta
