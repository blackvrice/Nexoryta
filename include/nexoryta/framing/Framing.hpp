#pragma once
// 스트림 메시지 경계 처리 (Framing 모듈).
//
// TCP 같은 바이트 스트림에서 메시지 경계를 복원한다. 객체 직렬화는 담당하지 않으며 바이트 프레임만 다룬다.
// 모든 디코더는 외부 입력을 신뢰하지 않으며 다음 상황을 안전하게 처리한다:
//   - 헤더가 여러 receive 에 걸쳐 분할 도착
//   - 하나의 receive 에 여러 프레임이 붙어 도착
//   - 본문이 부분적으로 도착
//   - 잘못된 길이 필드 · 정수 오버플로 · maxFrameSize 초과 → MessageTooLarge / MalformedPacket
//   - 연결 종료 (EOF) 시 버퍼에 남은 미완성 프레임 검증
//
// 스레드 안전: 없음 (연결당 한 스레드).

#include <functional>
#include <span>
#include <string_view>
#include <vector>

#include <nexoryta/base/Error.hpp>
#include <nexoryta/buffer/Buffer.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

struct FrameLimits {
    usize maxFrameSize = usize{1} << 20; // 1 MiB 기본 상한
};

enum class FrameDecodeStatus : u8 {
    Complete = 0,   // 프레임 하나를 완전히 꺼냄
    Incomplete = 1, // 바이트가 더 필요함
};

enum class LengthPrefixFormat : u8 {
    U16BE = 0,
    U16LE = 1,
    U32BE = 2,
    U32LE = 3,
};

// 범용 프레임 코덱 인터페이스 (ByteBuffer 기반 증분 디코딩)
class IFramer {
public:
    virtual ~IFramer() = default;

    // payload 를 프레임 형식으로 인코드하여 out 뒤에 붙인다
    [[nodiscard]] virtual NetworkStatus encode(BufferView payload, ByteBuffer& out) const = 0;

    // input 앞에서 프레임 하나를 꺼내 payloadOut 에 쓴다 (input 에서 소비).
    // Complete: 프레임 꺼냄, Incomplete: 더 많은 바이트 필요, 오류: 잘못된 프레임 (MessageTooLarge · MalformedPacket)
    [[nodiscard]] virtual NetworkResult<FrameDecodeStatus> tryDecode(ByteBuffer& input,
                                                                     std::vector<std::byte>& payloadOut) const = 0;
};

// 1) 길이 접두 프레임 (u16/u32, BE/LE)
class LengthPrefixedFramer final : public IFramer {
public:
    explicit LengthPrefixedFramer(LengthPrefixFormat format = LengthPrefixFormat::U32BE,
                                  FrameLimits limits = {}) noexcept
        : m_format(format), m_limits(limits) {}

    [[nodiscard]] usize headerSize() const noexcept {
        return (m_format == LengthPrefixFormat::U16BE || m_format == LengthPrefixFormat::U16LE) ? 2 : 4;
    }

    [[nodiscard]] NetworkStatus encode(BufferView payload, ByteBuffer& out) const override;
    [[nodiscard]] NetworkResult<FrameDecodeStatus> tryDecode(ByteBuffer& input,
                                                             std::vector<std::byte>& payloadOut) const override;

private:
    LengthPrefixFormat m_format;
    FrameLimits m_limits;
};

// 2) 고정 크기 프레임
class FixedSizeFramer final : public IFramer {
public:
    explicit FixedSizeFramer(usize frameSize) noexcept : m_frameSize(frameSize) {}

    [[nodiscard]] usize frameSize() const noexcept { return m_frameSize; }

    [[nodiscard]] NetworkStatus encode(BufferView payload, ByteBuffer& out) const override;
    [[nodiscard]] NetworkResult<FrameDecodeStatus> tryDecode(ByteBuffer& input,
                                                             std::vector<std::byte>& payloadOut) const override;

private:
    usize m_frameSize;
};

// 3) 구분자 기반 프레임 (예: "\r\n", "\n")
class DelimiterFramer final : public IFramer {
public:
    explicit DelimiterFramer(std::vector<std::byte> delimiter, FrameLimits limits = {},
                             bool includeDelimiter = false);
    explicit DelimiterFramer(std::string_view delimiter, FrameLimits limits = {}, bool includeDelimiter = false);

    [[nodiscard]] NetworkStatus encode(BufferView payload, ByteBuffer& out) const override;
    [[nodiscard]] NetworkResult<FrameDecodeStatus> tryDecode(ByteBuffer& input,
                                                             std::vector<std::byte>& payloadOut) const override;

private:
    std::vector<std::byte> m_delimiter;
    FrameLimits m_limits;
    bool m_includeDelimiter = false;
};

// 4) 사용자 헤더 기반 프레임 (고정 헤더 크기 + 헤더에서 페이로드 길이를 뽑는 함수)
class HeaderBasedFramer final : public IFramer {
public:
    using PayloadLengthExtractor = std::function<NetworkResult<usize>(BufferView header)>;

    HeaderBasedFramer(usize headerSize, PayloadLengthExtractor extractor, FrameLimits limits = {},
                      bool includeHeaderInOutput = true);

    // 헤더 포함 전체 프레임을 이미 구성한 payload 를 그대로 기록 (크기 검증)
    [[nodiscard]] NetworkStatus encode(BufferView fullFrame, ByteBuffer& out) const override;
    [[nodiscard]] NetworkResult<FrameDecodeStatus> tryDecode(ByteBuffer& input,
                                                             std::vector<std::byte>& payloadOut) const override;

private:
    usize m_headerSize;
    PayloadLengthExtractor m_extractor;
    FrameLimits m_limits;
    bool m_includeHeaderInOutput = true;
};

// 증분 프레임 리더: 수신 바이트를 feed() 로 누적하고 nextFrame() 으로 하나씩 꺼낸다
class FrameReader {
public:
    FrameReader(const IFramer& framer, usize maxBufferBytes = usize{4} << 20)
        : m_framer(&framer), m_buffer(maxBufferBytes) {}

    [[nodiscard]] NetworkStatus feed(BufferView incoming) { return m_buffer.append(incoming); }
    [[nodiscard]] NetworkResult<FrameDecodeStatus> nextFrame(std::vector<std::byte>& out) {
        return m_framer->tryDecode(m_buffer, out);
    }

    // 연결 종료(EOF) 시 호출: 미완성 프레임 바이트가 남아 있으면 MalformedPacket 반환
    [[nodiscard]] NetworkStatus onEndOfStream() const;

    [[nodiscard]] usize bufferedBytes() const noexcept { return m_buffer.size(); }
    void clear() noexcept { m_buffer.clear(); }

private:
    const IFramer* m_framer;
    ByteBuffer m_buffer;
};

// 프레임 라이터: 여러 프레임을 출력 ByteBuffer 에 인코드한다
class FrameWriter {
public:
    FrameWriter(const IFramer& framer, usize maxBufferBytes = usize{4} << 20)
        : m_framer(&framer), m_buffer(maxBufferBytes) {}

    [[nodiscard]] NetworkStatus writeFrame(BufferView payload) { return m_framer->encode(payload, m_buffer); }
    [[nodiscard]] BufferView pending() const noexcept { return m_buffer.view(); }
    [[nodiscard]] NetworkStatus consume(usize bytes) { return m_buffer.consume(bytes); }
    [[nodiscard]] bool empty() const noexcept { return m_buffer.empty(); }
    void clear() noexcept { m_buffer.clear(); }

private:
    const IFramer* m_framer;
    ByteBuffer m_buffer;
};

} // namespace nexoryta
