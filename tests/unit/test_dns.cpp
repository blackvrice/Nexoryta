#include <doctest/doctest.h>

#include <nexoryta/dns/DnsResolver.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

using namespace nexoryta;
using namespace std::chrono_literals;

TEST_CASE("Dns: numeric literal fast path resolves IPv4 and IPv6 without OS lookup") {
    DnsResolver resolver;

    auto v4 = resolver.resolve("127.0.0.1");
    REQUIRE(v4);
    REQUIRE(v4->addresses.size() == 1);
    CHECK(v4->addresses[0] == IpAddress(IPv4Address::loopback()));
    CHECK_FALSE(v4->hasRealTtl);

    auto v6 = resolver.resolve("::1");
    REQUIRE(v6);
    REQUIRE(v6->addresses.size() == 1);
    CHECK(v6->addresses[0] == IpAddress(IPv6Address::loopback()));
}

TEST_CASE("Dns: resolve localhost synchronously and asynchronously") {
    DnsResolver resolver({.maxConcurrentLookups = 2});

    DnsQueryOptions opt;
    opt.family = AddressFamily::IPv4;
    auto syncRes = resolver.resolve("localhost", opt);
    REQUIRE(syncRes);
    REQUIRE_FALSE(syncRes->addresses.empty());
    CHECK(syncRes->addresses[0].isLoopback());
    CHECK_FALSE(syncRes->hasRealTtl);

    std::mutex m;
    std::condition_variable cv;
    bool done = false;
    NetworkResult<DnsResolveResult> asyncRes = makeNetworkError(NetworkErrorCode::Unknown, "init");

    auto handle = resolver.resolveAsync("localhost", opt, {}, [&](NetworkResult<DnsResolveResult> r) {
        {
            std::scoped_lock lock(m);
            asyncRes = std::move(r);
            done = true;
        }
        cv.notify_one();
    });
    REQUIRE(handle);

    std::unique_lock lock(m);
    REQUIRE(cv.wait_for(lock, 5s, [&] { return done; }));
    REQUIRE(asyncRes);
    CHECK_FALSE(asyncRes->addresses.empty());
}

TEST_CASE("Dns: reverse lookup on loopback and cancellation before queueing") {
    DnsResolver resolver;
    auto rev = resolver.reverseLookup(IPv4Address::loopback());
    REQUIRE(rev);
    CHECK_FALSE(rev->empty());

    CancellationSource cancel;
    cancel.cancel();
    auto r = resolver.resolve("localhost", {}, cancel.token());
    REQUIRE_FALSE(r);
    CHECK(r.error().code == NetworkErrorCode::Cancelled);

    auto ar = resolver.resolveAsync("localhost", {}, cancel.token(), [](auto) {});
    REQUIRE_FALSE(ar);
    CHECK(ar.error().code == NetworkErrorCode::Cancelled);
}
