#include <nexoryta/buffer/BufferPoolOptimized.hpp>

#include <algorithm>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

// ---- SharedBuffer ----

SharedBuffer SharedBuffer::copyFrom(BufferView data) {
    auto vec = std::make_shared<std::vector<std::byte>>(data.begin(), data.end());
    const usize sz = vec->size();
    return SharedBuffer(std::move(vec), 0, sz);
}

SharedBuffer SharedBuffer::fromVector(std::vector<std::byte>&& data) {
    const usize sz = data.size();
    auto vec = std::make_shared<std::vector<std::byte>>(std::move(data));
    return SharedBuffer(std::move(vec), 0, sz);
}

NetworkResult<SharedBuffer> SharedBuffer::slice(usize offset, usize length) const {
    if (offset > m_size || length > m_size - offset) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "SharedBuffer slice out of range");
    }
    return SharedBuffer(m_storage, m_offset + offset, length);
}

// ---- BufferChain ----

void BufferChain::append(SharedBuffer buf) {
    if (buf.empty()) {
        return;
    }
    m_totalBytes += buf.size();
    m_segments.push_back(std::move(buf));
}

void BufferChain::clear() noexcept {
    m_segments.clear();
    m_totalBytes = 0;
}

NetworkStatus BufferChain::consume(usize n) {
    if (n > m_totalBytes) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "BufferChain consume exceeds totalBytes");
    }
    usize remaining = n;
    while (remaining > 0 && !m_segments.empty()) {
        auto& front = m_segments.front();
        if (remaining >= front.size()) {
            remaining -= front.size();
            m_totalBytes -= front.size();
            m_segments.pop_front();
        } else {
            auto sliced = front.slice(remaining, front.size() - remaining);
            if (!sliced) {
                return std::unexpected(sliced.error());
            }
            front = std::move(*sliced);
            m_totalBytes -= remaining;
            remaining = 0;
        }
    }
    return {};
}

void BufferChain::fillViews(std::vector<BufferView>& out, usize maxSegments) const {
    out.clear();
    const usize count = std::min(m_segments.size(), maxSegments);
    out.reserve(count);
    for (usize i = 0; i < count; ++i) {
        out.push_back(m_segments[i].view());
    }
}

// ---- TieredBufferPool ----

TieredBufferPool::TieredBufferPool(usize globalBudgetBytes) : m_budgetBytes(globalBudgetBytes) {}

TieredBufferPool::~TieredBufferPool() = default;

usize TieredBufferPool::classIndexFor(usize bytes) noexcept {
    for (usize i = 0; i < kSizeClasses.size(); ++i) {
        if (bytes <= kSizeClasses[i]) {
            return i;
        }
    }
    return kSizeClasses.size();
}

NetworkResult<std::vector<std::byte>> TieredBufferPool::acquire(usize minBytes) {
    const usize idx = classIndexFor(minBytes);
    const usize allocSize = idx < kSizeClasses.size() ? kSizeClasses[idx] : minBytes;

    // 예산 확인 (CAS 루프로 원자적 증가)
    usize cur = m_inUseBytes.load(std::memory_order_relaxed);
    while (true) {
        if (allocSize > m_budgetBytes || cur > m_budgetBytes - allocSize) {
            m_rejections.fetch_add(1, std::memory_order_relaxed);
            return makeNetworkError(NetworkErrorCode::ResourceLimitExceeded, "TieredBufferPool memory budget exceeded");
        }
        if (m_inUseBytes.compare_exchange_weak(cur, cur + allocSize, std::memory_order_acq_rel,
                                               std::memory_order_relaxed)) {
            break;
        }
    }
    const usize newUse = cur + allocSize;
    usize peak = m_peakInUseBytes.load(std::memory_order_relaxed);
    while (newUse > peak && !m_peakInUseBytes.compare_exchange_weak(peak, newUse, std::memory_order_relaxed)) {}

    if (idx < kSizeClasses.size()) {
        std::scoped_lock lock(m_bins[idx].mutex);
        if (!m_bins[idx].freeList.empty()) {
            auto buf = std::move(m_bins[idx].freeList.back());
            m_bins[idx].freeList.pop_back();
            m_hits.fetch_add(1, std::memory_order_relaxed);
            buf.resize(minBytes);
            return buf;
        }
    }

    m_misses.fetch_add(1, std::memory_order_relaxed);
    m_totalAllocatedBytes.fetch_add(allocSize, std::memory_order_relaxed);
    std::vector<std::byte> buf;
    buf.reserve(allocSize);
    buf.resize(minBytes);
    return buf;
}

void TieredBufferPool::release(std::vector<std::byte>&& buf) noexcept {
    const usize cap = buf.capacity();
    const usize idx = classIndexFor(cap);
    const usize trackedSize = (idx < kSizeClasses.size() && cap == kSizeClasses[idx]) ? kSizeClasses[idx] : cap;
    if (trackedSize > 0) {
        usize cur = m_inUseBytes.load(std::memory_order_relaxed);
        while (cur >= trackedSize &&
               !m_inUseBytes.compare_exchange_weak(cur, cur - trackedSize, std::memory_order_acq_rel,
                                                   std::memory_order_relaxed)) {}
    }

    if (idx < kSizeClasses.size() && cap == kSizeClasses[idx]) {
        buf.clear();
        std::scoped_lock lock(m_bins[idx].mutex);
        if (m_bins[idx].freeList.size() < 256) {
            m_bins[idx].freeList.push_back(std::move(buf));
        }
    }
}

TieredPoolStats TieredBufferPool::stats() const noexcept {
    return TieredPoolStats{
        .totalAllocatedBytes = m_totalAllocatedBytes.load(std::memory_order_relaxed),
        .currentInUseBytes = m_inUseBytes.load(std::memory_order_relaxed),
        .peakInUseBytes = m_peakInUseBytes.load(std::memory_order_relaxed),
        .budgetBytes = m_budgetBytes,
        .poolHits = m_hits.load(std::memory_order_relaxed),
        .poolMisses = m_misses.load(std::memory_order_relaxed),
        .budgetRejections = m_rejections.load(std::memory_order_relaxed),
    };
}

// ---- Backpressure & Flow Control ----

NetworkStatus validateOverflowPolicy(OverflowPolicy policy, bool reliable) {
    if (reliable && (policy == OverflowPolicy::DropNewest || policy == OverflowPolicy::DropOldest)) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument,
                                "DropNewest/DropOldest overflow policy is forbidden on reliable ordered channels");
    }
    return {};
}

NetworkStatus WatermarkConfig::validate() const {
    if (maxQueueBytes == 0 || maxQueueMessages == 0) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "maxQueueBytes and maxQueueMessages must be > 0");
    }
    if (lowWatermarkBytes > highWatermarkBytes || highWatermarkBytes > maxQueueBytes) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument,
                                "watermarks must satisfy low <= high <= maxQueueBytes");
    }
    return {};
}

bool BackpressureController::updateQueuedBytes(usize currentBytes) noexcept {
    if (!m_readSuspended && currentBytes >= m_config.highWatermarkBytes) {
        m_readSuspended = true;
        return true;
    }
    if (m_readSuspended && currentBytes <= m_config.lowWatermarkBytes) {
        m_readSuspended = false;
        return true;
    }
    return false;
}

BoundedMessageQueue::BoundedMessageQueue(WatermarkConfig config, OverflowPolicy policy, bool reliable)
    : m_config(config), m_policy(policy), m_reliable(reliable), m_bp(config) {}

NetworkStatus BoundedMessageQueue::push(SharedBuffer message) {
    if (auto ok = validateOverflowPolicy(m_policy, m_reliable); !ok) {
        return ok;
    }
    const usize msgBytes = message.size();
    if (msgBytes > m_config.maxQueueBytes) {
        return makeNetworkError(NetworkErrorCode::MessageTooLarge, "message exceeds BoundedMessageQueue maxQueueBytes");
    }

    const auto hasRoom = [&]() {
        return m_items.size() < m_config.maxQueueMessages && msgBytes <= m_config.maxQueueBytes - m_bytes;
    };

    if (!hasRoom()) {
        switch (m_policy) {
        case OverflowPolicy::Reject:
            return makeNetworkError(NetworkErrorCode::ResourceLimitExceeded, "BoundedMessageQueue is full (Reject)");
        case OverflowPolicy::Wait:
            return makeNetworkError(NetworkErrorCode::WouldBlock, "BoundedMessageQueue is full (Wait)");
        case OverflowPolicy::DropNewest:
            ++m_dropped;
            return {};
        case OverflowPolicy::DropOldest:
            while (!hasRoom() && !m_items.empty()) {
                m_bytes -= m_items.front().size();
                m_items.pop_front();
                ++m_dropped;
            }
            if (!hasRoom()) {
                ++m_dropped;
                return {};
            }
            break;
        case OverflowPolicy::Disconnect:
            return makeNetworkError(NetworkErrorCode::ConnectionAborted,
                                    "BoundedMessageQueue overflow triggered Disconnect policy");
        }
    }

    m_bytes += msgBytes;
    m_items.push_back(std::move(message));
    m_bp.updateQueuedBytes(m_bytes);
    return {};
}

bool BoundedMessageQueue::pop(SharedBuffer& out) {
    if (m_items.empty()) {
        return false;
    }
    out = std::move(m_items.front());
    m_items.pop_front();
    m_bytes -= out.size();
    m_bp.updateQueuedBytes(m_bytes);
    return true;
}

} // namespace nexoryta
