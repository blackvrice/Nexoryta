#include <nexoryta/dns/DnsResolver.hpp>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <format>
#include <mutex>
#include <thread>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

namespace {

#if defined(_WIN32)
struct DnsWinsockInit {
    int err = 0;
    DnsWinsockInit() {
        WSADATA data{};
        err = ::WSAStartup(MAKEWORD(2, 2), &data);
    }
    ~DnsWinsockInit() {
        if (err == 0) {
            ::WSACleanup();
        }
    }
};

NetworkStatus ensureDnsRuntime() {
    static DnsWinsockInit init;
    if (init.err != 0) {
        return makeNetworkError(NetworkErrorCode::NotInitialized, "WSAStartup failed in DNS resolver", {}, init.err);
    }
    return {};
}
#else
NetworkStatus ensureDnsRuntime() { return {}; }
#endif

void orderAddresses(std::vector<IpAddress>& list, DnsAddressOrder order) {
    if (list.size() <= 1 || order == DnsAddressOrder::SystemDefault) {
        return;
    }
    std::vector<IpAddress> v4;
    std::vector<IpAddress> v6;
    for (const auto& a : list) {
        if (a.isV4()) {
            v4.push_back(a);
        } else {
            v6.push_back(a);
        }
    }
    list.clear();
    if (order == DnsAddressOrder::PreferIPv4) {
        list.insert(list.end(), v4.begin(), v4.end());
        list.insert(list.end(), v6.begin(), v6.end());
    } else if (order == DnsAddressOrder::PreferIPv6) {
        list.insert(list.end(), v6.begin(), v6.end());
        list.insert(list.end(), v4.begin(), v4.end());
    } else if (order == DnsAddressOrder::Interleaved) {
        const usize n = std::max(v6.size(), v4.size());
        for (usize i = 0; i < n; ++i) {
            if (i < v6.size()) {
                list.push_back(v6[i]);
            }
            if (i < v4.size()) {
                list.push_back(v4[i]);
            }
        }
    }
}

NetworkResult<DnsResolveResult> executeResolveOs(std::string_view hostname, const DnsQueryOptions& options) {
    if (hostname.empty()) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "hostname must not be empty");
    }

    // 숫자 IP 리터럴 빠른 경로 (OS DNS 호출 없이 파싱)
    if (options.allowNumericLiteralFastPath) {
        if (auto ip = IpAddress::parse(hostname); ip) {
            if (options.family == AddressFamily::Unspecified || ip->family() == options.family) {
                DnsResolveResult res;
                res.addresses.push_back(*ip);
                res.hasRealTtl = false;
                return res;
            }
            return makeNetworkError(NetworkErrorCode::AddressFamilyNotSupported,
                                    "numeric IP address family does not match requested family",
                                    std::string(hostname));
        }
    }

    if (auto ok = ensureDnsRuntime(); !ok) {
        return std::unexpected(ok.error());
    }

    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    switch (options.family) {
    case AddressFamily::IPv4: hints.ai_family = AF_INET; break;
    case AddressFamily::IPv6: hints.ai_family = AF_INET6; break;
    case AddressFamily::Unspecified: hints.ai_family = AF_UNSPEC; break;
    }

    std::string hostStr(hostname);
    addrinfo* raw = nullptr;
    const int rc = ::getaddrinfo(hostStr.c_str(), nullptr, &hints, &raw);
    if (rc != 0) {
        return makeNetworkError(NetworkErrorCode::AddressResolutionFailed,
                                std::format("getaddrinfo failed ({})", rc), hostStr, rc);
    }

    std::unique_ptr<addrinfo, decltype(&::freeaddrinfo)> guard(raw, &::freeaddrinfo);
    DnsResolveResult result;
    result.hasRealTtl = false;

    for (addrinfo* p = raw; p != nullptr; p = p->ai_next) {
        IpAddress addr;
        if (p->ai_family == AF_INET && p->ai_addrlen >= sizeof(sockaddr_in)) {
            const auto* sin = reinterpret_cast<const sockaddr_in*>(p->ai_addr);
            IPv4Address::Bytes b{};
            std::memcpy(b.data(), &sin->sin_addr, 4);
            addr = IPv4Address(b);
        } else if (p->ai_family == AF_INET6 && p->ai_addrlen >= sizeof(sockaddr_in6)) {
            const auto* sin6 = reinterpret_cast<const sockaddr_in6*>(p->ai_addr);
            IPv6Address::Bytes b{};
            std::memcpy(b.data(), &sin6->sin6_addr, 16);
            addr = IPv6Address(b, static_cast<u32>(sin6->sin6_scope_id));
        } else {
            continue;
        }
        // 중복 주소 제거
        if (std::find(result.addresses.begin(), result.addresses.end(), addr) == result.addresses.end()) {
            result.addresses.push_back(addr);
        }
    }

    if (result.addresses.empty()) {
        return makeNetworkError(NetworkErrorCode::AddressResolutionFailed, "no usable addresses returned", hostStr);
    }

    orderAddresses(result.addresses, options.order);
    return result;
}

} // namespace

struct DnsResolver::Impl {
    struct Job {
        std::string hostname;
        DnsQueryOptions options;
        CancellationToken externalCancel;
        std::shared_ptr<CancellationSource> handleSource;
        Deadline deadline;
        ResolveCallback callback;
    };

    u32 maxWorkers = 4;
    u32 maxQueued = 256;
    mutable std::mutex mutex;
    std::condition_variable cv;
    std::deque<Job> queue;
    std::vector<std::thread> workers;
    bool stopping = false;

    explicit Impl(DnsResolverOptions opt)
        : maxWorkers(std::clamp(opt.maxConcurrentLookups, 1u, 32u)),
          maxQueued(std::max(opt.maxQueuedLookups, 1u)) {}

    void ensureWorkersLocked() {
        if (!workers.empty()) {
            return;
        }
        workers.reserve(maxWorkers);
        for (u32 i = 0; i < maxWorkers; ++i) {
            workers.emplace_back([this] { workerLoop(); });
        }
    }

    void workerLoop() {
        while (true) {
            Job job;
            {
                std::unique_lock lock(mutex);
                cv.wait(lock, [this] { return stopping || !queue.empty(); });
                if (stopping && queue.empty()) {
                    return;
                }
                job = std::move(queue.front());
                queue.pop_front();
            }

            const auto isCancelled = [&]() {
                return job.externalCancel.isCancelled() ||
                       (job.handleSource && job.handleSource->isCancelled());
            };

            if (isCancelled()) {
                continue; // 취소된 작업은 콜백을 호출하지 않는다
            }
            if (job.deadline.isExpired()) {
                if (job.callback && !isCancelled()) {
                    job.callback(makeNetworkError(NetworkErrorCode::Timeout, "DNS lookup timed out before execution",
                                                  job.hostname));
                }
                continue;
            }

            auto res = executeResolveOs(job.hostname, job.options);

            // 실행 완료 후 취소·종료 상태 재확인 (파괴된 객체나 취소된 호출자에게 전달 방지)
            bool isStopping = false;
            {
                std::scoped_lock lock(mutex);
                isStopping = stopping;
            }
            if (isStopping || isCancelled()) {
                continue;
            }
            if (job.deadline.isExpired()) {
                if (job.callback) {
                    job.callback(makeNetworkError(NetworkErrorCode::Timeout, "DNS lookup exceeded timeout",
                                                  job.hostname));
                }
                continue;
            }
            if (job.callback) {
                job.callback(std::move(res));
            }
        }
    }

    void shutdown() {
        std::vector<std::thread> toJoin;
        {
            std::scoped_lock lock(mutex);
            stopping = true;
            queue.clear();
            toJoin.swap(workers);
        }
        cv.notify_all();
        for (auto& t : toJoin) {
            if (t.joinable()) {
                t.join();
            }
        }
    }
};

DnsResolver::DnsResolver(DnsResolverOptions options) : m_impl(std::make_shared<Impl>(options)) {}

DnsResolver::~DnsResolver() {
    if (m_impl) {
        m_impl->shutdown();
    }
}

NetworkResult<DnsResolveResult> DnsResolver::resolve(std::string_view hostname, const DnsQueryOptions& options,
                                                     CancellationToken cancel) {
    if (cancel.isCancelled()) {
        return makeNetworkError(NetworkErrorCode::Cancelled, "DNS resolve cancelled", std::string(hostname));
    }
    if (options.timeout.count() <= 0 && !cancel.canBeCancelled()) {
        return executeResolveOs(hostname, options);
    }

    // 타임아웃 또는 취소가 지정되면 비동기 워커를 통해 대기한다
    struct SyncWait {
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
        NetworkResult<DnsResolveResult> result = makeNetworkError(NetworkErrorCode::Unknown, "pending");
    };
    auto waitState = std::make_shared<SyncWait>();

    auto reg = cancel.onCancel([waitState] {
        {
            std::scoped_lock lock(waitState->mutex);
            if (!waitState->done) {
                waitState->result = makeNetworkError(NetworkErrorCode::Cancelled, "DNS resolve cancelled");
                waitState->done = true;
            }
        }
        waitState->cv.notify_all();
    });

    auto handle = resolveAsync(std::string(hostname), options, cancel, [waitState](NetworkResult<DnsResolveResult> r) {
        {
            std::scoped_lock lock(waitState->mutex);
            if (!waitState->done) {
                waitState->result = std::move(r);
                waitState->done = true;
            }
        }
        waitState->cv.notify_all();
    });
    if (!handle) {
        return std::unexpected(handle.error());
    }

    std::unique_lock lock(waitState->mutex);
    if (options.timeout.count() > 0) {
        if (!waitState->cv.wait_for(lock, options.timeout, [&] { return waitState->done; })) {
            handle->cancel();
            return makeNetworkError(NetworkErrorCode::Timeout, "DNS resolve timed out", std::string(hostname));
        }
    } else {
        waitState->cv.wait(lock, [&] { return waitState->done; });
    }
    return std::move(waitState->result);
}

NetworkResult<std::vector<Endpoint>> DnsResolver::resolveEndpoints(std::string_view hostname, Port port,
                                                                   const DnsQueryOptions& options,
                                                                   CancellationToken cancel) {
    auto res = resolve(hostname, options, std::move(cancel));
    if (!res) {
        return std::unexpected(res.error());
    }
    std::vector<Endpoint> endpoints;
    endpoints.reserve(res->addresses.size());
    for (const auto& ip : res->addresses) {
        endpoints.push_back(Endpoint{ip, port});
    }
    return endpoints;
}

NetworkResult<std::string> DnsResolver::reverseLookup(const IpAddress& address, CancellationToken cancel) {
    if (cancel.isCancelled()) {
        return makeNetworkError(NetworkErrorCode::Cancelled, "DNS reverse lookup cancelled", address.toString());
    }
    if (auto ok = ensureDnsRuntime(); !ok) {
        return std::unexpected(ok.error());
    }

    sockaddr_storage ss{};
    socklen_t len = 0;
    if (address.isV4()) {
        auto* sin = reinterpret_cast<sockaddr_in*>(&ss);
        sin->sin_family = AF_INET;
        std::memcpy(&sin->sin_addr, address.v4().bytes().data(), 4);
        len = sizeof(sockaddr_in);
    } else {
        auto* sin6 = reinterpret_cast<sockaddr_in6*>(&ss);
        sin6->sin6_family = AF_INET6;
        std::memcpy(&sin6->sin6_addr, address.v6().bytes().data(), 16);
        sin6->sin6_scope_id = address.v6().scopeId();
        len = sizeof(sockaddr_in6);
    }

    char hostBuf[NI_MAXHOST]{};
    const int rc = ::getnameinfo(reinterpret_cast<const sockaddr*>(&ss), len, hostBuf, sizeof(hostBuf), nullptr, 0, 0);
    if (rc != 0) {
        return makeNetworkError(NetworkErrorCode::AddressResolutionFailed,
                                std::format("getnameinfo failed ({})", rc), address.toString(), rc);
    }
    return std::string(hostBuf);
}

NetworkResult<DnsLookupHandle> DnsResolver::resolveAsync(std::string hostname, const DnsQueryOptions& options,
                                                         CancellationToken cancel, ResolveCallback callback) {
    if (hostname.empty()) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "hostname must not be empty");
    }
    if (cancel.isCancelled()) {
        return makeNetworkError(NetworkErrorCode::Cancelled, "DNS resolveAsync cancelled before queueing", hostname);
    }

    auto handleSource = std::make_shared<CancellationSource>();
    const Deadline deadline = options.timeout.count() > 0 ? Deadline::after(options.timeout) : Deadline::infinite();

    {
        std::scoped_lock lock(m_impl->mutex);
        if (m_impl->stopping) {
            return makeNetworkError(NetworkErrorCode::InvalidState, "DnsResolver is shutting down");
        }
        if (m_impl->queue.size() >= m_impl->maxQueued) {
            return makeNetworkError(NetworkErrorCode::ResourceExhausted, "DNS lookup queue limit exceeded", hostname);
        }
        m_impl->ensureWorkersLocked();
        m_impl->queue.push_back(Impl::Job{std::move(hostname), options, std::move(cancel), handleSource, deadline,
                                          std::move(callback)});
    }
    m_impl->cv.notify_one();
    return DnsLookupHandle(std::move(handleSource));
}

u32 DnsResolver::maxConcurrentLookups() const noexcept {
    return m_impl ? m_impl->maxWorkers : 0;
}

usize DnsResolver::pendingCount() const noexcept {
    if (!m_impl) {
        return 0;
    }
    std::scoped_lock lock(m_impl->mutex);
    return m_impl->queue.size();
}

} // namespace nexoryta
