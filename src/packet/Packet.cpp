#include <nexoryta/packet/Packet.hpp>

#include <array>
#include <format>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

namespace {

// Slicing-by-8 CRC-32 테이블 (IEEE 802.3, 다항식 0xEDB88320, 반사, 초기 0xFFFFFFFF, 끝 XOR 0xFFFFFFFF)
// 기존 1바이트 테이블 룩업과 비트 단위 100% 동일한 결과를 내면서 처리량을 수 배 가속한다.
constexpr std::array<std::array<u32, 256>, 8> makeCrcTables() noexcept {
    std::array<std::array<u32, 256>, 8> t{};
    for (u32 i = 0; i < 256; ++i) {
        u32 c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1u) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        t[0][i] = c;
    }
    for (usize slice = 1; slice < 8; ++slice) {
        for (u32 i = 0; i < 256; ++i) {
            t[slice][i] = (t[slice - 1][i] >> 8) ^ t[0][t[slice - 1][i] & 0xFFu];
        }
    }
    return t;
}
constexpr std::array<std::array<u32, 256>, 8> kCrcTables = makeCrcTables();

auto malformed(std::string message) {
    return makeNetworkError(NetworkErrorCode::MalformedPacket, std::move(message));
}

} // namespace

u32 crc32(std::span<const u8> data, u32 previous) noexcept {
    u32 c = previous ^ 0xFFFFFFFFu;
    const u8* p = data.data();
    usize n = data.size();

    // 8바이트씩 Slicing-by-8 처리
    while (n >= 8) {
        const u32 lo = static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) | (static_cast<u32>(p[2]) << 16) |
                       (static_cast<u32>(p[3]) << 24);
        const u32 hi = static_cast<u32>(p[4]) | (static_cast<u32>(p[5]) << 8) | (static_cast<u32>(p[6]) << 16) |
                       (static_cast<u32>(p[7]) << 24);
        const u32 one = c ^ lo;
        c = kCrcTables[7][one & 0xFFu] ^ kCrcTables[6][(one >> 8) & 0xFFu] ^ kCrcTables[5][(one >> 16) & 0xFFu] ^
            kCrcTables[4][(one >> 24) & 0xFFu] ^ kCrcTables[3][hi & 0xFFu] ^ kCrcTables[2][(hi >> 8) & 0xFFu] ^
            kCrcTables[1][(hi >> 16) & 0xFFu] ^ kCrcTables[0][(hi >> 24) & 0xFFu];
        p += 8;
        n -= 8;
    }
    while (n > 0) {
        c = kCrcTables[0][(c ^ *p++) & 0xFFu] ^ (c >> 8);
        --n;
    }
    return c ^ 0xFFFFFFFFu;
}

NetworkStatus encodePacket(PacketHeader header, std::span<const u8> payload, bool withChecksum, std::vector<u8>& out,
                           const PacketLimits& limits) {
    const usize total = kPacketHeaderSize + payload.size() + (withChecksum ? kPacketChecksumSize : 0);
    if (payload.size() > 0xFFFF || total > limits.maxPacketSize) {
        return makeNetworkError(NetworkErrorCode::MessageTooLarge,
                                std::format("packet of {} bytes exceeds the limit {}", total, limits.maxPacketSize));
    }
    if ((header.flags & ~kPacketKnownFlags) != 0) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "unknown packet flags set");
    }
    header.version = kPacketVersion;
    header.payloadLength = static_cast<u16>(payload.size());
    header.flags = static_cast<u8>(withChecksum ? (header.flags | kPacketFlagChecksum) : (header.flags & ~kPacketFlagChecksum));
    out.clear();
    out.reserve(total);
    PacketWriter w(out, total);
    w.be32(header.protocolId);
    w.u8v(header.version);
    w.u8v(header.type);
    w.u8v(header.flags);
    w.u8v(header.channel);
    w.be16(header.sequence);
    w.be16(header.payloadLength);
    w.bytes(payload);
    if (withChecksum) {
        w.be32(crc32(out));
    }
    if (w.error()) {
        return makeNetworkError(NetworkErrorCode::Unknown, "packet writer overflow (internal size mismatch)");
    }
    return {};
}

NetworkResult<DecodedPacket> decodePacket(std::span<const u8> datagram, std::optional<u32> expectedProtocolId,
                                          const PacketLimits& limits) {
    if (datagram.size() > limits.maxPacketSize) {
        return makeNetworkError(NetworkErrorCode::MessageTooLarge,
                                std::format("packet of {} bytes exceeds the limit {}", datagram.size(), limits.maxPacketSize));
    }
    if (datagram.size() < kPacketHeaderSize) {
        return malformed(std::format("packet of {} bytes is shorter than the {}-byte header", datagram.size(),
                                     kPacketHeaderSize));
    }
    PacketReader r(datagram);
    DecodedPacket d;
    d.header.protocolId = r.be32();
    d.header.version = r.u8v();
    d.header.type = r.u8v();
    d.header.flags = r.u8v();
    d.header.channel = r.u8v();
    d.header.sequence = r.be16();
    d.header.payloadLength = r.be16();
    if (expectedProtocolId && d.header.protocolId != *expectedProtocolId) {
        return makeNetworkError(NetworkErrorCode::ProtocolMismatch,
                                std::format("protocol id {:#010x} (expected {:#010x})", d.header.protocolId, *expectedProtocolId));
    }
    if (d.header.version != kPacketVersion) {
        return makeNetworkError(NetworkErrorCode::ProtocolMismatch,
                                std::format("packet version {} (supported: {})", d.header.version, kPacketVersion));
    }
    if ((d.header.flags & ~kPacketKnownFlags) != 0) {
        return malformed(std::format("reserved packet flags set ({:#04x})", d.header.flags));
    }
    const usize trailer = d.header.hasChecksum() ? kPacketChecksumSize : 0;
    // 길이는 할당 전에 실제 남은 바이트와 맞춘다
    if (usize{d.header.payloadLength} + trailer != r.remaining()) {
        return malformed(std::format("payload length {} does not match the {} bytes that follow", d.header.payloadLength,
                                     r.remaining()));
    }
    d.payload = r.bytes(d.header.payloadLength);
    if (d.header.hasChecksum()) {
        const usize covered = kPacketHeaderSize + d.header.payloadLength;
        const u32 stored = r.be32();
        if (crc32(datagram.first(covered)) != stored) {
            return malformed("packet checksum mismatch");
        }
    }
    if (r.error() || !r.atEnd()) {
        return malformed("packet read past the end");
    }
    return d;
}

} // namespace nexoryta
