#include "eventloop/common/EventLoopBackend.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <unordered_map>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE::detail {

namespace {

PollEvents toPollEvents(EventMask mask) noexcept {
    PollEvents pe = PollEvents::None;
    if (hasEventMask(mask, EventMask::Readable)) {
        pe = pe | PollEvents::Readable;
    }
    if (hasEventMask(mask, EventMask::Writable)) {
        pe = pe | PollEvents::Writable;
    }
    return pe;
}

EventMask fromPollEvents(PollEvents pe) noexcept {
    EventMask m = EventMask::None;
    if (hasEvent(pe, PollEvents::Readable)) {
        m = m | EventMask::Readable;
    }
    if (hasEvent(pe, PollEvents::Writable)) {
        m = m | EventMask::Writable;
    }
    if (hasEvent(pe, PollEvents::Error)) {
        m = m | EventMask::Error;
    }
    if (hasEvent(pe, PollEvents::HangUp)) {
        m = m | EventMask::HangUp;
    }
    return m;
}

// 이식 가능한 Poll/WSAPoll 백엔드. 루프백 UDP 소켓 쌍으로 다른 스레드에서의 wakeUp() 을 지원한다.
class PollBackend final : public IEventLoopBackend {
public:
    static NetworkResult<std::unique_ptr<IEventLoopBackend>> create() {
        auto rx = Socket::open(AddressFamily::IPv4, SocketType::Datagram);
        if (!rx) {
            return std::unexpected(rx.error());
        }
        (void)rx->setUdpIgnoreConnectionReset(true);
        if (auto ok = rx->bind(Endpoint::loopbackIPv4(0)); !ok) {
            return std::unexpected(ok.error());
        }
        if (auto ok = rx->setNonBlocking(true); !ok) {
            return std::unexpected(ok.error());
        }
        auto wakeAddr = rx->localEndpoint();
        if (!wakeAddr) {
            return std::unexpected(wakeAddr.error());
        }
        auto tx = Socket::open(AddressFamily::IPv4, SocketType::Datagram);
        if (!tx) {
            return std::unexpected(tx.error());
        }
        (void)tx->setUdpIgnoreConnectionReset(true);
        (void)tx->setNonBlocking(true);

        return std::unique_ptr<IEventLoopBackend>(
            new PollBackend(std::move(*rx), std::move(*tx), *wakeAddr));
    }

    std::string_view name() const noexcept override { return "Poll"; }
    EventLoopBackendKind kind() const noexcept override { return EventLoopBackendKind::Poll; }

    NetworkStatus add(NativeSocket socket, EventMask interest) override {
        if (socket == kInvalidNativeSocket) {
            return makeNetworkError(NetworkErrorCode::InvalidArgument, "cannot register invalid socket");
        }
        m_interests[socket] = interest;
        return {};
    }

    NetworkStatus update(NativeSocket socket, EventMask interest) override {
        auto it = m_interests.find(socket);
        if (it == m_interests.end()) {
            return makeNetworkError(NetworkErrorCode::NotFound, "socket not registered in EventLoop");
        }
        it->second = interest;
        return {};
    }

    NetworkStatus remove(NativeSocket socket) override {
        m_interests.erase(socket);
        return {};
    }

    NetworkResult<usize> wait(std::chrono::milliseconds timeout, std::vector<ReadyEvent>& out) override {
        m_pollEntries.clear();
        m_pollEntries.reserve(m_interests.size() + 1);

        // 0번 항목은 wakeUp 수신 소켓
        m_pollEntries.push_back(PollEntry{m_wakeRx.native(), PollEvents::Readable, PollEvents::None});
        for (const auto& [sock, mask] : m_interests) {
            m_pollEntries.push_back(PollEntry{sock, toPollEvents(mask), PollEvents::None});
        }

        auto res = pollSockets(m_pollEntries, timeout);
        if (!res) {
            if (res.error().code == NetworkErrorCode::Interrupted) {
                return usize{0};
            }
            return std::unexpected(res.error());
        }
        if (*res == 0) {
            return usize{0};
        }

        // wakeUp 소켓 비우기
        if (hasEvent(m_pollEntries[0].returned, PollEvents::Readable)) {
            drainWakeUp();
        }

        usize count = 0;
        for (usize i = 1; i < m_pollEntries.size(); ++i) {
            const auto& entry = m_pollEntries[i];
            if (entry.returned != PollEvents::None) {
                out.push_back(ReadyEvent{entry.socket, fromPollEvents(entry.returned)});
                ++count;
            }
        }
        return count;
    }

    void wakeUp() override {
        if (m_wakePending.exchange(true, std::memory_order_acq_rel)) {
            return; // 이미 깨우기 신호가 대기 중
        }
        const std::byte b{1};
        std::scoped_lock lock(m_wakeTxMutex);
        (void)m_wakeTx.sendTo(std::span<const std::byte>(&b, 1), m_wakeAddr);
    }

private:
    PollBackend(Socket wakeRx, Socket wakeTx, Endpoint wakeAddr) noexcept
        : m_wakeRx(std::move(wakeRx)), m_wakeTx(std::move(wakeTx)), m_wakeAddr(wakeAddr) {}

    void drainWakeUp() noexcept {
        std::array<std::byte, 64> buf{};
        while (true) {
            auto r = m_wakeRx.receiveFrom(buf);
            if (!r) {
                break;
            }
        }
        m_wakePending.store(false, std::memory_order_release);
    }

    Socket m_wakeRx;
    Socket m_wakeTx;
    Endpoint m_wakeAddr;
    std::mutex m_wakeTxMutex;
    std::atomic<bool> m_wakePending{false};
    std::unordered_map<NativeSocket, EventMask> m_interests;
    std::vector<PollEntry> m_pollEntries;
};

} // namespace

NetworkResult<std::unique_ptr<IEventLoopBackend>> createPollBackend() {
    return PollBackend::create();
}

} // namespace nexoryta::detail
