#include <doctest/doctest.h>

#include <nexoryta/framing/Framing.hpp>

#include <array>
#include <cstring>
#include <string>
#include <vector>

using namespace nexoryta;

namespace {
std::string toStr(const std::vector<std::byte>& v) {
    return std::string(reinterpret_cast<const char*>(v.data()), v.size());
}
} // namespace

TEST_CASE("Framing: LengthPrefixed handles split header, partial body and multiple frames") {
    LengthPrefixedFramer framer(LengthPrefixFormat::U32BE, {.maxFrameSize = 1024});
    FrameWriter writer(framer);
    REQUIRE(writer.writeFrame(asBytes("alpha")));
    REQUIRE(writer.writeFrame(asBytes("beta-message")));
    REQUIRE(writer.writeFrame(asBytes(""))); // 빈 페이로드 허용

    const auto wire = writer.pending();
    std::vector<std::byte> copy(wire.begin(), wire.end());

    FrameReader reader(framer);
    std::vector<std::string> decoded;
    std::vector<std::byte> frame;

    // 1바이트씩 공급 (헤더 분할 + 본문 분할 극한 테스트)
    for (usize i = 0; i < copy.size(); ++i) {
        REQUIRE(reader.feed(BufferView(&copy[i], 1)));
        while (true) {
            auto st = reader.nextFrame(frame);
            REQUIRE(st);
            if (*st == FrameDecodeStatus::Incomplete) {
                break;
            }
            decoded.push_back(toStr(frame));
        }
    }
    REQUIRE(reader.onEndOfStream());
    REQUIRE(decoded.size() == 3);
    CHECK(decoded[0] == "alpha");
    CHECK(decoded[1] == "beta-message");
    CHECK(decoded[2] == "");
}

TEST_CASE("Framing: LengthPrefixed rejects oversized length and incomplete EOF") {
    LengthPrefixedFramer framer(LengthPrefixFormat::U32BE, {.maxFrameSize = 64});
    FrameReader reader(framer);

    // 길이 0xFFFFFFFF (최대 크기 초과 & 오버플로 방어)
    const std::array<std::byte, 4> badHdr{std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF}};
    REQUIRE(reader.feed(badHdr));
    std::vector<std::byte> out;
    auto st = reader.nextFrame(out);
    REQUIRE_FALSE(st);
    CHECK(st.error().code == NetworkErrorCode::MessageTooLarge);

    // 미완성 프레임 EOF 검사
    reader.clear();
    const std::array<std::byte, 6> partial{std::byte{0}, std::byte{0}, std::byte{0}, std::byte{10},
                                           std::byte{'a'}, std::byte{'b'}};
    REQUIRE(reader.feed(partial));
    auto inc = reader.nextFrame(out);
    REQUIRE(inc);
    CHECK(*inc == FrameDecodeStatus::Incomplete);
    auto eof = reader.onEndOfStream();
    REQUIRE_FALSE(eof);
    CHECK(eof.error().code == NetworkErrorCode::MalformedPacket);
}

TEST_CASE("Framing: DelimiterFramer and FixedSizeFramer and HeaderBasedFramer") {
    DelimiterFramer delim("\r\n", {.maxFrameSize = 32});
    FrameWriter dw(delim);
    REQUIRE(dw.writeFrame(asBytes("PING")));
    REQUIRE(dw.writeFrame(asBytes("PONG")));

    FrameReader dr(delim);
    REQUIRE(dr.feed(dw.pending()));
    std::vector<std::byte> out;
    REQUIRE(*dr.nextFrame(out) == FrameDecodeStatus::Complete);
    CHECK(toStr(out) == "PING");
    REQUIRE(*dr.nextFrame(out) == FrameDecodeStatus::Complete);
    CHECK(toStr(out) == "PONG");
    REQUIRE(*dr.nextFrame(out) == FrameDecodeStatus::Incomplete);
    REQUIRE(dr.onEndOfStream());

    // 최대 크기 초과 구분자 없음 → 거부
    std::string tooLong(40, 'x');
    REQUIRE(dr.feed(asBytes(tooLong)));
    auto bad = dr.nextFrame(out);
    REQUIRE_FALSE(bad);
    CHECK(bad.error().code == NetworkErrorCode::MessageTooLarge);

    // FixedSizeFramer
    FixedSizeFramer fixed(4);
    FrameWriter fw(fixed);
    REQUIRE(fw.writeFrame(asBytes("ABCD")));
    REQUIRE_FALSE(fw.writeFrame(asBytes("AB")));
    FrameReader fr(fixed);
    REQUIRE(fr.feed(fw.pending()));
    REQUIRE(*fr.nextFrame(out) == FrameDecodeStatus::Complete);
    CHECK(toStr(out) == "ABCD");

    // HeaderBasedFramer (2바이트 헤더: [type, payloadLen])
    HeaderBasedFramer headerFramer(
        2,
        [](BufferView hdr) -> NetworkResult<usize> {
            return static_cast<usize>(std::to_integer<u8>(hdr[1]));
        },
        {.maxFrameSize = 128}, false);
    ByteBuffer hb;
    const std::array<std::byte, 5> raw{std::byte{0x01}, std::byte{0x03}, std::byte{'o'}, std::byte{'k'}, std::byte{'!'}};
    REQUIRE(headerFramer.encode(raw, hb));
    REQUIRE(*headerFramer.tryDecode(hb, out) == FrameDecodeStatus::Complete);
    CHECK(toStr(out) == "ok!");
}
