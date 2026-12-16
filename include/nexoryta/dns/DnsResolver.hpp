#pragma once
// 범용 DNS 이름 해석 (Dns 모듈).
//
// 운영체제 표준 이름 해석 API (getaddrinfo / getnameinfo) 를 활용한다.
// - 운영체제 API 는 실제 DNS 레코드 TTL 을 제공하지 않으므로 임의의 TTL 을 가정하지 않는다 (hasRealTtl = false).
// - 비동기 해석은 제한된 작업자 수 (maxConcurrentLookups) 내에서 백그라운드 스레드로 실행되어 이벤트 루프를 차단하지 않는다.
// - 취소되거나 DnsResolver 가 파괴된 뒤에는 완료 콜백을 호출하지 않는다 (콜백 수명 보호).
// - 숫자 IP 문자열 ("127.0.0.1", "::1") 은 OS 조회 없이 빠르게 파싱할 수 있다.
//
// 스레드 안전: DnsResolver 의 resolve · resolveAsync · reverseLookup 은 스레드 안전하다.

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <nexoryta/address/Endpoint.hpp>
#include <nexoryta/address/IpAddress.hpp>
#include <nexoryta/base/Cancellation.hpp>
#include <nexoryta/base/Error.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

enum class DnsAddressOrder : u8 {
    SystemDefault = 0, // OS 가 돌려준 순서 유지
    PreferIPv4 = 1,
    PreferIPv6 = 2,
    Interleaved = 3,   // Happy Eyeballs 스타일 (IPv6, IPv4 교차)
};

struct DnsQueryOptions {
    AddressFamily family = AddressFamily::Unspecified;
    std::chrono::milliseconds timeout{5'000};
    DnsAddressOrder order = DnsAddressOrder::SystemDefault;
    bool allowNumericLiteralFastPath = true;
};

struct DnsResolveResult {
    std::vector<IpAddress> addresses;
    bool hasRealTtl = false; // OS getaddrinfo 는 실제 DNS TTL 을 제공하지 않는다
};

// 비동기 DNS 조회 핸들 (취소용)
class DnsLookupHandle {
public:
    DnsLookupHandle() noexcept = default;
    explicit DnsLookupHandle(std::shared_ptr<CancellationSource> source) noexcept : m_source(std::move(source)) {}

    void cancel() {
        if (m_source) {
            m_source->cancel();
        }
    }
    [[nodiscard]] bool isCancelled() const noexcept { return m_source != nullptr && m_source->isCancelled(); }
    [[nodiscard]] bool valid() const noexcept { return m_source != nullptr; }

private:
    std::shared_ptr<CancellationSource> m_source;
};

struct DnsResolverOptions {
    u32 maxConcurrentLookups = 4; // 차단형 OS Resolver 동시 실행 수 상한 (1..32)
    u32 maxQueuedLookups = 256;   // 대기 큐 상한 (초과 시 ResourceExhausted)
};

class DnsResolver {
public:
    explicit DnsResolver(DnsResolverOptions options = {});
    ~DnsResolver();

    DnsResolver(const DnsResolver&) = delete;
    DnsResolver& operator=(const DnsResolver&) = delete;

    // 동기 호스트 이름 해석
    [[nodiscard]] NetworkResult<DnsResolveResult> resolve(std::string_view hostname,
                                                          const DnsQueryOptions& options = {},
                                                          CancellationToken cancel = {});

    // 동기 호스트 이름 + 포트 → Endpoint 목록
    [[nodiscard]] NetworkResult<std::vector<Endpoint>> resolveEndpoints(std::string_view hostname, Port port,
                                                                        const DnsQueryOptions& options = {},
                                                                        CancellationToken cancel = {});

    // 동기 역방향 조회 (IP → 호스트 이름)
    [[nodiscard]] NetworkResult<std::string> reverseLookup(const IpAddress& address,
                                                           CancellationToken cancel = {});

    using ResolveCallback = std::function<void(NetworkResult<DnsResolveResult>)>;

    // 비동기 호스트 이름 해석. 콜백은 리졸버 워커 스레드에서 호출된다 (취소·종료 시 호출되지 않거나 Cancelled 로 1회 호출).
    [[nodiscard]] NetworkResult<DnsLookupHandle> resolveAsync(std::string hostname,
                                                              const DnsQueryOptions& options,
                                                              CancellationToken cancel,
                                                              ResolveCallback callback);

    [[nodiscard]] u32 maxConcurrentLookups() const noexcept;
    [[nodiscard]] usize pendingCount() const noexcept;

private:
    struct Impl;
    std::shared_ptr<Impl> m_impl;
};

} // namespace nexoryta
