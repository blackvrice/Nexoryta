// 와이어 형식의 고정값 — 바뀌면 프로토콜 버전을 올려야 한다 (docs/PROTOCOL_SPECIFICATION.md).
#include <doctest/doctest.h>

#include <nexoryta/enet/EnetTransport.hpp>
#include <nexoryta/packet/Packet.hpp>
#include <nexoryta/transport/Transport.hpp>

#include <array>
#include <vector>

using namespace nexoryta;

TEST_CASE("golden: Nexoryta Packet v1 bytes") {
    PacketHeader h;
    h.protocolId = 0x4E585954;
    h.type = 0x10;
    h.channel = 1;
    h.sequence = 0x0102;
    const std::array<u8, 3> payload{0xAA, 0xBB, 0xCC};
    std::vector<u8> out;
    REQUIRE(encodePacket(h, payload, true, out));
    // protocolId BE · version · type · flags · channel · sequence BE · length BE · payload · CRC-32 BE (헤더+페이로드)
    std::vector<u8> expected{0x4E, 0x58, 0x59, 0x54, 0x01, 0x10, 0x01, 0x01, 0x01, 0x02, 0x00, 0x03, 0xAA, 0xBB, 0xCC};
    const u32 crc = crc32(expected);
    expected.push_back(static_cast<u8>(crc >> 24));
    expected.push_back(static_cast<u8>(crc >> 16));
    expected.push_back(static_cast<u8>(crc >> 8));
    expected.push_back(static_cast<u8>(crc));
    CHECK(out == expected);
    CHECK(crc == 0xD09C8754u); // zlib.crc32 로 따로 구한 값. 이 값이 바뀌면 CRC 정의 (IEEE 802.3, 반사, 초기 · 최종 0xFFFFFFFF) 가 바뀐 것
}

TEST_CASE("golden: legacy Genesyra transport constants") {
    const auto l = ChannelLayout::legacyThreeChannel();
    CHECK(l.size() == 3);
    CHECK(legacy::kControlChannel == 0);
    CHECK(legacy::kSnapshotChannel == 1);
    CHECK(legacy::kBulkChannel == 2);
    const EnetTransportOptions o;
    CHECK(o.timeoutLimit == 32);
    CHECK(o.timeoutMinimumMs == 5000);
    CHECK(o.timeoutMaximumMs == 15000);
    CHECK(o.connectTimeoutMs == 0);
    CHECK(o.maxClientPeers == 8);
    CHECK(o.incomingBandwidth == 0);
    CHECK(o.outgoingBandwidth == 0);
    CHECK_FALSE(o.checksum);
    CHECK(o.ignoreUdpConnectionReset);
    CHECK(EnetTransport::enetVersion() == 0x00010312u);
}
