#include <nexoryta/address/Endpoint.hpp>
#include <nexoryta/address/IpAddress.hpp>

#include <charconv>
#include <format>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

namespace {

auto invalid(std::string_view what, std::string_view text) {
    return makeNetworkError(NetworkErrorCode::InvalidArgument, std::string(what), std::string(text));
}

int hexDigit(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

// 점 10 진 IPv4 를 out 에. 실패하면 false
bool parseV4(std::string_view s, IPv4Address::Bytes& out) noexcept {
    usize part = 0;
    usize i = 0;
    while (part < 4) {
        if (i >= s.size()) {
            return false;
        }
        usize digits = 0;
        u32 value = 0;
        const usize start = i;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            value = value * 10 + static_cast<u32>(s[i] - '0');
            ++digits;
            ++i;
            if (digits > 3) {
                return false;
            }
        }
        if (digits == 0 || value > 255 || (digits > 1 && s[start] == '0')) {
            return false;
        }
        out[part++] = static_cast<u8>(value);
        if (part < 4) {
            if (i >= s.size() || s[i] != '.') {
                return false;
            }
            ++i;
        }
    }
    return i == s.size();
}

bool parseV6(std::string_view s, IPv6Address::Bytes& out) noexcept {
    // 앞에서부터 그룹을 모으고 "::" 위치를 기억한 뒤 0 을 채워 넣는다
    std::array<u16, 8> groups{};
    usize count = 0;
    int gap = -1; // "::" 가 들어간 그룹 위치
    usize i = 0;
    if (s.size() < 2) {
        return false;
    }
    if (s[0] == ':') {
        if (s[1] != ':') {
            return false;
        }
        gap = 0;
        i = 2;
        if (i == s.size()) {
            out = {};
            return true; // "::"
        }
    }
    while (i < s.size()) {
        if (count >= 8) {
            return false;
        }
        // 남은 글이 IPv4 꼬리인가 (점이 있고 그 앞에 ':' 이 없다)
        const usize nextColon = s.find(':', i);
        const std::string_view rest = s.substr(i);
        if (rest.find('.') != std::string_view::npos && nextColon == std::string_view::npos) {
            IPv4Address::Bytes v4{};
            if (count > 6 || !parseV4(rest, v4)) {
                return false;
            }
            groups[count++] = static_cast<u16>((v4[0] << 8) | v4[1]);
            groups[count++] = static_cast<u16>((v4[2] << 8) | v4[3]);
            i = s.size();
            break;
        }
        usize digits = 0;
        u32 value = 0;
        while (i < s.size() && hexDigit(s[i]) >= 0) {
            value = (value << 4) | static_cast<u32>(hexDigit(s[i]));
            ++digits;
            ++i;
            if (digits > 4) {
                return false;
            }
        }
        if (digits == 0) {
            return false;
        }
        groups[count++] = static_cast<u16>(value);
        if (i == s.size()) {
            break;
        }
        if (s[i] != ':') {
            return false;
        }
        ++i;
        if (i < s.size() && s[i] == ':') {
            if (gap >= 0) {
                return false; // "::" 두 번
            }
            gap = static_cast<int>(count);
            ++i;
            if (i == s.size()) {
                break; // 끝의 "::"
            }
        } else if (i == s.size()) {
            return false; // 끝의 ':' 하나
        }
    }
    if (gap < 0) {
        if (count != 8) {
            return false;
        }
    } else {
        if (count >= 8) {
            return false; // "::" 는 적어도 한 그룹을 대신해야 한다
        }
        const usize fill = 8 - count;
        const usize g = static_cast<usize>(gap);
        for (usize k = count; k > g; --k) {
            groups[k - 1 + fill] = groups[k - 1];
        }
        for (usize k = 0; k < fill; ++k) {
            groups[g + k] = 0;
        }
    }
    for (usize k = 0; k < 8; ++k) {
        out[2 * k] = static_cast<u8>(groups[k] >> 8);
        out[2 * k + 1] = static_cast<u8>(groups[k]);
    }
    return true;
}

bool sameUnderPrefix(const u8* a, const u8* b, usize bytes, u8 prefix) noexcept {
    usize bits = prefix;
    for (usize i = 0; i < bytes && bits > 0; ++i) {
        const unsigned take = bits >= 8 ? 8u : static_cast<unsigned>(bits);
        const u8 mask = static_cast<u8>(0xFFu << (8 - take));
        if ((a[i] & mask) != (b[i] & mask)) {
            return false;
        }
        bits -= take;
    }
    return true;
}

template <usize N>
void clearHostBits(std::array<u8, N>& bytes, u8 prefix) noexcept {
    usize bits = prefix;
    for (usize i = 0; i < N; ++i) {
        if (bits >= 8) {
            bits -= 8;
            continue;
        }
        const u8 mask = static_cast<u8>(0xFFu << (8 - bits));
        bytes[i] = static_cast<u8>(bytes[i] & mask);
        bits = 0;
    }
}

} // namespace

// ---- IPv4 ----

NetworkResult<IPv4Address> IPv4Address::parse(std::string_view text) {
    Bytes b{};
    if (!parseV4(text, b)) {
        return invalid("not an IPv4 address (dotted decimal a.b.c.d, no leading zeros)", text);
    }
    return IPv4Address(b);
}

std::string IPv4Address::toString() const {
    return std::format("{}.{}.{}.{}", m_bytes[0], m_bytes[1], m_bytes[2], m_bytes[3]);
}

// ---- IPv6 ----

NetworkResult<IPv6Address> IPv6Address::parse(std::string_view text) {
    std::string_view addr = text;
    u32 scope = 0;
    if (const usize pct = text.find('%'); pct != std::string_view::npos) {
        addr = text.substr(0, pct);
        const std::string_view zone = text.substr(pct + 1);
        const auto [ptr, ec] = std::from_chars(zone.data(), zone.data() + zone.size(), scope);
        if (zone.empty() || ec != std::errc{} || ptr != zone.data() + zone.size()) {
            return invalid("IPv6 zone must be a numeric interface index (named zones need the OS)", text);
        }
    }
    Bytes b{};
    if (!parseV6(addr, b)) {
        return invalid("not an IPv6 address (RFC 4291 text form)", text);
    }
    return IPv6Address(b, scope);
}

std::string IPv6Address::toString() const {
    std::array<u16, 8> g{};
    for (usize i = 0; i < 8; ++i) {
        g[i] = static_cast<u16>((m_bytes[2 * i] << 8) | m_bytes[2 * i + 1]);
    }
    std::string out;
    if (isV4Mapped()) {
        out = "::ffff:" + toV4().toString();
    } else {
        // RFC 5952 4.2: 가장 긴 0 그룹 (2 개 이상) 하나를 "::" 로, 같은 길이면 앞쪽
        int bestStart = -1;
        int bestLen = 0;
        for (int i = 0; i < 8;) {
            if (g[static_cast<usize>(i)] != 0) {
                ++i;
                continue;
            }
            int j = i;
            while (j < 8 && g[static_cast<usize>(j)] == 0) {
                ++j;
            }
            if (j - i > bestLen) {
                bestStart = i;
                bestLen = j - i;
            }
            i = j;
        }
        if (bestLen < 2) {
            bestStart = -1;
        }
        for (int i = 0; i < 8; ++i) {
            if (i == bestStart) {
                out += "::";
                i += bestLen - 1;
                continue;
            }
            if (!out.empty() && out.back() != ':') {
                out += ':';
            }
            out += std::format("{:x}", g[static_cast<usize>(i)]);
        }
    }
    if (m_scopeId != 0) {
        out += std::format("%{}", m_scopeId);
    }
    return out;
}

// ---- IpAddress ----

NetworkResult<IpAddress> IpAddress::parse(std::string_view text) {
    if (auto v4 = IPv4Address::parse(text)) {
        return IpAddress(*v4);
    }
    if (auto v6 = IPv6Address::parse(text)) {
        return IpAddress(*v6);
    }
    return invalid("not an IPv4 or IPv6 address", text);
}

std::string IpAddress::toString() const {
    return isV4() ? m_v4.toString() : m_v6.toString();
}

// ---- Port · Endpoint ----

NetworkResult<Port> parsePort(std::string_view text) {
    unsigned value = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || text.size() > 5 || ec != std::errc{} || ptr != text.data() + text.size() || value > 65535) {
        return invalid("port must be a decimal number 0..65535", text);
    }
    return static_cast<Port>(value);
}

NetworkResult<Endpoint> Endpoint::parse(std::string_view text) {
    std::string_view host;
    std::string_view portText;
    if (!text.empty() && text.front() == '[') {
        const usize close = text.find(']');
        if (close == std::string_view::npos || close + 1 >= text.size() || text[close + 1] != ':') {
            return invalid("IPv6 endpoint must be [address]:port", text);
        }
        host = text.substr(1, close - 1);
        portText = text.substr(close + 2);
        auto v6 = IPv6Address::parse(host);
        if (!v6) {
            return std::unexpected(v6.error());
        }
        auto port = parsePort(portText);
        if (!port) {
            return std::unexpected(port.error());
        }
        return Endpoint{*v6, *port};
    }
    const usize colon = text.rfind(':');
    if (colon == std::string_view::npos) {
        return invalid("endpoint needs a port (address:port)", text);
    }
    host = text.substr(0, colon);
    if (host.find(':') != std::string_view::npos) {
        return invalid("IPv6 endpoint must be written as [address]:port", text);
    }
    auto v4 = IPv4Address::parse(host);
    if (!v4) {
        return std::unexpected(v4.error());
    }
    auto port = parsePort(text.substr(colon + 1));
    if (!port) {
        return std::unexpected(port.error());
    }
    return Endpoint{*v4, *port};
}

std::string Endpoint::toString() const {
    if (address.isV6()) {
        return std::format("[{}]:{}", address.toString(), port);
    }
    return std::format("{}:{}", address.toString(), port);
}

// ---- Subnet ----

NetworkResult<Subnet> Subnet::fromAddress(const IpAddress& address, u8 prefixLength) {
    const u8 maxPrefix = address.isV4() ? 32 : 128;
    if (prefixLength > maxPrefix) {
        return invalid("prefix length is larger than the address", std::format("/{}", prefixLength));
    }
    Subnet s;
    s.m_prefix = prefixLength;
    if (address.isV4()) {
        auto b = address.v4().bytes();
        clearHostBits(b, prefixLength);
        s.m_network = IPv4Address(b);
    } else {
        auto b = address.v6().bytes();
        clearHostBits(b, prefixLength);
        s.m_network = IPv6Address(b);
    }
    return s;
}

NetworkResult<Subnet> Subnet::parse(std::string_view text) {
    const usize slash = text.find('/');
    if (slash == std::string_view::npos) {
        return invalid("subnet must be address/prefix", text);
    }
    auto address = IpAddress::parse(text.substr(0, slash));
    if (!address) {
        return std::unexpected(address.error());
    }
    const std::string_view prefixText = text.substr(slash + 1);
    unsigned prefix = 0;
    const auto [ptr, ec] = std::from_chars(prefixText.data(), prefixText.data() + prefixText.size(), prefix);
    if (prefixText.empty() || ec != std::errc{} || ptr != prefixText.data() + prefixText.size() || prefix > 128) {
        return invalid("prefix length must be a decimal number", text);
    }
    auto subnet = fromAddress(*address, static_cast<u8>(prefix));
    if (!subnet) {
        return subnet;
    }
    if (!(subnet->m_network == *address)) {
        return invalid("address has bits set outside the prefix", text);
    }
    return subnet;
}

bool Subnet::contains(const IpAddress& address) const noexcept {
    const IpAddress a = m_network.isV4() ? address.unmapped() : address;
    if (a.family() != m_network.family()) {
        return false;
    }
    if (a.isV4()) {
        return sameUnderPrefix(a.v4().bytes().data(), m_network.v4().bytes().data(), 4, m_prefix);
    }
    return sameUnderPrefix(a.v6().bytes().data(), m_network.v6().bytes().data(), 16, m_prefix);
}

NetworkResult<IPv4Address> Subnet::broadcastAddress() const {
    if (!m_network.isV4()) {
        return invalid("broadcast addresses exist only for IPv4", toString());
    }
    const u32 hostMask = m_prefix >= 32 ? 0u : (0xFFFFFFFFu >> m_prefix);
    return IPv4Address::fromUint(m_network.v4().toUint() | hostMask);
}

std::string Subnet::toString() const {
    return std::format("{}/{}", m_network.toString(), m_prefix);
}

bool isValidHostname(std::string_view name) noexcept {
    if (!name.empty() && name.back() == '.') {
        name.remove_suffix(1);
    }
    if (name.empty() || name.size() > 253) {
        return false;
    }
    usize labelLen = 0;
    char prev = '.';
    for (const char c : name) {
        if (c == '.') {
            if (labelLen == 0 || prev == '-') {
                return false;
            }
            labelLen = 0;
        } else {
            const bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
            if (!alnum && c != '-') {
                return false;
            }
            if (c == '-' && labelLen == 0) {
                return false;
            }
            if (++labelLen > 63) {
                return false;
            }
        }
        prev = c;
    }
    return prev != '-';
}

} // namespace nexoryta
