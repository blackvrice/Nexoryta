#pragma once
// 범용 비동기 네트워크 이벤트 루프 (EventLoop 모듈).
//
// - 소켓 준비 상태 이벤트 (Readable · Writable · Error · HangUp), 타이머, 스레드 안전 작업 게시 (post), 깨우기 (wakeUp) 를
//   제공한다.
// - v0.2.0 은 이식 가능한 Poll/WSAPoll 백엔드를 제공하며, v0.3.0 에서 OS 고성능 백엔드 (IOCP · epoll · kqueue) 로 확장한다.
// - CPU 집약적 작업은 이벤트 루프 스레드에서 직접 실행하지 않고 별도 작업 스케줄러 (Axiontela JobSystem) 에 위임한다.
//
// 스레드 안전:
//   - post() · wakeUp() · stop() · cancelTimer() 는 모든 스레드에서 호출할 수 있다.
//   - registerSocket() · updateSocket() · unregisterSocket() · run() · runOnce() 는 루프 소유 스레드에서 호출한다.

#include <chrono>
#include <functional>
#include <memory>
#include <string_view>

#include <nexoryta/base/Cancellation.hpp>
#include <nexoryta/base/Error.hpp>
#include <nexoryta/base/Ids.hpp>
#include <nexoryta/base/Statistics.hpp>
#include <nexoryta/socket/Socket.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

enum class EventLoopBackendKind : u8 {
    Auto = 0,
    Poll = 1,
    Iocp = 2,   // Windows (v0.3.0)
    Epoll = 3,  // Linux (v0.3.0)
    Kqueue = 4, // macOS/BSD (v0.3.0)
};

enum class EventMask : u8 {
    None = 0,
    Readable = 1 << 0,
    Writable = 1 << 1,
    Error = 1 << 2,
    HangUp = 1 << 3,
};

[[nodiscard]] constexpr EventMask operator|(EventMask a, EventMask b) noexcept {
    return static_cast<EventMask>(static_cast<u8>(a) | static_cast<u8>(b));
}
[[nodiscard]] constexpr EventMask operator&(EventMask a, EventMask b) noexcept {
    return static_cast<EventMask>(static_cast<u8>(a) & static_cast<u8>(b));
}
[[nodiscard]] constexpr bool hasEventMask(EventMask set, EventMask flag) noexcept {
    return (set & flag) != EventMask::None;
}

struct TimerIdTag {};
using TimerId = StrongId<TimerIdTag, u64>;
inline constexpr TimerId kInvalidTimer{};

struct EventLoopOptions {
    EventLoopBackendKind backend = EventLoopBackendKind::Auto;
    usize maxEventsPerTick = 256;
    std::chrono::milliseconds maxPollInterval{100};
};

struct EventLoopStats {
    u64 ticks = 0;
    u64 socketEventsDispatched = 0;
    u64 timersFired = 0;
    u64 tasksExecuted = 0;
    u64 wakeUps = 0;
};

class EventLoop {
public:
    using SocketCallback = std::function<void(NativeSocket, EventMask)>;
    using TimerCallback = std::function<void()>;
    using Task = std::function<void()>;

    [[nodiscard]] static NetworkResult<std::unique_ptr<EventLoop>> create(EventLoopOptions options = {});

    ~EventLoop();
    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    // 소켓 등록 · 관심 이벤트 갱신 · 해제
    [[nodiscard]] NetworkStatus registerSocket(NativeSocket socket, EventMask interest, SocketCallback callback);
    [[nodiscard]] NetworkStatus updateSocket(NativeSocket socket, EventMask interest);
    NetworkStatus unregisterSocket(NativeSocket socket);

    // 타이머 등록 · 취소
    [[nodiscard]] TimerId scheduleAfter(std::chrono::milliseconds delay, TimerCallback callback);
    [[nodiscard]] TimerId scheduleAt(NetworkTimestamp when, TimerCallback callback);
    bool cancelTimer(TimerId id);

    // 스레드 안전 작업 게시 · 즉시 또는 지연 실행
    void post(Task task);
    void dispatch(Task task);
    void wakeUp();

    // 실행 제어
    void run();
    // 한 번 폴링하고 준비된 이벤트 · 타이머 · 게시된 작업을 처리한다. 처리된 항목 수를 반환한다.
    [[nodiscard]] NetworkResult<usize> runOnce(std::chrono::milliseconds timeout = std::chrono::milliseconds{0});
    // 우아한 종료 요청 (스레드 안전)
    void stop();

    [[nodiscard]] bool isRunning() const noexcept;
    [[nodiscard]] bool isStopped() const noexcept;
    [[nodiscard]] bool isInLoopThread() const noexcept;
    [[nodiscard]] std::string_view backendName() const noexcept;
    [[nodiscard]] EventLoopBackendKind backendKind() const noexcept;
    [[nodiscard]] EventLoopStats stats() const noexcept;

private:
    struct Impl;
    explicit EventLoop(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> m_impl;
};

} // namespace nexoryta
