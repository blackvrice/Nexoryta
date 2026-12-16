#include <nexoryta/async/AsyncIo.hpp>

#include <algorithm>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

void AsyncOperationHandle::cancel() {
    if (!m_ctrl) {
        return;
    }
    m_ctrl->cancelled.store(true, std::memory_order_release);
    std::function<void()> action;
    {
        std::scoped_lock lock(m_ctrl->mutex);
        action = std::move(m_ctrl->cancelAction);
    }
    if (action) {
        action();
    }
}

namespace {

std::chrono::milliseconds effectiveTimeout(const AsyncOptions& opt) noexcept {
    std::chrono::milliseconds t{0};
    if (opt.timeout.count() > 0) {
        t = opt.timeout;
    }
    if (!opt.deadline.isInfinite()) {
        const auto rem = opt.deadline.remaining();
        if (t.count() <= 0 || rem < t) {
            t = rem;
        }
    }
    return t;
}

bool isAlreadyExpired(const AsyncOptions& opt) noexcept {
    return !opt.deadline.isInfinite() && opt.deadline.isExpired();
}

// 공통 비동기 작업 상태: 완료 정확히 1회 보장 + 타이머/취소/소켓 자동 정리
template <class ResultT>
struct AsyncOpState : std::enable_shared_from_this<AsyncOpState<ResultT>> {
    EventLoop* loop = nullptr;
    std::shared_ptr<detail::AsyncOpControl> ctrl;
    std::function<void(ResultT)> callback;
    NativeSocket watchedSocket = kInvalidNativeSocket;
    TimerId timerId{};
    CancellationRegistration cancelReg;

    AsyncOpState(EventLoop& l, std::function<void(ResultT)> cb)
        : loop(&l), ctrl(std::make_shared<detail::AsyncOpControl>()), callback(std::move(cb)) {}

    void finish(ResultT result) {
        if (ctrl->completed.exchange(true, std::memory_order_acq_rel)) {
            return; // 이미 다른 경로(취소·타임아웃·완료)에서 완료됨
        }
        if (watchedSocket != kInvalidNativeSocket) {
            (void)loop->unregisterSocket(watchedSocket);
            watchedSocket = kInvalidNativeSocket;
        }
        if (timerId.isValid()) {
            loop->cancelTimer(timerId);
            timerId = kInvalidTimer;
        }
        cancelReg.reset();
        {
            std::scoped_lock lock(ctrl->mutex);
            ctrl->cancelAction = nullptr;
        }
        auto cb = std::move(callback);
        if (cb) {
            cb(std::move(result));
        }
    }

    void armCancelAndTimeout(const AsyncOptions& opt, std::string_view opName) {
        auto weak = this->weak_from_this();
        auto triggerCancel = [weak, loopPtr = loop, name = std::string(opName)] {
            loopPtr->post([weak, name] {
                if (auto self = weak.lock()) {
                    self->finish(makeNetworkError(NetworkErrorCode::Cancelled, name + " cancelled"));
                }
            });
        };
        {
            std::scoped_lock lock(ctrl->mutex);
            ctrl->cancelAction = triggerCancel;
        }
        if (opt.cancel.canBeCancelled()) {
            cancelReg = opt.cancel.onCancel(triggerCancel);
        }
        const auto timeout = effectiveTimeout(opt);
        if (timeout.count() > 0) {
            timerId = loop->scheduleAfter(timeout, [weak, name = std::string(opName)] {
                if (auto self = weak.lock()) {
                    self->finish(makeNetworkError(NetworkErrorCode::Timeout, name + " timed out"));
                }
            });
        }
    }
};

} // namespace

AsyncOperationHandle asyncConnect(EventLoop& loop, const Endpoint& remote, const TcpOptions& tcpOptions,
                                  const AsyncOptions& asyncOptions, AsyncConnectCallback callback) {
    auto state = std::make_shared<AsyncOpState<NetworkResult<TcpSocket>>>(loop, std::move(callback));
    AsyncOperationHandle handle(state->ctrl);

    if (asyncOptions.cancel.isCancelled() || loop.isStopped()) {
        loop.post([state, ep = remote.toString()] {
            state->finish(makeNetworkError(NetworkErrorCode::Cancelled, "asyncConnect cancelled", ep));
        });
        return handle;
    }
    if (isAlreadyExpired(asyncOptions)) {
        loop.post([state, ep = remote.toString()] {
            state->finish(makeNetworkError(NetworkErrorCode::Timeout, "asyncConnect deadline expired", ep));
        });
        return handle;
    }

    auto sockHolder = std::make_shared<Socket>();
    auto opened = Socket::open(remote.family(), SocketType::Stream);
    if (!opened) {
        loop.post([state, err = opened.error()] { state->finish(std::unexpected(err)); });
        return handle;
    }
    (void)opened->setNoDelay(tcpOptions.noDelay);
    if (tcpOptions.keepAlive) {
        (void)opened->setKeepAlive(true);
    }
    if (auto nb = opened->setNonBlocking(true); !nb) {
        loop.post([state, err = nb.error()] { state->finish(std::unexpected(err)); });
        return handle;
    }

    auto connSt = opened->connect(remote);
    if (connSt) {
        *sockHolder = std::move(*opened);
        loop.post([state, sockHolder] {
            state->finish(TcpSocket(std::move(*sockHolder), ConnectionState::Connected));
        });
        return handle;
    }
    if (connSt.error().code != NetworkErrorCode::InProgress && connSt.error().code != NetworkErrorCode::WouldBlock) {
        loop.post([state, err = connSt.error()] { state->finish(std::unexpected(err)); });
        return handle;
    }

    *sockHolder = std::move(*opened);
    state->armCancelAndTimeout(asyncOptions, "asyncConnect");

    loop.dispatch([state, sockHolder, ep = remote.toString()] {
        if (state->ctrl->completed.load(std::memory_order_acquire)) {
            return;
        }
        const NativeSocket native = sockHolder->native();
        state->watchedSocket = native;
        auto reg = state->loop->registerSocket(
            native, EventMask::Writable,
            [state, sockHolder, ep](NativeSocket, EventMask events) {
                if (auto pending = sockHolder->pendingError(); !pending) {
                    state->finish(std::unexpected(pending.error()));
                    return;
                }
                if (hasEventMask(events, EventMask::Error) || hasEventMask(events, EventMask::HangUp)) {
                    state->finish(makeNetworkError(NetworkErrorCode::ConnectionFailed, "asyncConnect failed", ep));
                    return;
                }
                state->finish(TcpSocket(std::move(*sockHolder), ConnectionState::Connected));
            });
        if (!reg) {
            state->watchedSocket = kInvalidNativeSocket;
            state->finish(std::unexpected(reg.error()));
        }
    });
    return handle;
}

AsyncOperationHandle asyncAccept(EventLoop& loop, TcpListener& listener, const AsyncOptions& asyncOptions,
                                 AsyncAcceptCallback callback) {
    auto state = std::make_shared<AsyncOpState<NetworkResult<TcpAcceptResult>>>(loop, std::move(callback));
    AsyncOperationHandle handle(state->ctrl);

    if (asyncOptions.cancel.isCancelled() || loop.isStopped()) {
        loop.post([state] { state->finish(makeNetworkError(NetworkErrorCode::Cancelled, "asyncAccept cancelled")); });
        return handle;
    }
    if (isAlreadyExpired(asyncOptions)) {
        loop.post([state] { state->finish(makeNetworkError(NetworkErrorCode::Timeout, "asyncAccept deadline expired")); });
        return handle;
    }
    if (!listener.isOpen()) {
        loop.post([state] { state->finish(makeNetworkError(NetworkErrorCode::InvalidState, "listener is closed")); });
        return handle;
    }
    if (!listener.socket().isNonBlocking()) {
        (void)listener.socket().setNonBlocking(true);
    }

    state->armCancelAndTimeout(asyncOptions, "asyncAccept");
    loop.dispatch([state, listenerPtr = &listener] {
        if (state->ctrl->completed.load(std::memory_order_acquire)) {
            return;
        }
        // 즉시 수락 가능한 연결이 있으면 바로 완료
        auto immediate = listenerPtr->accept();
        if (immediate) {
            state->finish(std::move(*immediate));
            return;
        }
        if (immediate.error().code != NetworkErrorCode::WouldBlock) {
            state->finish(std::unexpected(immediate.error()));
            return;
        }

        const NativeSocket native = listenerPtr->socket().native();
        state->watchedSocket = native;
        auto reg = state->loop->registerSocket(native, EventMask::Readable,
                                               [state, listenerPtr](NativeSocket, EventMask) {
                                                   auto r = listenerPtr->accept();
                                                   if (!r && r.error().code == NetworkErrorCode::WouldBlock) {
                                                       return;
                                                   }
                                                   state->finish(std::move(r));
                                               });
        if (!reg) {
            state->watchedSocket = kInvalidNativeSocket;
            state->finish(std::unexpected(reg.error()));
        }
    });
    return handle;
}

AsyncOperationHandle asyncSend(EventLoop& loop, TcpSocket& socket, std::span<const std::byte> data,
                               const AsyncOptions& asyncOptions, AsyncTransferCallback callback) {
    auto state = std::make_shared<AsyncOpState<NetworkResult<usize>>>(loop, std::move(callback));
    AsyncOperationHandle handle(state->ctrl);

    if (asyncOptions.cancel.isCancelled() || loop.isStopped()) {
        loop.post([state] { state->finish(makeNetworkError(NetworkErrorCode::Cancelled, "asyncSend cancelled")); });
        return handle;
    }
    if (isAlreadyExpired(asyncOptions)) {
        loop.post([state] { state->finish(makeNetworkError(NetworkErrorCode::Timeout, "asyncSend deadline expired")); });
        return handle;
    }
    if (!socket.isOpen()) {
        loop.post([state] { state->finish(makeNetworkError(NetworkErrorCode::InvalidState, "TCP socket is closed")); });
        return handle;
    }
    if (!socket.socket().isNonBlocking()) {
        (void)socket.setNonBlocking(true);
    }

    state->armCancelAndTimeout(asyncOptions, "asyncSend");
    loop.dispatch([state, sockPtr = &socket, data] {
        if (state->ctrl->completed.load(std::memory_order_acquire)) {
            return;
        }
        auto immediate = sockPtr->send(data);
        if (immediate || immediate.error().code != NetworkErrorCode::WouldBlock) {
            state->finish(std::move(immediate));
            return;
        }

        const NativeSocket native = sockPtr->socket().native();
        state->watchedSocket = native;
        auto reg = state->loop->registerSocket(native, EventMask::Writable,
                                               [state, sockPtr, data](NativeSocket, EventMask) {
                                                   auto r = sockPtr->send(data);
                                                   if (!r && r.error().code == NetworkErrorCode::WouldBlock) {
                                                       return;
                                                   }
                                                   state->finish(std::move(r));
                                               });
        if (!reg) {
            state->watchedSocket = kInvalidNativeSocket;
            state->finish(std::unexpected(reg.error()));
        }
    });
    return handle;
}

AsyncOperationHandle asyncReceive(EventLoop& loop, TcpSocket& socket, std::span<std::byte> buffer,
                                  const AsyncOptions& asyncOptions, AsyncTransferCallback callback) {
    auto state = std::make_shared<AsyncOpState<NetworkResult<usize>>>(loop, std::move(callback));
    AsyncOperationHandle handle(state->ctrl);

    if (asyncOptions.cancel.isCancelled() || loop.isStopped()) {
        loop.post([state] { state->finish(makeNetworkError(NetworkErrorCode::Cancelled, "asyncReceive cancelled")); });
        return handle;
    }
    if (isAlreadyExpired(asyncOptions)) {
        loop.post([state] { state->finish(makeNetworkError(NetworkErrorCode::Timeout, "asyncReceive deadline expired")); });
        return handle;
    }
    if (!socket.isOpen()) {
        loop.post([state] { state->finish(makeNetworkError(NetworkErrorCode::InvalidState, "TCP socket is closed")); });
        return handle;
    }
    if (!socket.socket().isNonBlocking()) {
        (void)socket.setNonBlocking(true);
    }

    state->armCancelAndTimeout(asyncOptions, "asyncReceive");
    loop.dispatch([state, sockPtr = &socket, buffer] {
        if (state->ctrl->completed.load(std::memory_order_acquire)) {
            return;
        }
        auto immediate = sockPtr->receive(buffer);
        if (immediate || immediate.error().code != NetworkErrorCode::WouldBlock) {
            state->finish(std::move(immediate));
            return;
        }

        const NativeSocket native = sockPtr->socket().native();
        state->watchedSocket = native;
        auto reg = state->loop->registerSocket(native, EventMask::Readable,
                                               [state, sockPtr, buffer](NativeSocket, EventMask) {
                                                   auto r = sockPtr->receive(buffer);
                                                   if (!r && r.error().code == NetworkErrorCode::WouldBlock) {
                                                       return;
                                                   }
                                                   state->finish(std::move(r));
                                               });
        if (!reg) {
            state->watchedSocket = kInvalidNativeSocket;
            state->finish(std::unexpected(reg.error()));
        }
    });
    return handle;
}

AsyncOperationHandle asyncSendTo(EventLoop& loop, UdpSocket& socket, const Endpoint& to,
                                 std::span<const std::byte> data, const AsyncOptions& asyncOptions,
                                 AsyncTransferCallback callback) {
    auto state = std::make_shared<AsyncOpState<NetworkResult<usize>>>(loop, std::move(callback));
    AsyncOperationHandle handle(state->ctrl);

    if (asyncOptions.cancel.isCancelled() || loop.isStopped()) {
        loop.post([state] { state->finish(makeNetworkError(NetworkErrorCode::Cancelled, "asyncSendTo cancelled")); });
        return handle;
    }
    if (isAlreadyExpired(asyncOptions)) {
        loop.post([state] { state->finish(makeNetworkError(NetworkErrorCode::Timeout, "asyncSendTo deadline expired")); });
        return handle;
    }
    if (!socket.isOpen()) {
        loop.post([state] { state->finish(makeNetworkError(NetworkErrorCode::InvalidState, "UDP socket is closed")); });
        return handle;
    }
    if (!socket.socket().isNonBlocking()) {
        (void)socket.socket().setNonBlocking(true);
    }

    state->armCancelAndTimeout(asyncOptions, "asyncSendTo");
    loop.dispatch([state, sockPtr = &socket, to, data] {
        if (state->ctrl->completed.load(std::memory_order_acquire)) {
            return;
        }
        auto st = sockPtr->sendTo(to, data);
        if (st) {
            state->finish(data.size());
            return;
        }
        if (st.error().code != NetworkErrorCode::WouldBlock) {
            state->finish(std::unexpected(st.error()));
            return;
        }

        const NativeSocket native = sockPtr->socket().native();
        state->watchedSocket = native;
        auto reg = state->loop->registerSocket(native, EventMask::Writable,
                                               [state, sockPtr, to, data](NativeSocket, EventMask) {
                                                   auto r = sockPtr->sendTo(to, data);
                                                   if (!r && r.error().code == NetworkErrorCode::WouldBlock) {
                                                       return;
                                                   }
                                                   if (!r) {
                                                       state->finish(std::unexpected(r.error()));
                                                   } else {
                                                       state->finish(data.size());
                                                   }
                                               });
        if (!reg) {
            state->watchedSocket = kInvalidNativeSocket;
            state->finish(std::unexpected(reg.error()));
        }
    });
    return handle;
}

AsyncOperationHandle asyncReceiveFrom(EventLoop& loop, UdpSocket& socket, std::span<std::byte> buffer,
                                      const AsyncOptions& asyncOptions, AsyncReceiveFromCallback callback) {
    auto state = std::make_shared<AsyncOpState<NetworkResult<Datagram>>>(loop, std::move(callback));
    AsyncOperationHandle handle(state->ctrl);

    if (asyncOptions.cancel.isCancelled() || loop.isStopped()) {
        loop.post([state] { state->finish(makeNetworkError(NetworkErrorCode::Cancelled, "asyncReceiveFrom cancelled")); });
        return handle;
    }
    if (isAlreadyExpired(asyncOptions)) {
        loop.post([state] { state->finish(makeNetworkError(NetworkErrorCode::Timeout, "asyncReceiveFrom deadline expired")); });
        return handle;
    }
    if (!socket.isOpen()) {
        loop.post([state] { state->finish(makeNetworkError(NetworkErrorCode::InvalidState, "UDP socket is closed")); });
        return handle;
    }
    if (!socket.socket().isNonBlocking()) {
        (void)socket.socket().setNonBlocking(true);
    }

    state->armCancelAndTimeout(asyncOptions, "asyncReceiveFrom");
    loop.dispatch([state, sockPtr = &socket, buffer] {
        if (state->ctrl->completed.load(std::memory_order_acquire)) {
            return;
        }
        auto immediate = sockPtr->receiveFrom(buffer);
        if (immediate || immediate.error().code != NetworkErrorCode::WouldBlock) {
            state->finish(std::move(immediate));
            return;
        }

        const NativeSocket native = sockPtr->socket().native();
        state->watchedSocket = native;
        auto reg = state->loop->registerSocket(native, EventMask::Readable,
                                               [state, sockPtr, buffer](NativeSocket, EventMask) {
                                                   auto r = sockPtr->receiveFrom(buffer);
                                                   if (!r && r.error().code == NetworkErrorCode::WouldBlock) {
                                                       return;
                                                   }
                                                   state->finish(std::move(r));
                                               });
        if (!reg) {
            state->watchedSocket = kInvalidNativeSocket;
            state->finish(std::unexpected(reg.error()));
        }
    });
    return handle;
}

AsyncOperationHandle asyncResolve(EventLoop& loop, DnsResolver& resolver, std::string hostname,
                                  const DnsQueryOptions& dnsOptions, const AsyncOptions& asyncOptions,
                                  AsyncResolveCallback callback) {
    auto state = std::make_shared<AsyncOpState<NetworkResult<DnsResolveResult>>>(loop, std::move(callback));
    AsyncOperationHandle handle(state->ctrl);

    if (asyncOptions.cancel.isCancelled() || loop.isStopped()) {
        loop.post([state, hostname] {
            state->finish(makeNetworkError(NetworkErrorCode::Cancelled, "asyncResolve cancelled", hostname));
        });
        return handle;
    }
    if (isAlreadyExpired(asyncOptions)) {
        loop.post([state, hostname] {
            state->finish(makeNetworkError(NetworkErrorCode::Timeout, "asyncResolve deadline expired", hostname));
        });
        return handle;
    }

    state->armCancelAndTimeout(asyncOptions, "asyncResolve");
    auto dnsHandle = resolver.resolveAsync(
        std::move(hostname), dnsOptions, asyncOptions.cancel,
        [state](NetworkResult<DnsResolveResult> res) {
            state->loop->post([state, r = std::move(res)]() mutable { state->finish(std::move(r)); });
        });
    if (!dnsHandle) {
        loop.post([state, err = dnsHandle.error()] { state->finish(std::unexpected(err)); });
    }
    return handle;
}

} // namespace nexoryta
