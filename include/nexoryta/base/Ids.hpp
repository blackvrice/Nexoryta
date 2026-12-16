#pragma once
// 식별자 (Base 모듈). 서로 다른 종류의 id 를 섞어 쓰지 못하게 타입을 나눈다.
//
//   ConnectionId  u32, 0 = 없음. 한 Transport 안에서 재사용하지 않는다 (늦은 이벤트가 새 연결로 잘못 가지 않게 — Genesyra 계약)
//   SessionId     u64, 0 = 없음. SessionManager 가 준다
//   ChannelId     u8.  Transport 의 ChannelLayout 안의 번호
//   MessageId     u32. 상위 프로토콜의 메시지 종류
//   CorrelationId u64. 요청 · 응답을 잇는다 ([계획] Message 모듈)
//
// 값 타입 · constexpr · 해시 가능.

#include <compare>
#include <functional>

#include <nexoryta/base/Types.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

template <class Tag, class Rep>
struct StrongId {
    using ValueType = Rep;
    Rep value{};

    constexpr StrongId() noexcept = default;
    constexpr explicit StrongId(Rep v) noexcept : value(v) {}

    [[nodiscard]] constexpr bool isValid() const noexcept { return value != Rep{}; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return isValid(); }
    friend constexpr auto operator<=>(const StrongId&, const StrongId&) noexcept = default;
};

struct ConnectionIdTag {};
struct SessionIdTag {};
struct SocketIdTag {};
struct RequestIdTag {};
struct MessageIdTag {};
struct CorrelationIdTag {};

using ConnectionId = StrongId<ConnectionIdTag, u32>;
using SessionId = StrongId<SessionIdTag, u64>;
using SocketId = StrongId<SocketIdTag, u64>;
using RequestId = StrongId<RequestIdTag, u64>;
using MessageId = StrongId<MessageIdTag, u32>;
using CorrelationId = StrongId<CorrelationIdTag, u64>;

inline constexpr ConnectionId kInvalidConnection{};
inline constexpr SessionId kInvalidSession{};
inline constexpr SocketId kInvalidSocket{};
inline constexpr RequestId kInvalidRequest{};

// 채널 번호는 0 이 유효하다 (Genesyra Control = 0) — StrongId 가 아니다
using ChannelId = u8;

} // namespace nexoryta

template <class Tag, class Rep>
struct std::hash<nexoryta::StrongId<Tag, Rep>> {
    [[nodiscard]] std::size_t operator()(const nexoryta::StrongId<Tag, Rep>& id) const noexcept {
        return std::hash<Rep>{}(id.value);
    }
};
