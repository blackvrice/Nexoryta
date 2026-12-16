#pragma once
// IP 주소 (Address 모듈). IPv4 와 IPv6 를 같은 API 로 다룬다. 운영체제 헤더 · 이름 해석을 쓰지 않는다 (이름 → 주소는
// [계획] Dns 모듈). 바이트는 네트워크 순서 (빅 엔디안) 로 저장한다.
//
//   auto a = nexoryta::IpAddress::parse("2001:db8::1");     // NetworkResult<IpAddress>
//   a->toString();                                          // "2001:db8::1" (RFC 5952 표기)
//   nexoryta::IPv4Address::loopback().toString();           // "127.0.0.1"
//
// 파싱 규칙 (엄격 — 받아들인 값은 하나로만 해석된다)
//   IPv4  점 4 개 10 진수, 각 0..255, 1 ~ 3 자리, 앞자리 0 금지 ("01" 은 8 진수로 읽는 구현이 있어 거부)
//   IPv6  RFC 4291 2.2: 16 진 그룹 8 개, "::" 한 번, 마지막에 점 IPv4 가능. 영역 "%<숫자>" (이름 영역은 OS 가
//         필요해 거부 — 숫자 인덱스만). 대괄호는 Endpoint 가 처리한다
// 표기: IPv4 점 10 진, IPv6 RFC 5952 (소문자 · 앞 0 생략 · 가장 긴 0 그룹 2 개 이상을 "::" (같으면 앞쪽) ·
//       IPv4-mapped 는 "::ffff:1.2.3.4")
//
// 스레드 안전: 값 타입.

#include <array>
#include <compare>
#include <string>
#include <string_view>

#include <nexoryta/base/Error.hpp>
#include <nexoryta/base/Options.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

class IPv4Address {
public:
    using Bytes = std::array<u8, 4>;

    constexpr IPv4Address() noexcept = default;
    constexpr explicit IPv4Address(const Bytes& bytes) noexcept : m_bytes(bytes) {}
    constexpr IPv4Address(u8 a, u8 b, u8 c, u8 d) noexcept : m_bytes{a, b, c, d} {}

    // 호스트 순서 정수 (0x7F000001 = 127.0.0.1)
    [[nodiscard]] static constexpr IPv4Address fromUint(u32 hostOrder) noexcept {
        return IPv4Address(static_cast<u8>(hostOrder >> 24), static_cast<u8>(hostOrder >> 16),
                           static_cast<u8>(hostOrder >> 8), static_cast<u8>(hostOrder));
    }
    [[nodiscard]] static NetworkResult<IPv4Address> parse(std::string_view text);

    [[nodiscard]] static constexpr IPv4Address any() noexcept { return {}; }
    [[nodiscard]] static constexpr IPv4Address loopback() noexcept { return {127, 0, 0, 1}; }
    [[nodiscard]] static constexpr IPv4Address broadcast() noexcept { return {255, 255, 255, 255}; }

    [[nodiscard]] constexpr const Bytes& bytes() const noexcept { return m_bytes; }
    [[nodiscard]] constexpr u32 toUint() const noexcept {
        return (u32{m_bytes[0]} << 24) | (u32{m_bytes[1]} << 16) | (u32{m_bytes[2]} << 8) | u32{m_bytes[3]};
    }
    [[nodiscard]] std::string toString() const;

    [[nodiscard]] constexpr bool isUnspecified() const noexcept { return toUint() == 0; }
    [[nodiscard]] constexpr bool isLoopback() const noexcept { return m_bytes[0] == 127; }       // 127.0.0.0/8
    [[nodiscard]] constexpr bool isMulticast() const noexcept { return (m_bytes[0] & 0xF0) == 0xE0; } // 224/4
    [[nodiscard]] constexpr bool isBroadcast() const noexcept { return toUint() == 0xFFFFFFFFu; }   // 제한 브로드캐스트
    [[nodiscard]] constexpr bool isLinkLocal() const noexcept { return m_bytes[0] == 169 && m_bytes[1] == 254; }
    // RFC 1918 사설: 10/8, 172.16/12, 192.168/16
    [[nodiscard]] constexpr bool isPrivate() const noexcept {
        return m_bytes[0] == 10 || (m_bytes[0] == 172 && (m_bytes[1] & 0xF0) == 16) ||
               (m_bytes[0] == 192 && m_bytes[1] == 168);
    }

    friend constexpr auto operator<=>(const IPv4Address&, const IPv4Address&) noexcept = default;

private:
    Bytes m_bytes{};
};

class IPv6Address {
public:
    using Bytes = std::array<u8, 16>;

    constexpr IPv6Address() noexcept = default;
    constexpr explicit IPv6Address(const Bytes& bytes, u32 scopeId = 0) noexcept : m_bytes(bytes), m_scopeId(scopeId) {}

    [[nodiscard]] static NetworkResult<IPv6Address> parse(std::string_view text);
    [[nodiscard]] static constexpr IPv6Address any() noexcept { return {}; }
    [[nodiscard]] static constexpr IPv6Address loopback() noexcept {
        Bytes b{};
        b[15] = 1;
        return IPv6Address(b);
    }
    // ::ffff:a.b.c.d
    [[nodiscard]] static constexpr IPv6Address v4Mapped(const IPv4Address& v4) noexcept {
        Bytes b{};
        b[10] = 0xFF;
        b[11] = 0xFF;
        for (usize i = 0; i < 4; ++i) {
            b[12 + i] = v4.bytes()[i];
        }
        return IPv6Address(b);
    }

    [[nodiscard]] constexpr const Bytes& bytes() const noexcept { return m_bytes; }
    [[nodiscard]] constexpr u32 scopeId() const noexcept { return m_scopeId; }
    [[nodiscard]] std::string toString() const;

    [[nodiscard]] constexpr bool isUnspecified() const noexcept { return m_bytes == Bytes{}; }
    [[nodiscard]] constexpr bool isLoopback() const noexcept { return m_bytes == loopback().m_bytes; }
    [[nodiscard]] constexpr bool isMulticast() const noexcept { return m_bytes[0] == 0xFF; }                    // ff00::/8
    [[nodiscard]] constexpr bool isLinkLocal() const noexcept { return m_bytes[0] == 0xFE && (m_bytes[1] & 0xC0) == 0x80; } // fe80::/10
    [[nodiscard]] constexpr bool isUniqueLocal() const noexcept { return (m_bytes[0] & 0xFE) == 0xFC; }         // fc00::/7
    [[nodiscard]] constexpr bool isV4Mapped() const noexcept {
        for (usize i = 0; i < 10; ++i) {
            if (m_bytes[i] != 0) {
                return false;
            }
        }
        return m_bytes[10] == 0xFF && m_bytes[11] == 0xFF;
    }
    // isV4Mapped() 일 때 안의 IPv4
    [[nodiscard]] constexpr IPv4Address toV4() const noexcept {
        return IPv4Address(m_bytes[12], m_bytes[13], m_bytes[14], m_bytes[15]);
    }

    friend constexpr auto operator<=>(const IPv6Address&, const IPv6Address&) noexcept = default;

private:
    Bytes m_bytes{};
    u32 m_scopeId = 0;
};

// IPv4 또는 IPv6. 기본값은 IPv4 0.0.0.0
class IpAddress {
public:
    constexpr IpAddress() noexcept = default;
    constexpr IpAddress(const IPv4Address& v4) noexcept : m_family(AddressFamily::IPv4), m_v4(v4) {} // NOLINT
    constexpr IpAddress(const IPv6Address& v6) noexcept : m_family(AddressFamily::IPv6), m_v6(v6) {} // NOLINT

    // IPv4 를 먼저, 아니면 IPv6
    [[nodiscard]] static NetworkResult<IpAddress> parse(std::string_view text);

    [[nodiscard]] constexpr AddressFamily family() const noexcept { return m_family; }
    [[nodiscard]] constexpr bool isV4() const noexcept { return m_family == AddressFamily::IPv4; }
    [[nodiscard]] constexpr bool isV6() const noexcept { return m_family == AddressFamily::IPv6; }
    [[nodiscard]] constexpr const IPv4Address& v4() const noexcept { return m_v4; }
    [[nodiscard]] constexpr const IPv6Address& v6() const noexcept { return m_v6; }
    [[nodiscard]] std::string toString() const;

    [[nodiscard]] constexpr bool isUnspecified() const noexcept { return isV4() ? m_v4.isUnspecified() : m_v6.isUnspecified(); }
    [[nodiscard]] constexpr bool isLoopback() const noexcept {
        return isV4() ? m_v4.isLoopback() : (m_v6.isLoopback() || (m_v6.isV4Mapped() && m_v6.toV4().isLoopback()));
    }
    [[nodiscard]] constexpr bool isMulticast() const noexcept { return isV4() ? m_v4.isMulticast() : m_v6.isMulticast(); }
    [[nodiscard]] constexpr bool isLinkLocal() const noexcept { return isV4() ? m_v4.isLinkLocal() : m_v6.isLinkLocal(); }

    // IPv4-mapped IPv6 → IPv4, 그 밖은 그대로 (듀얼 스택 소켓이 받은 주소를 비교할 때)
    [[nodiscard]] constexpr IpAddress unmapped() const noexcept {
        return isV6() && m_v6.isV4Mapped() ? IpAddress(m_v6.toV4()) : *this;
    }
    // IPv4 → ::ffff:a.b.c.d (IPv4-mapped IPv6), IPv6 는 그대로
    [[nodiscard]] constexpr IPv6Address toV6Mapped() const noexcept {
        return isV4() ? IPv6Address::v4Mapped(m_v4) : m_v6;
    }
    // 정규화 비교: IPv4-mapped IPv6 와 대응하는 IPv4 를 같은 주소로 본다
    [[nodiscard]] constexpr bool equalsNormalized(const IpAddress& other) const noexcept {
        return unmapped() == other.unmapped();
    }

    friend constexpr bool operator==(const IpAddress& a, const IpAddress& b) noexcept {
        return a.m_family == b.m_family && (a.isV4() ? a.m_v4 == b.m_v4 : a.m_v6 == b.m_v6);
    }
    friend constexpr std::strong_ordering operator<=>(const IpAddress& a, const IpAddress& b) noexcept {
        if (a.m_family != b.m_family) {
            return a.m_family <=> b.m_family;
        }
        if (a.isV4()) {
            return a.m_v4 <=> b.m_v4;
        }
        return a.m_v6 <=> b.m_v6;
    }

private:
    AddressFamily m_family = AddressFamily::IPv4;
    IPv4Address m_v4{};
    IPv6Address m_v6{};
};

// 명명 일관성 별칭 (IPv4Address · IPv6Address · IPAddress)
using IPAddress = IpAddress;

} // namespace nexoryta
