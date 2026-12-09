#pragma once
// 네트워크 버퍼 (Buffer 모듈). 송수신 큐가 끝없이 자라지 않게 하는 상한 있는 버퍼 · 블록 풀 · 큐.
//
// 소유권 계약
//   BufferView (= std::span<const std::byte>)   비소유. 만든 쪽 버퍼가 살아 있고 바뀌지 않는 동안만 유효하다.
//                                               ByteBuffer 의 view() 는 다음 append · consume · clear 까지만 유효하다.
//   ByteBuffer                                  소유. 상한 (maxSize) 을 넘는 append 는 ResourceLimitExceeded — 일부만
//                                               붙이지 않는다 (원자적).
//   PooledBuffer                                BufferPool 의 블록 하나를 소유 (RAII). 풀은 모든 PooledBuffer 보다 오래
//                                               살아야 한다 (어기면 단언).
//   MessageQueue                                메시지 (바이트열) 의 FIFO. 개수 · 총 바이트 상한 → 넘으면 거절 (Backpressure).
//
// 스레드 안전: ByteBuffer · MessageQueue 는 없음 (한 스레드). BufferPool 은 acquire · 반환이 스레드 안전 (뮤텍스).

#include <deque>
#include <memory>
#include <mutex>
#include <span>
#include <string_view>
#include <vector>

#include <nexoryta/base/Error.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

using BufferView = std::span<const std::byte>;
using MutableBufferView = std::span<std::byte>;

// 문자열 · 정수 배열을 바이트 뷰로 (복사 없음)
[[nodiscard]] inline BufferView asBytes(std::string_view s) noexcept {
    return {reinterpret_cast<const std::byte*>(s.data()), s.size()};
}

class ByteBuffer {
public:
    explicit ByteBuffer(usize maxSize = usize{16} << 20) : m_max(maxSize) {}

    [[nodiscard]] NetworkStatus append(BufferView data);
    // 앞에서 n 바이트를 버린다 (n > size() 면 InvalidArgument). 앞쪽 공간은 절반을 넘으면 한 번에 당긴다
    [[nodiscard]] NetworkStatus consume(usize n);
    void clear() noexcept;
    // 쓰기 공간을 미리 잡는다 (상한까지)
    [[nodiscard]] NetworkStatus reserve(usize capacity);

    [[nodiscard]] BufferView view() const noexcept { return BufferView(m_data).subspan(m_offset); }
    [[nodiscard]] usize size() const noexcept { return m_data.size() - m_offset; }
    [[nodiscard]] bool empty() const noexcept { return size() == 0; }
    [[nodiscard]] usize maxSize() const noexcept { return m_max; }
    [[nodiscard]] usize remainingCapacity() const noexcept { return m_max - size(); }

private:
    std::vector<std::byte> m_data;
    usize m_offset = 0;
    usize m_max;
};

class BufferPool;

class PooledBuffer {
public:
    PooledBuffer() noexcept = default;
    ~PooledBuffer();
    PooledBuffer(PooledBuffer&& other) noexcept;
    PooledBuffer& operator=(PooledBuffer&& other) noexcept;
    PooledBuffer(const PooledBuffer&) = delete;
    PooledBuffer& operator=(const PooledBuffer&) = delete;

    [[nodiscard]] MutableBufferView data() noexcept { return {m_block, m_capacity}; }
    [[nodiscard]] BufferView view() const noexcept { return {m_block, m_size}; }
    [[nodiscard]] usize capacity() const noexcept { return m_capacity; }
    // 유효한 바이트 수 (data() 에 쓴 뒤 정한다). capacity 를 넘으면 InvalidArgument
    [[nodiscard]] NetworkStatus setSize(usize size);
    [[nodiscard]] usize size() const noexcept { return m_size; }
    [[nodiscard]] bool valid() const noexcept { return m_block != nullptr; }
    // 블록을 풀에 일찍 돌려준다
    void reset() noexcept;

private:
    friend class BufferPool;
    PooledBuffer(BufferPool* pool, std::byte* block, usize capacity) noexcept
        : m_pool(pool), m_block(block), m_capacity(capacity) {}

    BufferPool* m_pool = nullptr;
    std::byte* m_block = nullptr;
    usize m_capacity = 0;
    usize m_size = 0;
};

struct BufferPoolStats {
    usize blockSize = 0;
    usize maxBlocks = 0;
    usize inUse = 0;
    usize peakInUse = 0;
    u64 acquired = 0;
    u64 rejected = 0; // 상한 때문에 거절
};

// 같은 크기 블록의 풀 (Axiontela Pool 위). maxBlocks 를 넘으면 acquire 가 ResourceLimitExceeded — 메모리 상한
class BufferPool {
public:
    BufferPool(usize blockSize, usize maxBlocks);
    ~BufferPool(); // 빌려 간 블록이 남아 있으면 단언
    BufferPool(const BufferPool&) = delete;
    BufferPool& operator=(const BufferPool&) = delete;

    [[nodiscard]] NetworkResult<PooledBuffer> acquire();
    [[nodiscard]] BufferPoolStats stats() const;
    [[nodiscard]] usize blockSize() const noexcept { return m_blockSize; }

private:
    friend class PooledBuffer;
    void release(std::byte* block) noexcept;

    struct Impl;
    usize m_blockSize;
    usize m_maxBlocks;
    std::unique_ptr<Impl> m_impl;
};

struct MessageQueueLimits {
    usize maxMessages = 4096;
    usize maxBytes = usize{4} << 20;
};

// 메시지 FIFO. push 는 복사한다. 상한을 넘으면 ResourceLimitExceeded (큐는 그대로) — 호출자가 늦추거나 버린다
class MessageQueue {
public:
    explicit MessageQueue(MessageQueueLimits limits = {}) : m_limits(limits) {}

    [[nodiscard]] NetworkStatus push(BufferView message);
    [[nodiscard]] NetworkStatus push(std::vector<std::byte>&& message);
    // 맨 앞 메시지를 꺼낸다 (비었으면 빈 optional 대신 false)
    [[nodiscard]] bool pop(std::vector<std::byte>& out);
    [[nodiscard]] const std::vector<std::byte>* front() const noexcept { return m_items.empty() ? nullptr : &m_items.front(); }
    void clear() noexcept;

    [[nodiscard]] usize size() const noexcept { return m_items.size(); }
    [[nodiscard]] usize bytes() const noexcept { return m_bytes; }
    [[nodiscard]] bool empty() const noexcept { return m_items.empty(); }
    // 이 크기의 메시지를 지금 받을 수 있는가
    [[nodiscard]] bool canAccept(usize messageSize) const noexcept {
        return m_items.size() < m_limits.maxMessages && messageSize <= m_limits.maxBytes - m_bytes;
    }
    [[nodiscard]] const MessageQueueLimits& limits() const noexcept { return m_limits; }

private:
    MessageQueueLimits m_limits;
    std::deque<std::vector<std::byte>> m_items;
    usize m_bytes = 0;
};

// Scatter/Gather: 여러 조각을 하나의 연속 버퍼로 모은다 (헤더 + 본문을 따로 가진 채 보낼 때)
[[nodiscard]] usize totalSize(std::span<const BufferView> pieces) noexcept;
[[nodiscard]] NetworkStatus gather(std::span<const BufferView> pieces, ByteBuffer& out);

} // namespace nexoryta
