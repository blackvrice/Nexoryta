#include <nexoryta/framing/Framing.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <limits>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

// ---- LengthPrefixedFramer ----

NetworkStatus LengthPrefixedFramer::encode(BufferView payload, ByteBuffer& out) const {
    if (payload.size() > m_limits.maxFrameSize) {
        return makeNetworkError(NetworkErrorCode::MessageTooLarge,
                                std::format("frame payload {} exceeds maxFrameSize {}", payload.size(),
                                            m_limits.maxFrameSize));
    }
    const usize hdrLen = headerSize();
    if (hdrLen == 2 && payload.size() > std::numeric_limits<u16>::max()) {
        return makeNetworkError(NetworkErrorCode::MessageTooLarge, "frame payload exceeds u16 length prefix");
    }
    if (hdrLen == 4 && payload.size() > std::numeric_limits<u32>::max()) {
        return makeNetworkError(NetworkErrorCode::MessageTooLarge, "frame payload exceeds u32 length prefix");
    }
    if (payload.size() > std::numeric_limits<usize>::max() - hdrLen ||
        hdrLen + payload.size() > out.remainingCapacity()) {
        return makeNetworkError(NetworkErrorCode::ResourceLimitExceeded, "output buffer cannot hold encoded frame");
    }

    std::array<std::byte, 4> hdr{};
    const u32 len = static_cast<u32>(payload.size());
    switch (m_format) {
    case LengthPrefixFormat::U16BE:
        hdr[0] = static_cast<std::byte>((len >> 8) & 0xFF);
        hdr[1] = static_cast<std::byte>(len & 0xFF);
        break;
    case LengthPrefixFormat::U16LE:
        hdr[0] = static_cast<std::byte>(len & 0xFF);
        hdr[1] = static_cast<std::byte>((len >> 8) & 0xFF);
        break;
    case LengthPrefixFormat::U32BE:
        hdr[0] = static_cast<std::byte>((len >> 24) & 0xFF);
        hdr[1] = static_cast<std::byte>((len >> 16) & 0xFF);
        hdr[2] = static_cast<std::byte>((len >> 8) & 0xFF);
        hdr[3] = static_cast<std::byte>(len & 0xFF);
        break;
    case LengthPrefixFormat::U32LE:
        hdr[0] = static_cast<std::byte>(len & 0xFF);
        hdr[1] = static_cast<std::byte>((len >> 8) & 0xFF);
        hdr[2] = static_cast<std::byte>((len >> 16) & 0xFF);
        hdr[3] = static_cast<std::byte>((len >> 24) & 0xFF);
        break;
    }

    if (auto ok = out.append(BufferView(hdr.data(), hdrLen)); !ok) {
        return ok;
    }
    return out.append(payload);
}

NetworkResult<FrameDecodeStatus> LengthPrefixedFramer::tryDecode(ByteBuffer& input,
                                                                 std::vector<std::byte>& payloadOut) const {
    const usize hdrLen = headerSize();
    const BufferView view = input.view();
    if (view.size() < hdrLen) {
        return FrameDecodeStatus::Incomplete;
    }

    u32 len = 0;
    const auto b = [&](usize i) { return static_cast<u32>(std::to_integer<u8>(view[i])); };
    switch (m_format) {
    case LengthPrefixFormat::U16BE: len = (b(0) << 8) | b(1); break;
    case LengthPrefixFormat::U16LE: len = b(0) | (b(1) << 8); break;
    case LengthPrefixFormat::U32BE: len = (b(0) << 24) | (b(1) << 16) | (b(2) << 8) | b(3); break;
    case LengthPrefixFormat::U32LE: len = b(0) | (b(1) << 8) | (b(2) << 16) | (b(3) << 24); break;
    }

    const usize payloadLen = static_cast<usize>(len);
    if (payloadLen > m_limits.maxFrameSize) {
        return makeNetworkError(NetworkErrorCode::MessageTooLarge,
                                std::format("declared frame length {} exceeds maxFrameSize {}", payloadLen,
                                            m_limits.maxFrameSize));
    }
    // 정수 오버플로 방지
    if (payloadLen > std::numeric_limits<usize>::max() - hdrLen) {
        return makeNetworkError(NetworkErrorCode::MalformedPacket, "frame length overflow");
    }
    const usize total = hdrLen + payloadLen;
    if (view.size() < total) {
        return FrameDecodeStatus::Incomplete;
    }

    payloadOut.assign(view.begin() + static_cast<std::ptrdiff_t>(hdrLen),
                      view.begin() + static_cast<std::ptrdiff_t>(total));
    if (auto ok = input.consume(total); !ok) {
        return std::unexpected(ok.error());
    }
    return FrameDecodeStatus::Complete;
}

// ---- FixedSizeFramer ----

NetworkStatus FixedSizeFramer::encode(BufferView payload, ByteBuffer& out) const {
    if (m_frameSize == 0) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "fixed frame size must be positive");
    }
    if (payload.size() != m_frameSize) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument,
                                std::format("fixed frame expects {} bytes, got {}", m_frameSize, payload.size()));
    }
    return out.append(payload);
}

NetworkResult<FrameDecodeStatus> FixedSizeFramer::tryDecode(ByteBuffer& input,
                                                            std::vector<std::byte>& payloadOut) const {
    if (m_frameSize == 0) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "fixed frame size must be positive");
    }
    const BufferView view = input.view();
    if (view.size() < m_frameSize) {
        return FrameDecodeStatus::Incomplete;
    }
    payloadOut.assign(view.begin(), view.begin() + static_cast<std::ptrdiff_t>(m_frameSize));
    if (auto ok = input.consume(m_frameSize); !ok) {
        return std::unexpected(ok.error());
    }
    return FrameDecodeStatus::Complete;
}

// ---- DelimiterFramer ----

DelimiterFramer::DelimiterFramer(std::vector<std::byte> delimiter, FrameLimits limits, bool includeDelimiter)
    : m_delimiter(std::move(delimiter)), m_limits(limits), m_includeDelimiter(includeDelimiter) {}

DelimiterFramer::DelimiterFramer(std::string_view delimiter, FrameLimits limits, bool includeDelimiter)
    : m_limits(limits), m_includeDelimiter(includeDelimiter) {
    m_delimiter.reserve(delimiter.size());
    for (char c : delimiter) {
        m_delimiter.push_back(static_cast<std::byte>(static_cast<u8>(c)));
    }
}

NetworkStatus DelimiterFramer::encode(BufferView payload, ByteBuffer& out) const {
    if (m_delimiter.empty()) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "delimiter must not be empty");
    }
    if (payload.size() > m_limits.maxFrameSize) {
        return makeNetworkError(NetworkErrorCode::MessageTooLarge, "delimiter frame exceeds maxFrameSize");
    }
    if (payload.size() + m_delimiter.size() > out.remainingCapacity()) {
        return makeNetworkError(NetworkErrorCode::ResourceLimitExceeded, "output buffer cannot hold delimiter frame");
    }
    if (auto ok = out.append(payload); !ok) {
        return ok;
    }
    return out.append(m_delimiter);
}

NetworkResult<FrameDecodeStatus> DelimiterFramer::tryDecode(ByteBuffer& input,
                                                            std::vector<std::byte>& payloadOut) const {
    if (m_delimiter.empty()) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "delimiter must not be empty");
    }
    const BufferView view = input.view();
    const usize searchLimit = std::min(view.size(), m_limits.maxFrameSize + m_delimiter.size());
    auto begin = view.begin();
    auto end = begin + static_cast<std::ptrdiff_t>(searchLimit);
    auto it = std::search(begin, end, m_delimiter.begin(), m_delimiter.end());
    if (it == end) {
        if (view.size() > m_limits.maxFrameSize) {
            return makeNetworkError(NetworkErrorCode::MessageTooLarge,
                                    "delimiter not found within maxFrameSize bytes");
        }
        return FrameDecodeStatus::Incomplete;
    }

    const usize payloadLen = static_cast<usize>(std::distance(begin, it));
    if (payloadLen > m_limits.maxFrameSize) {
        return makeNetworkError(NetworkErrorCode::MessageTooLarge, "delimiter frame exceeds maxFrameSize");
    }
    const usize consumeLen = payloadLen + m_delimiter.size();
    const usize copyLen = m_includeDelimiter ? consumeLen : payloadLen;
    payloadOut.assign(begin, begin + static_cast<std::ptrdiff_t>(copyLen));
    if (auto ok = input.consume(consumeLen); !ok) {
        return std::unexpected(ok.error());
    }
    return FrameDecodeStatus::Complete;
}

// ---- HeaderBasedFramer ----

HeaderBasedFramer::HeaderBasedFramer(usize headerSize, PayloadLengthExtractor extractor, FrameLimits limits,
                                     bool includeHeaderInOutput)
    : m_headerSize(headerSize), m_extractor(std::move(extractor)), m_limits(limits),
      m_includeHeaderInOutput(includeHeaderInOutput) {}

NetworkStatus HeaderBasedFramer::encode(BufferView fullFrame, ByteBuffer& out) const {
    if (m_headerSize == 0) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "headerSize must be positive");
    }
    if (fullFrame.size() < m_headerSize) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "frame smaller than headerSize");
    }
    if (fullFrame.size() > m_limits.maxFrameSize) {
        return makeNetworkError(NetworkErrorCode::MessageTooLarge, "frame exceeds maxFrameSize");
    }
    return out.append(fullFrame);
}

NetworkResult<FrameDecodeStatus> HeaderBasedFramer::tryDecode(ByteBuffer& input,
                                                              std::vector<std::byte>& payloadOut) const {
    if (m_headerSize == 0 || !m_extractor) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "invalid HeaderBasedFramer configuration");
    }
    const BufferView view = input.view();
    if (view.size() < m_headerSize) {
        return FrameDecodeStatus::Incomplete;
    }
    auto payloadLenRes = m_extractor(view.subspan(0, m_headerSize));
    if (!payloadLenRes) {
        return std::unexpected(payloadLenRes.error());
    }
    const usize payloadLen = *payloadLenRes;
    if (payloadLen > std::numeric_limits<usize>::max() - m_headerSize) {
        return makeNetworkError(NetworkErrorCode::MalformedPacket, "header-based frame length overflow");
    }
    const usize total = m_headerSize + payloadLen;
    if (total > m_limits.maxFrameSize) {
        return makeNetworkError(NetworkErrorCode::MessageTooLarge, "header-based frame exceeds maxFrameSize");
    }
    if (view.size() < total) {
        return FrameDecodeStatus::Incomplete;
    }
    const usize start = m_includeHeaderInOutput ? 0 : m_headerSize;
    payloadOut.assign(view.begin() + static_cast<std::ptrdiff_t>(start),
                      view.begin() + static_cast<std::ptrdiff_t>(total));
    if (auto ok = input.consume(total); !ok) {
        return std::unexpected(ok.error());
    }
    return FrameDecodeStatus::Complete;
}

// ---- FrameReader ----

NetworkStatus FrameReader::onEndOfStream() const {
    if (!m_buffer.empty()) {
        return makeNetworkError(NetworkErrorCode::MalformedPacket,
                                std::format("incomplete frame at end of stream ({} trailing bytes)", m_buffer.size()));
    }
    return {};
}

} // namespace nexoryta
