#pragma once
// EventLoop 내부 백엔드 인터페이스.
// v0.2.0: PollBackend (portable). v0.3.0: IocpBackend (Windows), EpollBackend (Linux), KqueueBackend (macOS).

#include <chrono>
#include <memory>
#include <string_view>
#include <vector>

#include <nexoryta/eventloop/EventLoop.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE::detail {

struct ReadyEvent {
    NativeSocket socket = kInvalidNativeSocket;
    EventMask events = EventMask::None;
};

class IEventLoopBackend {
public:
    virtual ~IEventLoopBackend() = default;

    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual EventLoopBackendKind kind() const noexcept = 0;

    [[nodiscard]] virtual NetworkStatus add(NativeSocket socket, EventMask interest) = 0;
    [[nodiscard]] virtual NetworkStatus update(NativeSocket socket, EventMask interest) = 0;
    virtual NetworkStatus remove(NativeSocket socket) = 0;

    // 최대 timeout 만큼 기다렸다가 준비된 이벤트를 out 에 추가한다. wakeUp() 으로 깨어날 수 있다.
    [[nodiscard]] virtual NetworkResult<usize> wait(std::chrono::milliseconds timeout,
                                                    std::vector<ReadyEvent>& out) = 0;
    // 다른 스레드에서 wait() 를 즉시 깨운다.
    virtual void wakeUp() = 0;
};

[[nodiscard]] NetworkResult<std::unique_ptr<IEventLoopBackend>> createPollBackend();

#if defined(_WIN32)
[[nodiscard]] NetworkResult<std::unique_ptr<IEventLoopBackend>> createIocpBackend();
#elif defined(__linux__)
[[nodiscard]] NetworkResult<std::unique_ptr<IEventLoopBackend>> createEpollBackend();
#elif defined(__APPLE__)
[[nodiscard]] NetworkResult<std::unique_ptr<IEventLoopBackend>> createKqueueBackend();
#endif

} // namespace nexoryta::detail
