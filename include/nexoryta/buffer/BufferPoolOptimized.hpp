#pragma once
// 고성능 버퍼 시스템 & Backpressure (Buffer 모듈 확장, v0.3.0).
//
// - SharedBuffer: 참조 카운트 공유 불변 버퍼 (스레드 간 복사 없이 전달, 비동기 송신 완료 전 안전 수명 보장).
// - BufferChain: 여러 SharedBuffer / BufferView 조각의 Scatter/Gather 체인.
// - TieredBufferPool: 용량 클래스별 풀 (256B · 1KB · 4KB · 16KB · 64KB) + Thread-local 캐시 + 전역 AllocationBudget.
// - BackpressureController & BoundedMessageQueue: High/Low Watermark 히스테리시스 + OverflowPolicy.

#include <array>
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

#include <nexoryta/base/Error.hpp>
#include <nexoryta/buffer/Buffer.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

// 참조 카운트 불변 공유 버퍼 (스레드 간 안전한 전달 및 부분 슬라이싱)
class SharedBuffer {
public:
    SharedBuffer() noexcept = default;

    [[nodiscard]] static SharedBuffer copyFrom(BufferView data);
    [[nodiscard]] static SharedBuffer fromVector(std::vector<std::byte>&& data);

    [[nodiscard]] BufferView view() const noexcept {
        if (!m_storage) {
            return {};
        }
        return BufferView(m_storage->data() + m_offset, m_size);
    }
    [[nodiscard]] usize size() const noexcept { return m_size; }
    [[nodiscard]] bool empty() const noexcept { return m_size == 0; }
    [[nodiscard]] long useCount() const noexcept { return m_storage.use_count(); }

    // 복사 없이 부분 뷰를 만든다 (참조 카운트 공유)
    [[nodiscard]] NetworkResult<SharedBuffer> slice(usize offset, usize length) const;

private:
    SharedBuffer(std::shared_ptr<const std::vector<std::byte>> storage, usize offset, usize size) noexcept
        : m_storage(std::move(storage)), m_offset(offset), m_size(size) {}

    std::shared_ptr<const std::vector<std::byte>> m_storage;
    usize m_offset = 0;
    usize m_size = 0;
};

// Scatter/Gather 버퍼 체인 (복사 없이 여러 SharedBuffer 를 연결)
class BufferChain {
public:
    void append(SharedBuffer buf);
    void clear() noexcept;
    // 앞쪽에서 n 바이트를 소비한다 (복사 없이 오프셋 이동 및 빈 조각 제거)
    [[nodiscard]] NetworkStatus consume(usize n);

    [[nodiscard]] usize totalBytes() const noexcept { return m_totalBytes; }
    [[nodiscard]] usize segmentCount() const noexcept { return m_segments.size(); }
    [[nodiscard]] bool empty() const noexcept { return m_totalBytes == 0; }

    // Socket::sendBuffers 에 바로 넘길 수 있는 뷰 목록을 채운다
    void fillViews(std::vector<BufferView>& out, usize maxSegments = 64) const;

private:
    std::deque<SharedBuffer> m_segments;
    usize m_totalBytes = 0;
};

// 용량 클래스별 버퍼 풀 + 전역 메모리 예산
struct TieredPoolStats {
    usize totalAllocatedBytes = 0;
    usize currentInUseBytes = 0;
    usize peakInUseBytes = 0;
    usize budgetBytes = 0;
    u64 poolHits = 0;
    u64 poolMisses = 0;
    u64 budgetRejections = 0;
};

class TieredBufferPool {
public:
    static constexpr std::array<usize, 5> kSizeClasses{256, 1024, 4096, 16384, 65536};

    explicit TieredBufferPool(usize globalBudgetBytes = usize{64} << 20);
    ~TieredBufferPool();

    TieredBufferPool(const TieredBufferPool&) = delete;
    TieredBufferPool& operator=(const TieredBufferPool&) = delete;

    // 요청 크기 이상인 가장 작은 클래스 블록을 반환 (64KB 초과는 예산 내에서 힙 할당)
    [[nodiscard]] NetworkResult<std::vector<std::byte>> acquire(usize minBytes);
    void release(std::vector<std::byte>&& buf) noexcept;

    [[nodiscard]] TieredPoolStats stats() const noexcept;
    [[nodiscard]] usize budgetBytes() const noexcept { return m_budgetBytes; }

private:
    struct ClassBin {
        std::mutex mutex;
        std::vector<std::vector<std::byte>> freeList;
    };

    [[nodiscard]] static usize classIndexFor(usize bytes) noexcept;

    usize m_budgetBytes;
    std::array<ClassBin, kSizeClasses.size()> m_bins;
    std::atomic<usize> m_inUseBytes{0};
    std::atomic<usize> m_peakInUseBytes{0};
    std::atomic<usize> m_totalAllocatedBytes{0};
    std::atomic<u64> m_hits{0};
    std::atomic<u64> m_misses{0};
    std::atomic<u64> m_rejections{0};
};

// ---- Backpressure & Flow Control ----

enum class OverflowPolicy : u8 {
    Reject = 0,     // ResourceLimitExceeded 반환 (신뢰 전송 기본)
    Wait = 1,       // 호출자가 대기/재시도 (WouldBlock)
    DropNewest = 2, // 비신뢰 전용: 새로 들어온 메시지 폐기
    DropOldest = 3, // 비신뢰 전용: 가장 오래된 메시지 폐기 후 삽입
    Disconnect = 4, // 느린 소비자 연결 종료 신호
};

// 신뢰성 · 순서가 중요한 채널에서는 DropNewest / DropOldest 를 허용하지 않는다
[[nodiscard]] NetworkStatus validateOverflowPolicy(OverflowPolicy policy, bool reliable);

struct WatermarkConfig {
    usize highWatermarkBytes = usize{2} << 20; // 읽기 일시 중단 임계값
    usize lowWatermarkBytes = usize{512} << 10; // 읽기 재개 임계값
    usize maxQueueBytes = usize{4} << 20;      // 절대 상한
    usize maxQueueMessages = 4096;

    [[nodiscard]] NetworkStatus validate() const;
};

// 히스테리시스 기반 읽기 중단/재개 Backpressure 컨트롤러
class BackpressureController {
public:
    explicit BackpressureController(WatermarkConfig config = {}) noexcept : m_config(config) {}

    // 큐 바이트가 변할 때 호출 → 읽기 중단 상태가 바뀌었으면 true 반환
    bool updateQueuedBytes(usize currentBytes) noexcept;

    [[nodiscard]] bool isReadSuspended() const noexcept { return m_readSuspended; }
    [[nodiscard]] const WatermarkConfig& config() const noexcept { return m_config; }

private:
    WatermarkConfig m_config;
    bool m_readSuspended = false;
};

// OverflowPolicy 와 Watermark 를 지원하는 유계 메시지 큐
class BoundedMessageQueue {
public:
    BoundedMessageQueue(WatermarkConfig config, OverflowPolicy policy, bool reliable);

    [[nodiscard]] NetworkStatus push(SharedBuffer message);
    [[nodiscard]] bool pop(SharedBuffer& out);

    [[nodiscard]] usize size() const noexcept { return m_items.size(); }
    [[nodiscard]] usize bytes() const noexcept { return m_bytes; }
    [[nodiscard]] bool empty() const noexcept { return m_items.empty(); }
    [[nodiscard]] bool isReadSuspended() const noexcept { return m_bp.isReadSuspended(); }
    [[nodiscard]] u64 droppedCount() const noexcept { return m_dropped; }

private:
    WatermarkConfig m_config;
    OverflowPolicy m_policy;
    bool m_reliable;
    BackpressureController m_bp;
    std::deque<SharedBuffer> m_items;
    usize m_bytes = 0;
    u64 m_dropped = 0;
};

} // namespace nexoryta
