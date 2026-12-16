#pragma once
// 비동기 소켓 · DNS 입출력 (Async 모듈).
//
// 계약:
//   - 모든 비동기 작업은 완료 콜백을 정확히 1 회 호출한다 (성공 · 오류 · 타임아웃 · 취소 중 하나).
//   - 콜백은 EventLoop 의 실행 스레드에서 호출된다.
//   - 호출자가 전달한 버퍼 (asyncSend · asyncReceive · asyncSendTo · asyncReceiveFrom) 와 소켓 객체는 완료 콜백이
//     호출될 때까지 살아 있어야 한다 (소유권은 호출자에게 있다).
//   - AsyncOperationHandle::cancel() 또는 CancellationToken 으로 진행 중인 작업을 취소할 수 있다.
//   - 작업 완료 · 취소 · 타임아웃이 동시에 발생하더라도 원자적 완료 플래그로 정확히 한 번만 통지된다.

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <span>
#include <string>

#include <nexoryta/address/Endpoint.hpp>
#include <nexoryta/base/Cancellation.hpp>
#include <nexoryta/base/Error.hpp>
#include <nexoryta/base/Statistics.hpp>
#include <nexoryta/dns/DnsResolver.hpp>
#include <nexoryta/eventloop/EventLoop.hpp>
#include <nexoryta/tcp/Tcp.hpp>
#include <nexoryta/udp/UdpSocket.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

struct AsyncOptions {
    std::chrono::milliseconds timeout{0}; // 0 이하 = 제한 없음
    Deadline deadline = Deadline::infinite();
    CancellationToken cancel{};
};

namespace detail {
struct AsyncOpControl {
    std::atomic<bool> completed{false};
    std::atomic<bool> cancelled{false};
    std::function<void()> cancelAction;
    std::mutex mutex;
};
} // namespace detail

// 진행 중인 비동기 작업의 핸들 (취소 · 상태 조회)
class AsyncOperationHandle {
public:
    AsyncOperationHandle() noexcept = default;
    explicit AsyncOperationHandle(std::shared_ptr<detail::AsyncOpControl> ctrl) noexcept : m_ctrl(std::move(ctrl)) {}

    void cancel();
    [[nodiscard]] bool isCompleted() const noexcept {
        return m_ctrl != nullptr && m_ctrl->completed.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool isCancelled() const noexcept {
        return m_ctrl != nullptr && m_ctrl->cancelled.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool valid() const noexcept { return m_ctrl != nullptr; }

private:
    std::shared_ptr<detail::AsyncOpControl> m_ctrl;
};

using AsyncConnectCallback = std::function<void(NetworkResult<TcpSocket>)>;
using AsyncAcceptCallback = std::function<void(NetworkResult<TcpAcceptResult>)>;
using AsyncTransferCallback = std::function<void(NetworkResult<usize>)>;
using AsyncReceiveFromCallback = std::function<void(NetworkResult<Datagram>)>;
using AsyncResolveCallback = std::function<void(NetworkResult<DnsResolveResult>)>;

// 비동기 TCP 연결
[[nodiscard]] AsyncOperationHandle asyncConnect(EventLoop& loop, const Endpoint& remote, const TcpOptions& tcpOptions,
                                                const AsyncOptions& asyncOptions, AsyncConnectCallback callback);

// 비동기 TCP 수락
[[nodiscard]] AsyncOperationHandle asyncAccept(EventLoop& loop, TcpListener& listener,
                                               const AsyncOptions& asyncOptions, AsyncAcceptCallback callback);

// 비동기 TCP 송신 (1회 부분 송신 완료 시 통지)
[[nodiscard]] AsyncOperationHandle asyncSend(EventLoop& loop, TcpSocket& socket, std::span<const std::byte> data,
                                             const AsyncOptions& asyncOptions, AsyncTransferCallback callback);

// 비동기 TCP 수신 (1회 부분 수신 또는 EOF=0 완료 시 통지)
[[nodiscard]] AsyncOperationHandle asyncReceive(EventLoop& loop, TcpSocket& socket, std::span<std::byte> buffer,
                                                const AsyncOptions& asyncOptions, AsyncTransferCallback callback);

// 비동기 UDP 송신
[[nodiscard]] AsyncOperationHandle asyncSendTo(EventLoop& loop, UdpSocket& socket, const Endpoint& to,
                                               std::span<const std::byte> data, const AsyncOptions& asyncOptions,
                                               AsyncTransferCallback callback);

// 비동기 UDP 수신
[[nodiscard]] AsyncOperationHandle asyncReceiveFrom(EventLoop& loop, UdpSocket& socket, std::span<std::byte> buffer,
                                                    const AsyncOptions& asyncOptions,
                                                    AsyncReceiveFromCallback callback);

// 비동기 DNS 해석 (완료 콜백을 EventLoop 스레드에서 실행)
[[nodiscard]] AsyncOperationHandle asyncResolve(EventLoop& loop, DnsResolver& resolver, std::string hostname,
                                                const DnsQueryOptions& dnsOptions, const AsyncOptions& asyncOptions,
                                                AsyncResolveCallback callback);

} // namespace nexoryta
