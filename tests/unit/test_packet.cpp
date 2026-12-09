#include <doctest/doctest.h>

#include <nexoryta/packet/Packet.hpp>

#include <string_view>
#include <vector>

using namespace nexoryta;

namespace {
std::span<const u8> u8s(std::string_view s) {
    return {reinterpret_cast<const u8*>(s.data()), s.size()};
}
} // namespace

TEST_CASE("Packet: writer and reader round trip big-endian and varints") {
    std::vector<u8> buf;
    PacketWriter w(buf, 64);
    w.u8v(0xAB);
    w.be16(0x1234);
    w.be32(0xDEADBEEF);
    w.be64(0x0102030405060708ull);
    w.varU(300);
    w.varI(-5);
    w.string("hi");
    REQUIRE_FALSE(w.error());
    CHECK(buf[1] == 0x12);
    CHECK(buf[2] == 0x34);

    PacketReader r(buf);
    CHECK(r.u8v() == 0xAB);
    CHECK(r.be16() == 0x1234);
    CHECK(r.be32() == 0xDEADBEEF);
    CHECK(r.be64() == 0x0102030405060708ull);
    CHECK(r.varU() == 300);
    CHECK(r.varI() == -5);
    CHECK(r.string(16) == "hi");
    CHECK(r.atEnd());
    CHECK_FALSE(r.error());
}

TEST_CASE("Packet: writer stops at the size limit and flags an error") {
    std::vector<u8> buf;
    PacketWriter w(buf, 3);
    w.be16(1);
    w.be16(2);
    CHECK(w.error());
    CHECK(buf.size() == 2);
}

TEST_CASE("Packet: reader fails on underflow and bounded varint") {
    const std::vector<u8> data{0x01};
    PacketReader r(data);
    (void)r.be32();
    CHECK(r.error());
    CHECK(r.remaining() == 0);
    const std::vector<u8> v{0xAC, 0x02}; // 300
    PacketReader r2(v);
    (void)r2.varU(299);
    CHECK(r2.error());
}

TEST_CASE("Sequence: RFC 1982 comparison across wrap") {
    CHECK(sequenceGreaterThan<u16>(1, 0));
    CHECK(sequenceGreaterThan<u16>(0, 65535));
    CHECK_FALSE(sequenceGreaterThan<u16>(65535, 0));
    CHECK(sequenceLessThan<u16>(65000, 10));
    CHECK(sequenceDifference<u16>(2, 65534) == 4);
    CHECK(sequenceDifference<u16>(65534, 2) == -4);
    CHECK_FALSE(sequenceGreaterThan<u16>(5, 5));
}

TEST_CASE("CRC-32: IEEE check value and incremental use") {
    CHECK(crc32(u8s("123456789")) == 0xCBF43926u);
    CHECK(crc32(u8s("")) == 0u);
    const u32 partial = crc32(u8s("1234"));
    CHECK(crc32(u8s("56789"), partial) == 0xCBF43926u);
}

TEST_CASE("Packet v1: encode and decode with checksum") {
    PacketHeader h;
    h.protocolId = 0x4E585954; // "NXYT"
    h.type = 7;
    h.channel = 2;
    h.sequence = 65535;
    std::vector<u8> out;
    REQUIRE(encodePacket(h, u8s("payload"), true, out));
    CHECK(out.size() == kPacketHeaderSize + 7 + kPacketChecksumSize);
    CHECK(out[0] == 0x4E);
    CHECK(out[4] == kPacketVersion);
    CHECK(out[6] == kPacketFlagChecksum);

    auto d = decodePacket(out, 0x4E585954u);
    REQUIRE(d);
    CHECK(d->header.type == 7);
    CHECK(d->header.channel == 2);
    CHECK(d->header.sequence == 65535);
    CHECK(d->header.payloadLength == 7);
    CHECK(std::string_view(reinterpret_cast<const char*>(d->payload.data()), d->payload.size()) == "payload");
}

TEST_CASE("Packet v1: decode rejects mismatched protocol and corruption") {
    PacketHeader h;
    h.protocolId = 42;
    std::vector<u8> out;
    REQUIRE(encodePacket(h, u8s("abc"), true, out));
    auto wrong = decodePacket(out, 43u);
    REQUIRE_FALSE(wrong);
    CHECK(wrong.error().code == NetworkErrorCode::ProtocolMismatch);

    auto flipped = out;
    flipped[kPacketHeaderSize] ^= 0x01;
    auto bad = decodePacket(flipped, 42u);
    REQUIRE_FALSE(bad);
    CHECK(bad.error().code == NetworkErrorCode::MalformedPacket);

    auto shortened = out;
    shortened.pop_back();
    CHECK_FALSE(decodePacket(shortened, std::nullopt).has_value());

    auto badVersion = out;
    badVersion[4] = 2;
    CHECK_FALSE(decodePacket(badVersion, std::nullopt).has_value());

    auto unknownFlag = out;
    unknownFlag[6] |= 0x80;
    CHECK_FALSE(decodePacket(unknownFlag, std::nullopt).has_value());
}

TEST_CASE("Packet v1: size limit applies to encode and decode") {
    PacketLimits lim{32};
    std::vector<u8> payload(32 - kPacketHeaderSize, 0x11);
    std::vector<u8> out;
    REQUIRE(encodePacket({}, payload, false, out, lim));
    CHECK(out.size() == 32);
    payload.push_back(0);
    auto big = encodePacket({}, payload, false, out, lim);
    REQUIRE_FALSE(big);
    CHECK(big.error().code == NetworkErrorCode::MessageTooLarge);
    std::vector<u8> fine;
    REQUIRE(encodePacket({}, std::span<const u8>(payload).first(20), false, fine));
    CHECK_FALSE(decodePacket(fine, std::nullopt, PacketLimits{16}).has_value());
}
