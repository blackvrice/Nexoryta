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
