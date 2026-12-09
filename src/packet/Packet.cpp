#include <nexoryta/packet/Packet.hpp>

#include <array>
#include <format>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

namespace {

constexpr std::array<u32, 256> makeCrcTable() noexcept {
    std::array<u32, 256> t{};
    for (u32 i = 0; i < 256; ++i) {
        u32 c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1u) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        t[i] = c;
    }
    return t;
}
constexpr std::array<u32, 256> kCrcTable = makeCrcTable();

auto malformed(std::string message) {
    return makeNetworkError(NetworkErrorCode::MalformedPacket, std::move(message));
}

} // namespace

u32 crc32(std::span<const u8> data, u32 previous) noexcept {
    u32 c = previous ^ 0xFFFFFFFFu;
    for (const u8 b : data) {
        c = kCrcTable[(c ^ b) & 0xFFu] ^ (c >> 8);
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
