#include <doctest/doctest.h>

#include <nexoryta/base/Error.hpp>
#include <nexoryta/base/Ids.hpp>
#include <nexoryta/base/Options.hpp>
#include <nexoryta/base/Statistics.hpp>

#include <unordered_set>

using namespace nexoryta;

TEST_CASE("Error: every code has a distinct name") {
    std::unordered_set<std::string_view> names;
    for (u16 c = 0; c <= static_cast<u16>(kLastNetworkErrorCode); ++c) {
        const auto name = networkErrorCodeName(static_cast<NetworkErrorCode>(c));
        CHECK_FALSE(name.empty());
        CHECK(names.insert(name).second);
    }
}

TEST_CASE("Error: describe includes code, message and context") {
    const NetworkResult<int> r = makeNetworkError(NetworkErrorCode::Timeout, "no answer", "10.0.0.1:7777");
    REQUIRE_FALSE(r.has_value());
    const std::string text = r.error().describe();
    CHECK(text.find("no answer") != std::string::npos);
    CHECK(text.find("10.0.0.1:7777") != std::string::npos);
}

TEST_CASE("Error: transient and connection-loss classification") {
    CHECK(isTransient(NetworkErrorCode::WouldBlock));
    CHECK(isTransient(NetworkErrorCode::Timeout));
    CHECK_FALSE(isTransient(NetworkErrorCode::InvalidArgument));
    CHECK(isConnectionLoss(NetworkErrorCode::ConnectionReset));
    CHECK_FALSE(isConnectionLoss(NetworkErrorCode::WouldBlock));
}

TEST_CASE("Error: converts to an Axiontela result") {
    NetworkResult<int> bad = makeNetworkError(NetworkErrorCode::InvalidArgument, "x");
    auto a = toAxiontelaResult(std::move(bad));
    CHECK_FALSE(a.has_value());
    NetworkResult<int> good = 5;
    auto b = toAxiontelaResult(std::move(good));
    REQUIRE(b.has_value());
    CHECK(*b == 5);
}

TEST_CASE("Ids: default is invalid, values compare and hash") {
    ConnectionId none;
    CHECK_FALSE(none.isValid());
    CHECK_FALSE(static_cast<bool>(none));
    ConnectionId a{3}, b{3}, c{4};
    CHECK(a == b);
    CHECK(a < c);
    CHECK(std::hash<ConnectionId>{}(a) == std::hash<ConnectionId>{}(b));
}

TEST_CASE("Options: default limits validate, contradictions do not") {
    NetworkLimits l;
    CHECK(l.validate().has_value());
    l.maxConnectionsPerAddress = l.maxConnections + 1;
    CHECK_FALSE(l.validate().has_value());
    l = {};
    l.maxPacketSize = l.maxMessageSize + 1;
    CHECK_FALSE(l.validate().has_value());
    l = {};
    l.maxConnections = 0;
    CHECK_FALSE(l.validate().has_value());
}

TEST_CASE("Statistics: timestamp conversions and monotonic now") {
    const auto t = NetworkTimestamp::fromMilliseconds(1.5);
    CHECK(t.microseconds == 1500);
    CHECK(t.milliseconds() == doctest::Approx(1.5));
    const auto a = networkNow();
    const auto b = networkNow();
    CHECK(a <= b);
}

#include <nexoryta/base/Cancellation.hpp>

TEST_CASE("Base: CancellationSource, CancellationToken and Deadline") {
    CancellationSource src;
    auto tok = src.token();
    CHECK(tok.canBeCancelled());
    CHECK_FALSE(tok.isCancelled());

    int calls = 0;
    auto reg = tok.onCancel([&] { ++calls; });
    src.cancel();
    src.cancel(); // 중복 호출 안전
    CHECK(tok.isCancelled());
    CHECK(calls == 1);

    // 이미 취소된 토큰에 등록하면 즉시 실행
    int lateCalls = 0;
    (void)tok.onCancel([&] { ++lateCalls; });
    CHECK(lateCalls == 1);

    // Deadline
    const auto now = NetworkTimestamp::fromMilliseconds(1000.0);
    const auto dl = Deadline::after(std::chrono::milliseconds{250}, now);
    CHECK_FALSE(dl.isExpired(now));
    CHECK(dl.remaining(now) == std::chrono::milliseconds{250});
    CHECK(dl.isExpired(NetworkTimestamp::fromMilliseconds(1250.0)));
    CHECK(dl.remaining(NetworkTimestamp::fromMilliseconds(1300.0)) == std::chrono::milliseconds{0});
}
