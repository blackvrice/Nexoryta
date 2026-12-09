#include <nexoryta/buffer/Buffer.hpp>

#include <axiontela/diagnostics/Assert.hpp>
#include <axiontela/memory/Pool.hpp>

#include <algorithm>
#include <cstring>
#include <format>
#include <utility>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

namespace {
auto limitError(std::string what, usize want, usize limit) {
    return makeNetworkError(NetworkErrorCode::ResourceLimitExceeded,
                            std::format("{}: {} bytes would exceed the limit of {}", what, want, limit));
}
} // namespace

// ---- ByteBuffer ----

NetworkStatus ByteBuffer::append(BufferView data) {
    if (data.size() > remainingCapacity()) {
        return limitError("ByteBuffer append", size() + data.size(), m_max);
    }
    if (m_offset > 0 && m_data.size() + data.size() > m_data.capacity() && m_offset >= m_data.size() / 2) {
        // 앞쪽 버린 공간을 다시 쓴다 (재할당 대신)
        m_data.erase(m_data.begin(), m_data.begin() + static_cast<std::ptrdiff_t>(m_offset));
        m_offset = 0;
    }
    m_data.insert(m_data.end(), data.begin(), data.end());
    return {};
}

NetworkStatus ByteBuffer::consume(usize n) {
    if (n > size()) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument,
                                std::format("consume {} bytes from a buffer of {}", n, size()));
    }
    m_offset += n;
    if (m_offset == m_data.size()) {
        m_data.clear();
        m_offset = 0;
    } else if (m_offset > m_data.size() / 2 && m_offset > 4096) {
        m_data.erase(m_data.begin(), m_data.begin() + static_cast<std::ptrdiff_t>(m_offset));
        m_offset = 0;
    }
    return {};
}

void ByteBuffer::clear() noexcept {
    m_data.clear();
    m_offset = 0;
}

NetworkStatus ByteBuffer::reserve(usize capacity) {
    if (capacity > m_max) {
        return limitError("ByteBuffer reserve", capacity, m_max);
    }
    m_data.reserve(capacity + m_offset);
    return {};
}

// ---- BufferPool ----

struct BufferPool::Impl {
    explicit Impl(usize blockSize) : pool(blockSize, alignof(std::max_align_t), 64) {}
    mutable std::mutex mutex;
    axiontela::Pool pool; // 스레드 안전하지 않다 — mutex 로 감싼다
    BufferPoolStats stats;
};

BufferPool::BufferPool(usize blockSize, usize maxBlocks)
    : m_blockSize(std::max<usize>(blockSize, sizeof(void*))), m_maxBlocks(maxBlocks),
      m_impl(std::make_unique<Impl>(m_blockSize)) {
    m_impl->stats.blockSize = m_blockSize;
    m_impl->stats.maxBlocks = maxBlocks;
}

BufferPool::~BufferPool() {
    AXIONTELA_ASSERT(m_impl->stats.inUse == 0, "BufferPool destroyed while PooledBuffers are still alive");
}

NetworkResult<PooledBuffer> BufferPool::acquire() {
    const std::lock_guard lock(m_impl->mutex);
    auto& st = m_impl->stats;
    if (st.inUse >= m_maxBlocks) {
        ++st.rejected;
        return makeNetworkError(NetworkErrorCode::ResourceLimitExceeded,
                                std::format("BufferPool exhausted ({} blocks of {} bytes)", m_maxBlocks, m_blockSize));
    }
    void* p = m_impl->pool.allocate();
    if (p == nullptr) {
        return makeNetworkError(NetworkErrorCode::OutOfMemory, "BufferPool allocation failed");
    }
    ++st.inUse;
    ++st.acquired;
    st.peakInUse = std::max(st.peakInUse, st.inUse);
    return PooledBuffer(this, static_cast<std::byte*>(p), m_blockSize);
}

BufferPoolStats BufferPool::stats() const {
    const std::lock_guard lock(m_impl->mutex);
    return m_impl->stats;
}

void BufferPool::release(std::byte* block) noexcept {
    const std::lock_guard lock(m_impl->mutex);
    m_impl->pool.deallocate(block);
    --m_impl->stats.inUse;
}

// ---- PooledBuffer ----

PooledBuffer::~PooledBuffer() {
    reset();
}

PooledBuffer::PooledBuffer(PooledBuffer&& other) noexcept
    : m_pool(std::exchange(other.m_pool, nullptr)), m_block(std::exchange(other.m_block, nullptr)),
      m_capacity(std::exchange(other.m_capacity, 0)), m_size(std::exchange(other.m_size, 0)) {}

PooledBuffer& PooledBuffer::operator=(PooledBuffer&& other) noexcept {
    if (this != &other) {
        reset();
        m_pool = std::exchange(other.m_pool, nullptr);
        m_block = std::exchange(other.m_block, nullptr);
        m_capacity = std::exchange(other.m_capacity, 0);
        m_size = std::exchange(other.m_size, 0);
    }
    return *this;
}

NetworkStatus PooledBuffer::setSize(usize size) {
    if (size > m_capacity) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument,
                                std::format("size {} exceeds the block capacity {}", size, m_capacity));
    }
    m_size = size;
    return {};
}

void PooledBuffer::reset() noexcept {
    if (m_block != nullptr) {
        m_pool->release(m_block);
        m_block = nullptr;
        m_pool = nullptr;
        m_capacity = 0;
        m_size = 0;
    }
}

// ---- MessageQueue ----

NetworkStatus MessageQueue::push(BufferView message) {
    return push(std::vector<std::byte>(message.begin(), message.end()));
}

NetworkStatus MessageQueue::push(std::vector<std::byte>&& message) {
    if (!canAccept(message.size())) {
        return makeNetworkError(NetworkErrorCode::ResourceLimitExceeded,
                                std::format("MessageQueue full ({} messages, {} bytes; limits {} / {})", m_items.size(),
                                            m_bytes, m_limits.maxMessages, m_limits.maxBytes));
    }
    m_bytes += message.size();
    m_items.push_back(std::move(message));
    return {};
}

bool MessageQueue::pop(std::vector<std::byte>& out) {
    if (m_items.empty()) {
        return false;
    }
    out = std::move(m_items.front());
    m_items.pop_front();
    m_bytes -= out.size();
    return true;
}

void MessageQueue::clear() noexcept {
    m_items.clear();
    m_bytes = 0;
}

// ---- Scatter/Gather ----

usize totalSize(std::span<const BufferView> pieces) noexcept {
    usize n = 0;
    for (const auto& p : pieces) {
        n += p.size();
    }
    return n;
}

NetworkStatus gather(std::span<const BufferView> pieces, ByteBuffer& out) {
    const usize n = totalSize(pieces);
    if (n > out.remainingCapacity()) {
        return limitError("gather", out.size() + n, out.maxSize());
    }
    for (const auto& p : pieces) {
        if (auto ok = out.append(p); !ok) {
            return ok;
        }
    }
    return {};
}

} // namespace nexoryta
