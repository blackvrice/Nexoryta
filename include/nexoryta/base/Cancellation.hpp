#pragma once
// 작업 취소 토큰 · 마감 시각 (Base 모듈).
//
// CancellationSource / CancellationToken:
//   - 스레드 안전하다. 여러 스레드에서 cancel() · isCancelled() · onCancel() 을 동시에 불러도 안전하다.
//   - 취소 시 등록된 콜백을 정확히 한 번 호출한다. 이미 취소된 토큰에 onCancel() 을 등록하면 즉시 호출된다.
//   - CancellationRegistration 은 RAII 로 콜백을 자동 해제한다 (소멸 시 콜백 실행 중이면 완료될 때까지 안전하게 대기하지
//     않고 등록 목록에서만 제거 — 콜백 안에서 등록 객체를 파괴해도 교착이 나지 않는다).
//
// Deadline:
//   - 단조 시계 (NetworkTimestamp) 기반 마감 시각. 0 또는 음수 duration 으로 만든 "무제한" 마감도 표현한다.

#include <atomic>
#include <chrono>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include <nexoryta/base/Statistics.hpp>
#include <nexoryta/base/Types.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

namespace detail {
struct CancellationState {
    std::atomic<bool> cancelled{false};
    std::mutex mutex;
    u64 nextId = 1;
    std::vector<std::pair<u64, std::function<void()>>> callbacks;
};
} // namespace detail

class CancellationRegistration {
public:
    CancellationRegistration() noexcept = default;
    CancellationRegistration(std::weak_ptr<detail::CancellationState> state, u64 id) noexcept
        : m_state(std::move(state)), m_id(id) {}
    ~CancellationRegistration() { reset(); }

    CancellationRegistration(CancellationRegistration&& other) noexcept
        : m_state(std::move(other.m_state)), m_id(std::exchange(other.m_id, 0)) {}
    CancellationRegistration& operator=(CancellationRegistration&& other) noexcept {
        if (this != &other) {
            reset();
            m_state = std::move(other.m_state);
            m_id = std::exchange(other.m_id, 0);
        }
        return *this;
    }
    CancellationRegistration(const CancellationRegistration&) = delete;
    CancellationRegistration& operator=(const CancellationRegistration&) = delete;

    void reset() noexcept;

private:
    std::weak_ptr<detail::CancellationState> m_state;
    u64 m_id = 0;
};

class CancellationToken {
public:
    CancellationToken() noexcept = default;

    [[nodiscard]] static CancellationToken none() noexcept { return {}; }

    [[nodiscard]] bool canBeCancelled() const noexcept { return m_state != nullptr; }
    [[nodiscard]] bool isCancelled() const noexcept {
        return m_state != nullptr && m_state->cancelled.load(std::memory_order_acquire);
    }

    // 취소 시 호출할 콜백을 등록한다. 이미 취소된 상태면 즉시 실행하고 빈 등록 객체를 돌려준다.
    [[nodiscard]] CancellationRegistration onCancel(std::function<void()> callback) const;

private:
    friend class CancellationSource;
    explicit CancellationToken(std::shared_ptr<detail::CancellationState> state) noexcept : m_state(std::move(state)) {}

    std::shared_ptr<detail::CancellationState> m_state;
};

class CancellationSource {
public:
    CancellationSource() : m_state(std::make_shared<detail::CancellationState>()) {}

    [[nodiscard]] CancellationToken token() const noexcept { return CancellationToken(m_state); }
    [[nodiscard]] bool isCancelled() const noexcept {
        return m_state != nullptr && m_state->cancelled.load(std::memory_order_acquire);
    }

    // 취소 신호를 보낸다 (중복 호출 안전 — 콜백은 최초 1회만 실행).
    void cancel();

private:
    std::shared_ptr<detail::CancellationState> m_state;
};

// 단조 시계 마감 시각
class Deadline {
public:
    constexpr Deadline() noexcept = default;
    constexpr explicit Deadline(NetworkTimestamp expiresAt) noexcept : m_expiresAt(expiresAt), m_infinite(false) {}

    [[nodiscard]] static constexpr Deadline infinite() noexcept { return {}; }
    [[nodiscard]] static Deadline after(std::chrono::milliseconds duration, NetworkTimestamp now = networkNow()) noexcept {
        if (duration.count() <= 0) {
            return Deadline(now);
        }
        const i64 addUs = duration.count() * 1000;
        if (now.microseconds > std::numeric_limits<i64>::max() - addUs) {
            return Deadline(NetworkTimestamp{std::numeric_limits<i64>::max()});
        }
        return Deadline(NetworkTimestamp{now.microseconds + addUs});
    }

    [[nodiscard]] constexpr bool isInfinite() const noexcept { return m_infinite; }
    [[nodiscard]] constexpr NetworkTimestamp expiresAt() const noexcept { return m_expiresAt; }
    [[nodiscard]] bool isExpired(NetworkTimestamp now = networkNow()) const noexcept {
        return !m_infinite && now.microseconds >= m_expiresAt.microseconds;
    }

    // 남은 밀리초. 무제한이면 max, 만료됐으면 0
    [[nodiscard]] std::chrono::milliseconds remaining(NetworkTimestamp now = networkNow()) const noexcept {
        if (m_infinite) {
            return std::chrono::milliseconds::max();
        }
        const i64 diffUs = m_expiresAt.microseconds - now.microseconds;
        if (diffUs <= 0) {
            return std::chrono::milliseconds{0};
        }
        return std::chrono::milliseconds{(diffUs + 999) / 1000};
    }

private:
    NetworkTimestamp m_expiresAt{};
    bool m_infinite = true;
};

} // namespace nexoryta
