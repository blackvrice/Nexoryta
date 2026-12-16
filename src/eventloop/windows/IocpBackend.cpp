// Windows IOCP EventLoop 백엔드 (src/eventloop/windows/IocpBackend.cpp).
//
// - CreateIoCompletionPort + GetQueuedCompletionStatusEx 로 배치 완료를 수집한다.
// - wakeUp() 은 소켓을 거치지 않고 PostQueuedCompletionStatus 로 즉시 커널 큐에 게시한다.
// - 등록된 소켓의 준비 상태는 WSAEventSelect + RegisterWaitForSingleObject 를 통해 IOCP 로 전달되며,
//   remove() 시 UnregisterWaitEx(INVALID_HANDLE_VALUE) 로 안전하게 콜백을 정리한다.
#include "eventloop/common/EventLoopBackend.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <windows.h>

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE::detail {

namespace {

constexpr ULONG_PTR kIocpWakeKey = 0;

long toNetworkEvents(EventMask mask) noexcept {
    long ev = FD_CLOSE;
    if (hasEventMask(mask, EventMask::Readable)) {
        ev |= FD_READ | FD_ACCEPT;
    }
    if (hasEventMask(mask, EventMask::Writable)) {
        ev |= FD_WRITE | FD_CONNECT;
    }
    return ev;
}

class IocpBackend final : public IEventLoopBackend {
public:
    struct SocketWatch {
        NativeSocket socket = kInvalidNativeSocket;
        EventMask interest = EventMask::None;
        WSAEVENT wsaEvent = WSA_INVALID_EVENT;
        HANDLE waitHandle = nullptr;
        HANDLE iocp = nullptr;
        std::atomic<bool> queued{false};
        std::atomic<bool> alive{true};
    };

    static NetworkResult<std::unique_ptr<IEventLoopBackend>> create() {
        HANDLE iocp = ::CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
        if (iocp == nullptr) {
            return makeNetworkError(NetworkErrorCode::SystemError, "CreateIoCompletionPort failed", {},
                                    static_cast<i32>(::GetLastError()));
        }
        return std::unique_ptr<IEventLoopBackend>(new IocpBackend(iocp));
    }

    ~IocpBackend() override {
        std::vector<std::unique_ptr<SocketWatch>> toDestroy;
        toDestroy.reserve(m_watches.size());
        for (auto& [sock, watch] : m_watches) {
            toDestroy.push_back(std::move(watch));
        }
        m_watches.clear();
        for (auto& w : toDestroy) {
            cleanupWatch(*w);
        }
        if (m_iocp != nullptr) {
            ::CloseHandle(m_iocp);
            m_iocp = nullptr;
        }
    }

    std::string_view name() const noexcept override { return "IOCP"; }
    EventLoopBackendKind kind() const noexcept override { return EventLoopBackendKind::Iocp; }

    NetworkStatus add(NativeSocket socket, EventMask interest) override {
        if (socket == kInvalidNativeSocket) {
            return makeNetworkError(NetworkErrorCode::InvalidArgument, "cannot register invalid socket in IOCP");
        }
        if (m_watches.contains(socket)) {
            return update(socket, interest);
        }

        auto watch = std::make_unique<SocketWatch>();
        watch->socket = socket;
        watch->interest = interest;
        watch->iocp = m_iocp;
        watch->wsaEvent = ::WSACreateEvent();
        if (watch->wsaEvent == WSA_INVALID_EVENT) {
            return makeNetworkError(NetworkErrorCode::SystemError, "WSACreateEvent failed", {},
                                    ::WSAGetLastError());
        }

        if (::WSAEventSelect(static_cast<SOCKET>(socket), watch->wsaEvent, toNetworkEvents(interest)) == SOCKET_ERROR) {
            const int err = ::WSAGetLastError();
            ::WSACloseEvent(watch->wsaEvent);
            return makeNetworkError(NetworkErrorCode::SystemError, "WSAEventSelect failed", {}, err);
        }

        if (!::RegisterWaitForSingleObject(&watch->waitHandle, watch->wsaEvent, &IocpBackend::onWsaEventSignaled,
                                           watch.get(), INFINITE, WT_EXECUTEDEFAULT)) {
            const DWORD err = ::GetLastError();
            ::WSAEventSelect(static_cast<SOCKET>(socket), nullptr, 0);
            ::WSACloseEvent(watch->wsaEvent);
            return makeNetworkError(NetworkErrorCode::SystemError, "RegisterWaitForSingleObject failed", {},
                                    static_cast<i32>(err));
        }

        m_watches.emplace(socket, std::move(watch));
        return {};
    }

    NetworkStatus update(NativeSocket socket, EventMask interest) override {
        auto it = m_watches.find(socket);
        if (it == m_watches.end()) {
            return makeNetworkError(NetworkErrorCode::NotFound, "socket not registered in IOCP backend");
        }
        it->second->interest = interest;
        if (::WSAEventSelect(static_cast<SOCKET>(socket), it->second->wsaEvent, toNetworkEvents(interest)) ==
            SOCKET_ERROR) {
            return makeNetworkError(NetworkErrorCode::SystemError, "WSAEventSelect update failed", {},
                                    ::WSAGetLastError());
        }
        return {};
    }

    NetworkStatus remove(NativeSocket socket) override {
        auto it = m_watches.find(socket);
        if (it == m_watches.end()) {
            return {};
        }
        auto watch = std::move(it->second);
        m_watches.erase(it);
        cleanupWatch(*watch);
        return {};
    }

    NetworkResult<usize> wait(std::chrono::milliseconds timeout, std::vector<ReadyEvent>& out) override {
        const DWORD waitMs = timeout.count() < 0 ? INFINITE : static_cast<DWORD>(timeout.count());
        std::array<OVERLAPPED_ENTRY, 64> entries{};
        ULONG removed = 0;

        const BOOL ok = ::GetQueuedCompletionStatusEx(m_iocp, entries.data(), static_cast<ULONG>(entries.size()),
                                                      &removed, waitMs, FALSE);
        if (!ok) {
            const DWORD err = ::GetLastError();
            if (err == WAIT_TIMEOUT) {
                return usize{0};
            }
            return makeNetworkError(NetworkErrorCode::SystemError, "GetQueuedCompletionStatusEx failed", {},
                                    static_cast<i32>(err));
        }

        usize emitted = 0;
        for (ULONG i = 0; i < removed; ++i) {
            const ULONG_PTR key = entries[i].lpCompletionKey;
            if (key == kIocpWakeKey) {
                m_wakePending.store(false, std::memory_order_release);
                continue;
            }
            const NativeSocket sock = static_cast<NativeSocket>(key);
            auto it = m_watches.find(sock);
            if (it == m_watches.end()) {
                continue;
            }
            auto& watch = *it->second;
            watch.queued.store(false, std::memory_order_release);

            WSANETWORKEVENTS netEv{};
            if (::WSAEnumNetworkEvents(static_cast<SOCKET>(sock), watch.wsaEvent, &netEv) != 0) {
                out.push_back(ReadyEvent{sock, EventMask::Error});
                ++emitted;
                continue;
            }

            EventMask mask = EventMask::None;
            if ((netEv.lNetworkEvents & (FD_READ | FD_ACCEPT)) != 0) {
                mask = mask | EventMask::Readable;
            }
            if ((netEv.lNetworkEvents & (FD_WRITE | FD_CONNECT)) != 0) {
                mask = mask | EventMask::Writable;
            }
            if ((netEv.lNetworkEvents & FD_CLOSE) != 0) {
                mask = mask | EventMask::HangUp | EventMask::Readable;
            }
            if (netEv.iErrorCode[FD_READ_BIT] != 0 || netEv.iErrorCode[FD_WRITE_BIT] != 0 ||
                netEv.iErrorCode[FD_CONNECT_BIT] != 0 || netEv.iErrorCode[FD_ACCEPT_BIT] != 0) {
                mask = mask | EventMask::Error;
            }
            if (mask != EventMask::None) {
                out.push_back(ReadyEvent{sock, mask});
                ++emitted;
            }
        }
        return emitted;
    }

    void wakeUp() override {
        if (m_wakePending.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        (void)::PostQueuedCompletionStatus(m_iocp, 0, kIocpWakeKey, nullptr);
    }

private:
    explicit IocpBackend(HANDLE iocp) noexcept : m_iocp(iocp) {}

    static void CALLBACK onWsaEventSignaled(PVOID param, BOOLEAN /*timerOrWaitFired*/) {
        auto* watch = static_cast<SocketWatch*>(param);
        if (!watch->alive.load(std::memory_order_acquire)) {
            return;
        }
        ::WSAResetEvent(watch->wsaEvent);
        if (!watch->queued.exchange(true, std::memory_order_acq_rel)) {
            (void)::PostQueuedCompletionStatus(watch->iocp, 0, static_cast<ULONG_PTR>(watch->socket), nullptr);
        }
    }

    static void cleanupWatch(SocketWatch& watch) noexcept {
        watch.alive.store(false, std::memory_order_release);
        if (watch.waitHandle != nullptr) {
            (void)::UnregisterWaitEx(watch.waitHandle, INVALID_HANDLE_VALUE);
            watch.waitHandle = nullptr;
        }
        if (watch.socket != kInvalidNativeSocket) {
            (void)::WSAEventSelect(static_cast<SOCKET>(watch.socket), nullptr, 0);
        }
        if (watch.wsaEvent != WSA_INVALID_EVENT) {
            (void)::WSACloseEvent(watch.wsaEvent);
            watch.wsaEvent = WSA_INVALID_EVENT;
        }
    }

    HANDLE m_iocp = nullptr;
    std::atomic<bool> m_wakePending{false};
    std::unordered_map<NativeSocket, std::unique_ptr<SocketWatch>> m_watches;
};

} // namespace

NetworkResult<std::unique_ptr<IEventLoopBackend>> createIocpBackend() {
    return IocpBackend::create();
}

} // namespace nexoryta::detail
