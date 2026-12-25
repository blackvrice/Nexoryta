#pragma once
// 경량 바이너리 프레임 기반 Message / RPC 모듈 (Rpc 모듈, v0.6.0).
//
// - 포맷 독립 페이로드(std::vector<std::byte>)를 길이 접두 프레임으로 전송한다.
// - Serivexa JSON/CBOR/BitPack 과 함께 쓰면 구조화된 객체 RPC 로 바로 확장된다.
// - TcpSocket 및 TlsStream (보안 RPC) 위에서 동작한다.

#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nexoryta/base/Cancellation.hpp>
#include <nexoryta/base/Error.hpp>
#include <nexoryta/base/Types.hpp>
#include <nexoryta/tcp/Tcp.hpp>
#include <nexoryta/tls/Tls.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

enum class RpcMessageKind : u8 {
    Request = 1,
    Response = 2,
    Notification = 3,
    Error = 4,
};

struct RpcMessage {
    u64 requestId = 0;
    RpcMessageKind kind = RpcMessageKind::Request;
    u32 errorCode = 0;
    std::string method;
    std::string errorMessage;
    std::vector<std::byte> payload;
};

struct RpcLimits {
    usize maxMessageBytes = 16u * 1024u * 1024u; // 16 MiB
};

// 와이어 인코딩 / 디코딩 (Big-Endian 4B 길이 접두 프레임)
[[nodiscard]] NetworkResult<std::vector<std::byte>> encodeRpcMessage(const RpcMessage& msg, const RpcLimits& limits = {});
[[nodiscard]] NetworkResult<RpcMessage> decodeRpcMessage(std::span<const std::byte> framePayload,
                                                         const RpcLimits& limits = {});

// 메서드 핸들러: 요청 페이로드를 받아 응답 페이로드(또는 오류)를 반환한다.
using RpcMethodHandler = std::function<NetworkResult<std::vector<std::byte>>(std::span<const std::byte>)>;

class RpcRouter {
public:
    void registerMethod(std::string methodName, RpcMethodHandler handler);
    [[nodiscard]] bool hasMethod(std::string_view methodName) const noexcept;
    [[nodiscard]] RpcMessage dispatch(const RpcMessage& request) const;

private:
    std::unordered_map<std::string, RpcMethodHandler> m_handlers;
};

// 스트림 송수신 및 호출 헬퍼 (TCP / TLS 공통)
[[nodiscard]] NetworkStatus rpcSendMessage(TcpSocket& socket, const RpcMessage& msg, const RpcLimits& limits = {},
                                           CancellationToken cancel = {});
[[nodiscard]] NetworkStatus rpcSendMessage(TlsStream& stream, const RpcMessage& msg, const RpcLimits& limits = {},
                                           CancellationToken cancel = {});
[[nodiscard]] NetworkResult<RpcMessage> rpcReceiveMessage(TcpSocket& socket, const RpcLimits& limits = {},
                                                          CancellationToken cancel = {});
[[nodiscard]] NetworkResult<RpcMessage> rpcReceiveMessage(TlsStream& stream, const RpcLimits& limits = {},
                                                          CancellationToken cancel = {});

[[nodiscard]] NetworkResult<RpcMessage> rpcCall(TcpSocket& socket, u64 requestId, std::string_view method,
                                                std::span<const std::byte> payload, const RpcLimits& limits = {},
                                                CancellationToken cancel = {});
[[nodiscard]] NetworkResult<RpcMessage> rpcCall(TlsStream& stream, u64 requestId, std::string_view method,
                                                std::span<const std::byte> payload, const RpcLimits& limits = {},
                                                CancellationToken cancel = {});

[[nodiscard]] NetworkStatus rpcServeOne(TcpSocket& socket, const RpcRouter& router, const RpcLimits& limits = {},
                                        CancellationToken cancel = {});
[[nodiscard]] NetworkStatus rpcServeOne(TlsStream& stream, const RpcRouter& router, const RpcLimits& limits = {},
                                        CancellationToken cancel = {});

} // namespace nexoryta
