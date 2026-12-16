#include <doctest/doctest.h>

#include <nexoryta/buffer/Buffer.hpp>

#include <array>
#include <thread>
#include <vector>

using namespace nexoryta;

TEST_CASE("ByteBuffer: append, consume and limit") {
    ByteBuffer b(8);
    REQUIRE(b.append(asBytes("abcd")));
    CHECK(b.size() == 4);
    REQUIRE(b.consume(2));
    CHECK(b.size() == 2);
    CHECK(static_cast<char>(b.view()[0]) == 'c');
    REQUIRE(b.append(asBytes("efghij")));
    CHECK(b.size() == 8);
    auto over = b.append(asBytes("k"));
    REQUIRE_FALSE(over);
    CHECK(over.error().code == NetworkErrorCode::ResourceLimitExceeded);
    CHECK(b.size() == 8); // 실패한 append 는 아무것도 바꾸지 않는다
    CHECK_FALSE(b.consume(9).has_value());
    b.clear();
    CHECK(b.empty());
}

TEST_CASE("BufferPool: acquire up to the limit, release on destruction") {
    BufferPool pool(256, 2);
    {
        auto a = pool.acquire();
        auto b = pool.acquire();
        REQUIRE(a);
        REQUIRE(b);
        CHECK(a->capacity() == 256);
        auto c = pool.acquire();
        REQUIRE_FALSE(c);
        CHECK(c.error().code == NetworkErrorCode::ResourceLimitExceeded);
        CHECK(pool.stats().inUse == 2);
        REQUIRE(a->setSize(100));
        CHECK(a->view().size() == 100);
        CHECK_FALSE(a->setSize(257).has_value());
    }
    const auto s = pool.stats();
    CHECK(s.inUse == 0);
    CHECK(s.peakInUse == 2);
    CHECK(s.acquired == 2);
    CHECK(s.rejected == 1);
}

TEST_CASE("BufferPool: move keeps exactly one owner") {
    BufferPool pool(64, 1);
    auto a = pool.acquire();
    REQUIRE(a);
    PooledBuffer moved = std::move(*a);
    CHECK(moved.valid());
    CHECK_FALSE(a->valid());
    moved.reset();
    CHECK(pool.stats().inUse == 0);
    CHECK(pool.acquire().has_value());
}

TEST_CASE("BufferPool: concurrent acquire and release stay consistent") {
    BufferPool pool(128, 16);
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 2000; ++i) {
                auto b = pool.acquire();
                if (b) {
                    b->data()[0] = std::byte{1};
                }
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    const auto s = pool.stats();
    CHECK(s.inUse == 0);
    CHECK(s.peakInUse <= 16);
    CHECK(s.acquired + s.rejected == 8000);
}

TEST_CASE("MessageQueue: FIFO with message and byte limits") {
    MessageQueue q(MessageQueueLimits{3, 10});
    REQUIRE(q.push(asBytes("aaaa")));
    REQUIRE(q.push(asBytes("bbbb")));
    CHECK_FALSE(q.canAccept(3));
    auto over = q.push(asBytes("ccc"));
    REQUIRE_FALSE(over);
    CHECK(over.error().code == NetworkErrorCode::ResourceLimitExceeded);
    REQUIRE(q.push(asBytes("cc")));
    CHECK_FALSE(q.push(asBytes("")).has_value()); // 개수 상한
    std::vector<std::byte> out;
    REQUIRE(q.pop(out));
    CHECK(out.size() == 4);
    CHECK(static_cast<char>(out[0]) == 'a');
    CHECK(q.bytes() == 6);
    q.clear();
    CHECK_FALSE(q.pop(out));
}

TEST_CASE("Buffer: gather concatenates pieces within the limit") {
    const std::array<BufferView, 3> pieces{asBytes("ab"), asBytes(""), asBytes("cde")};
    CHECK(totalSize(pieces) == 5);
    ByteBuffer out(5);
    REQUIRE(gather(pieces, out));
    CHECK(out.size() == 5);
    ByteBuffer small(4);
    CHECK_FALSE(gather(pieces, small).has_value());
    CHECK(small.empty());
}

#include <nexoryta/buffer/BufferPoolOptimized.hpp>

TEST_CASE("Buffer: SharedBuffer slice, BufferChain and TieredBufferPool") {
    auto sb = SharedBuffer::copyFrom(asBytes("hello world"));
    CHECK(sb.size() == 11);
    auto sub = sb.slice(6, 5);
    REQUIRE(sub);
    CHECK(sub->size() == 5);
    CHECK(sb.useCount() == 2); // 복사 없이 공유

    BufferChain chain;
    chain.append(SharedBuffer::copyFrom(asBytes("abc")));
    chain.append(SharedBuffer::copyFrom(asBytes("defgh")));
    CHECK(chain.totalBytes() == 8);
    CHECK(chain.segmentCount() == 2);
    REQUIRE(chain.consume(4));
    CHECK(chain.totalBytes() == 4);
    CHECK(chain.segmentCount() == 1);

    TieredBufferPool pool(16 * 1024);
    auto b1 = pool.acquire(100);
    REQUIRE(b1);
    CHECK(b1->capacity() == 256);
    pool.release(std::move(*b1));
    auto b2 = pool.acquire(100);
    REQUIRE(b2);
    CHECK(pool.stats().poolHits == 1);
    pool.release(std::move(*b2));

    // 예산 초과 거부
    auto tooBig = pool.acquire(32 * 1024);
    REQUIRE_FALSE(tooBig);
    CHECK(tooBig.error().code == NetworkErrorCode::ResourceLimitExceeded);
}

TEST_CASE("Buffer: BackpressureController hysteresis and BoundedMessageQueue overflow policies") {
    WatermarkConfig cfg{.highWatermarkBytes = 100, .lowWatermarkBytes = 40, .maxQueueBytes = 120, .maxQueueMessages = 4};
    REQUIRE(cfg.validate());

    // 신뢰 채널에 DropNewest / DropOldest 금지
    CHECK_FALSE(validateOverflowPolicy(OverflowPolicy::DropNewest, true));
    CHECK_FALSE(validateOverflowPolicy(OverflowPolicy::DropOldest, true));
    CHECK(validateOverflowPolicy(OverflowPolicy::Reject, true));
    CHECK(validateOverflowPolicy(OverflowPolicy::DropOldest, false));

    BoundedMessageQueue q(cfg, OverflowPolicy::DropOldest, false);
    std::vector<std::byte> chunk(50, std::byte{1});
    REQUIRE(q.push(SharedBuffer::copyFrom(chunk)));
    CHECK_FALSE(q.isReadSuspended());
    REQUIRE(q.push(SharedBuffer::copyFrom(chunk))); // 100 >= highWatermark
    CHECK(q.isReadSuspended());
    // 3번째 (150 > 120) -> DropOldest 로 1개 폐기 후 삽입
    REQUIRE(q.push(SharedBuffer::copyFrom(chunk)));
    CHECK(q.droppedCount() == 1);

    SharedBuffer out;
    REQUIRE(q.pop(out)); // 남은 50 > lowWatermark(40) -> 아직 중단 유지
    CHECK(q.isReadSuspended());
    REQUIRE(q.pop(out)); // 남은 0 <= lowWatermark(40) -> 읽기 재개
    CHECK_FALSE(q.isReadSuspended());
}
