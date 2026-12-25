#pragma once
// 멀티코어 IO 워커 그룹 (EventLoop 모듈).
//
// - N 개의 독립 EventLoop 스레드를 운영하여 연결을 분산 처리한다 (Per-worker Connection Ownership).
// - Connection Affinity: 동일한 ConnectionId 는 항상 같은 IO 워커에 배정되어 콜백 순서를 직렬화한다.
// - CPU 집약 작업은 Axiontela JobSystem 으로 위임하여 IO 스레드가 장시간 차단되지 않도록 분리한다.

#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

#include <axiontela/task/JobSystem.hpp>

#include <nexoryta/base/Error.hpp>
#include <nexoryta/base/Ids.hpp>
#include <nexoryta/eventloop/EventLoop.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

struct EventLoopGroupOptions {
    u32 ioWorkerCount = 0;  // 0 = std::thread::hardware_concurrency() (최소 1, 최대 32)
    u32 cpuWorkerCount = 0; // 0 = CPU JobSystem 비활성, >0 = Axiontela JobSystem 생성 (externalCpuJobs 미지정 시)
    EventLoopOptions loopOptions{};
    axiontela::JobSystem* externalCpuJobs = nullptr; // 비소유 외부 JobSystem 주입 (설정 시 cpuWorkerCount 무시, 종료 시 shutdown 안 함)
};

class EventLoopGroup {
public:
    [[nodiscard]] static NetworkResult<std::unique_ptr<EventLoopGroup>> create(EventLoopGroupOptions options = {});

    ~EventLoopGroup();
    EventLoopGroup(const EventLoopGroup&) = delete;
    EventLoopGroup& operator=(const EventLoopGroup&) = delete;

    // 모든 IO 워커 스레드를 시작한다
    [[nodiscard]] NetworkStatus start();
    // 모든 IO 워커에 우아한 종료를 요청하고 스레드를 join 한다 (중복 호출 안전)
    void stop();

    [[nodiscard]] bool isRunning() const noexcept { return m_running.load(std::memory_order_acquire); }
    [[nodiscard]] u32 workerCount() const noexcept { return static_cast<u32>(m_loops.size()); }

    // 라운드 로빈으로 다음 EventLoop 선택
    [[nodiscard]] EventLoop& nextLoop() noexcept;
    // Connection Affinity: 동일 ConnectionId 는 항상 같은 EventLoop 를 반환
    [[nodiscard]] EventLoop& loopFor(ConnectionId id) noexcept;
    [[nodiscard]] EventLoop& loopAt(u32 index) noexcept { return *m_loops[index % m_loops.size()]; }

    // CPU 집약 작업을 Axiontela JobSystem 으로 오프로드 (cpuWorkerCount == 0 이면 호출 스레드에서 즉시 실행)
    void dispatchCpuTask(std::function<void()> task,
                         axiontela::TaskPriority priority = axiontela::TaskPriority::Normal);

    [[nodiscard]] axiontela::JobSystem* cpuJobSystem() noexcept { return m_cpuJobs; }

private:
    EventLoopGroup(std::vector<std::unique_ptr<EventLoop>> loops,
                   std::unique_ptr<axiontela::JobSystem> ownedCpuJobs,
                   axiontela::JobSystem* externalCpuJobs) noexcept;

    std::vector<std::unique_ptr<EventLoop>> m_loops;
    std::vector<std::thread> m_threads;
    std::unique_ptr<axiontela::JobSystem> m_ownedCpuJobs;
    axiontela::JobSystem* m_cpuJobs = nullptr;
    std::atomic<u64> m_rrIndex{0};
    std::atomic<bool> m_running{false};
};

} // namespace nexoryta
