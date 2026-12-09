#pragma once
// 패킷 처리 기반 (Packet 모듈): 상한 있는 읽기 · 쓰기, 순서 번호 비교, 체크섬, Nexoryta 패킷 v1 헤더.
//
// ★ 형식 분리: 여기의 "Nexoryta Packet v1" 은 새 형식이다 (docs/PROTOCOL_SPECIFICATION.md 2장). 기존 Genesyra 와이어
//   (ENet 1.3.18 프로토콜 + Genesyra 메시지) 는 Enet 모듈이 바이트 그대로 유지한다 — 이 헤더와 섞이지 않는다.
// ★ 체크섬 (CRC-32) 은 우발적 손상 검출용이다. 위조를 막지 못한다 — 인증 · 무결성 보장은 [계획] Tls 모듈.
//
// 읽기 (PacketReader): 외부 바이트를 신뢰하지 않는다. 끝을 넘거나 상한을 넘으면 오류 플래그가 서고 이후 읽기는 0 · 빈
//   값을 돌려준다 (Axiontela ByteReader 와 같은 규칙, 예외 없음). 길이 필드는 할당 전에 남은 바이트와 비교한다.
// 쓰기 (PacketWriter): maxSize 를 넘는 쓰기는 오류 플래그 (버퍼는 그 전까지의 내용) — 일부만 쓰지 않는다.
// 엔디안: be* = 네트워크 순서 (빅 엔디안), le* · varU · varI = Axiontela ByteStream (리틀 엔디안 · LEB128).
// 스레드 안전: 없음 (객체 하나를 한 스레드가).

#include <optional>
#include <span>
#include <type_traits>
#include <string_view>
#include <vector>

#include <axiontela/serialization/ByteStream.hpp>

#include <nexoryta/base/Error.hpp>
#include <nexoryta/base/Ids.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

class PacketWriter {
public:
    PacketWriter(std::vector<u8>& out, usize maxSize) noexcept : m_out(out), m_max(maxSize), m_bytes(out) {}

    void u8v(u8 v) {
        if (room(1)) {
            m_out.push_back(v);
        }
    }
    void be16(u16 v) {
        if (room(2)) {
            m_out.push_back(static_cast<u8>(v >> 8));
            m_out.push_back(static_cast<u8>(v));
        }
    }
    void be32(u32 v) {
        if (room(4)) {
            for (int i = 3; i >= 0; --i) {
                m_out.push_back(static_cast<u8>(v >> (8 * i)));
            }
        }
    }
    void be64(u64 v) {
        if (room(8)) {
            for (int i = 7; i >= 0; --i) {
                m_out.push_back(static_cast<u8>(v >> (8 * i)));
            }
        }
    }
    void le32(u32 v) {
        if (room(4)) {
            m_bytes.fixed32(v);
        }
    }
    void le64(u64 v) {
        if (room(8)) {
            m_bytes.fixed64(v);
        }
    }
    void varU(u64 v) {
        if (room(varUSize(v))) {
            m_bytes.varU(v);
        }
    }
    void varI(i64 v) { varU((static_cast<u64>(v) << 1) ^ static_cast<u64>(v >> 63)); }
    void bytes(std::span<const u8> data) {
        if (room(data.size())) {
            m_out.insert(m_out.end(), data.begin(), data.end());
        }
    }
    // varU 길이 + 바이트
    void string(std::string_view s) {
        if (room(varUSize(s.size()) + s.size())) {
            m_bytes.string(s);
        }
    }

    [[nodiscard]] bool error() const noexcept { return m_error; }
    [[nodiscard]] usize size() const noexcept { return m_out.size(); }
    [[nodiscard]] usize remaining() const noexcept { return m_error || m_out.size() > m_max ? 0 : m_max - m_out.size(); }
    [[nodiscard]] static constexpr usize varUSize(u64 v) noexcept {
        usize n = 1;
        while (v >= 0x80) {
            v >>= 7;
            ++n;
        }
        return n;
    }

private:
    [[nodiscard]] bool room(usize n) noexcept {
        if (m_error || n > remaining()) {
            m_error = true;
            return false;
        }
        return true;
    }

    std::vector<u8>& m_out;
    usize m_max;
    axiontela::ByteWriter m_bytes;
    bool m_error = false;
};

class PacketReader {
public:
    explicit PacketReader(std::span<const u8> data) noexcept : m_r(data) {}

    [[nodiscard]] u8 u8v() noexcept { return m_r.u8v(); }
    [[nodiscard]] u16 be16() noexcept {
        const u8* p = m_r.take(2);
        return p == nullptr ? u16{0} : static_cast<u16>((p[0] << 8) | p[1]);
    }
    [[nodiscard]] u32 be32() noexcept {
        const u8* p = m_r.take(4);
        if (p == nullptr) {
            return 0;
        }
        return (u32{p[0]} << 24) | (u32{p[1]} << 16) | (u32{p[2]} << 8) | u32{p[3]};
    }
    [[nodiscard]] u64 be64() noexcept {
        const u8* p = m_r.take(8);
        if (p == nullptr) {
            return 0;
        }
        u64 v = 0;
        for (int i = 0; i < 8; ++i) {
            v = (v << 8) | p[i];
        }
        return v;
    }
    [[nodiscard]] u32 le32() noexcept { return m_r.fixed32(); }
    [[nodiscard]] u64 le64() noexcept { return m_r.fixed64(); }
    [[nodiscard]] u64 varU() noexcept { return m_r.varU(); }
    // max 를 넘으면 오류
    [[nodiscard]] u64 varU(u64 max) noexcept {
        const u64 v = m_r.varU();
        if (v > max) {
            m_r.fail();
            return 0;
        }
        return v;
    }
    [[nodiscard]] i64 varI() noexcept { return m_r.varI(); }
    // n 바이트 (남은 것보다 많으면 오류 · 빈 span). 반환 span 은 입력 버퍼를 가리킨다
    [[nodiscard]] std::span<const u8> bytes(usize n) noexcept {
        const u8* p = m_r.take(n);
        return p == nullptr ? std::span<const u8>{} : std::span<const u8>(p, n);
    }
    [[nodiscard]] std::string_view string(usize maxBytes) noexcept { return m_r.string(maxBytes); }

    void fail() noexcept { m_r.fail(); }
    [[nodiscard]] bool error() const noexcept { return m_r.error(); }
    [[nodiscard]] bool atEnd() const noexcept { return m_r.atEnd(); }
    [[nodiscard]] usize remaining() const noexcept { return m_r.error() ? 0 : m_r.remaining(); }
    [[nodiscard]] usize position() const noexcept { return m_r.position(); }

private:
    axiontela::ByteReader m_r;
};

// ---- 순서 번호 (RFC 1982 serial number arithmetic) ----
// a 가 b 보다 "뒤" 인가: 차이가 범위의 절반 미만이면 앞으로 감긴 것으로 본다. 정확히 절반은 어느 쪽도 아니다 (false).
template <class U>
[[nodiscard]] constexpr bool sequenceGreaterThan(U a, U b) noexcept {
    static_assert(std::is_unsigned_v<U>);
    constexpr U half = static_cast<U>(U(~U{0}) / 2 + 1);
    return (a > b && static_cast<U>(a - b) < half) || (a < b && static_cast<U>(b - a) > half);
}
template <class U>
[[nodiscard]] constexpr bool sequenceLessThan(U a, U b) noexcept {
    return sequenceGreaterThan(b, a);
}
// b 에서 a 까지 앞으로 센 거리 (감김 포함, 부호 있음 — 반 범위 안에서 의미가 있다)
template <class U>
[[nodiscard]] constexpr i64 sequenceDifference(U a, U b) noexcept {
    using S = std::make_signed_t<U>;
    return static_cast<i64>(static_cast<S>(static_cast<U>(a - b)));
}

// ---- 체크섬 ----
// CRC-32 (IEEE 802.3, 반사, 다항식 0xEDB88320, 초기 0xFFFFFFFF, 끝 XOR 0xFFFFFFFF). "123456789" → 0xCBF43926.
// 여러 조각에 이어서: crc32(b, crc32(a)) == crc32(a ++ b)
[[nodiscard]] u32 crc32(std::span<const u8> data, u32 previous = 0) noexcept;

// ---- Nexoryta Packet v1 헤더 (docs/PROTOCOL_SPECIFICATION.md 2장) ----
//   0  u32 BE protocolId   응용이 고른 값 — 다르면 ProtocolMismatch (엉뚱한 트래픽을 일찍 버린다)
//   4  u8     version      = 1
//   5  u8     type         응용 정의
//   6  u8     flags        bit0 = CRC-32 꼬리 있음. 나머지 비트는 0 이어야 한다 (아니면 MalformedPacket)
//   7  u8     channel
//   8  u16 BE sequence
//   10 u16 BE payloadLength  정확히 남은 페이로드 길이와 같아야 한다 (덧붙은 바이트 · 모자람 거부)
//   12 ...    payload
//   끝 u32 BE crc32 (bit0 일 때) — 바이트 [0, 12 + payloadLength) 의 CRC-32
inline constexpr u8 kPacketVersion = 1;
inline constexpr usize kPacketHeaderSize = 12;
inline constexpr usize kPacketChecksumSize = 4;
inline constexpr u8 kPacketFlagChecksum = 0x01;
inline constexpr u8 kPacketKnownFlags = kPacketFlagChecksum;

struct PacketHeader {
    u32 protocolId = 0;
    u8 version = kPacketVersion;
    u8 type = 0;
    u8 flags = 0;
    ChannelId channel = 0;
    u16 sequence = 0;
    u16 payloadLength = 0;

    [[nodiscard]] bool hasChecksum() const noexcept { return (flags & kPacketFlagChecksum) != 0; }
};

struct PacketLimits {
    usize maxPacketSize = 1400; // 헤더 + 페이로드 + 체크섬
};

struct DecodedPacket {
    PacketHeader header;
    std::span<const u8> payload; // 입력 버퍼를 가리킨다 (입력이 살아 있는 동안만 유효)
};

// header.payloadLength 는 payload.size() 로 채운다. withChecksum 이면 flags bit0 을 켜고 꼬리를 붙인다.
// 상한 (limits.maxPacketSize · u16 길이) 을 넘으면 MessageTooLarge. out 은 지우고 새로 쓴다
[[nodiscard]] NetworkStatus encodePacket(PacketHeader header, std::span<const u8> payload, bool withChecksum,
                                         std::vector<u8>& out, const PacketLimits& limits = {});
// expectedProtocolId 가 있으면 다를 때 ProtocolMismatch. 버전 · 플래그 · 길이 · 체크섬이 틀리면 MalformedPacket
[[nodiscard]] NetworkResult<DecodedPacket> decodePacket(std::span<const u8> datagram,
                                                        std::optional<u32> expectedProtocolId,
                                                        const PacketLimits& limits = {});

} // namespace nexoryta
