#include <nexoryta/rpc/Rpc.hpp>

#include <array>
#include <cstdint>
#include <cstring>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

namespace {

// 고정 와이어 포맷 (Big-Endian):
// [4B frameLength][1B kind][8B requestId][4B errorCode][2B methodLen][method][2B errMsgLen][errMsg][payload]

NetworkError rpcErr(NetworkErrorCode code, std::string msg) {
    return NetworkError{code, std::move(msg), "rpc", 0};
}

void appendU16Be(std::vector<std::byte>& out, std::uint16_t v) {
    out.push_back(static_cast<std::byte>((v >> 8u) & 0xFFu));
    out.push_back(static_cast<std::byte>(v & 0xFFu));
}

void appendU32Be(std::vector<std::byte>& out, std::uint32_t v) {
    out.push_back(static_cast<std::byte>((v >> 24u) & 0xFFu));
    out.push_back(static_cast<std::byte>((v >> 16u) & 0xFFu));
    out.push_back(static_cast<std::byte>((v >> 8u) & 0xFFu));
    out.push_back(static_cast<std::byte>(v & 0xFFu));
}

void appendU64Be(std::vector<std::byte>& out, std::uint64_t v) {
    for (int i = 7; i >= 0; --i) {
        out.push_back(static_cast<std::byte>((v >> (i * 8)) & 0xFFu));
    }
}

std::uint16_t readU16Be(std::span<const std::byte> b, usize off) {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(b[off])) << 8u) |
        static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(b[off + 1u])));
}

std::uint32_t readU32Be(std::span<const std::byte> b, usize off) {
    return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b[off])) << 24u) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b[off + 1u])) << 16u) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b[off + 2u])) << 8u) |
           static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b[off + 3u]));
}

std::uint64_t readU64Be(std::span<const std::byte> b, usize off) {
    std::uint64_t v = 0;
    for (usize i = 0; i < 8; ++i) {
        v = (v << 8u) | static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(b[off + i]));
    }
    return v;
}

template <typename StreamT>
NetworkStatus rpcSendImpl(StreamT& stream, const RpcMessage& msg, const RpcLimits& limits, CancellationToken cancel) {
    if (cancel.isCancelled()) {
        return std::unexpected(rpcErr(NetworkErrorCode::Cancelled, "RPC send cancelled"));
    }
    auto wire = encodeRpcMessage(msg, limits);
    if (!wire) return std::unexpected(wire.error());

    if constexpr (std::is_same_v<StreamT, TcpSocket>) {
        return stream.sendAll(*wire);
    } else {
        return stream.sendAll(*wire, cancel);
    }
}

template <typename StreamT>
NetworkStatus rpcRecvExact(StreamT& stream, std::span<std::byte> buf, CancellationToken cancel) {
    if constexpr (std::is_same_v<StreamT, TcpSocket>) {
        usize offset = 0;
        while (offset < buf.size()) {
            if (cancel.isCancelled()) {
                return std::unexpected(rpcErr(NetworkErrorCode::Cancelled, "RPC receive cancelled"));
            }
            auto r = stream.receive(buf.subspan(offset));
            if (!r) return std::unexpected(r.error());
            if (*r == 0) {
                return std::unexpected(rpcErr(NetworkErrorCode::ConnectionClosed,
                                                          "RPC peer closed connection"));
            }
            offset += *r;
        }
        return {};
    } else {
        return stream.receiveExact(buf, cancel);
    }
}

template <typename StreamT>
NetworkResult<RpcMessage> rpcReceiveImpl(StreamT& stream, const RpcLimits& limits, CancellationToken cancel) {
    std::array<std::byte, 4> lenBuf{};
    if (auto r = rpcRecvExact(stream, lenBuf, cancel); !r) return std::unexpected(r.error());

    const std::uint32_t frameLen = readU32Be(lenBuf, 0);
    if (frameLen > limits.maxMessageBytes) {
        return std::unexpected(rpcErr(NetworkErrorCode::MessageTooLarge,
                                                  "RPC frame exceeds maxMessageBytes"));
    }

    std::vector<std::byte> body(frameLen);
    if (frameLen > 0) {
        if (auto r = rpcRecvExact(stream, body, cancel); !r) return std::unexpected(r.error());
    }
    return decodeRpcMessage(body, limits);
}

template <typename StreamT>
NetworkResult<RpcMessage> rpcCallImpl(StreamT& stream, u64 requestId, std::string_view method,
                                      std::span<const std::byte> payload, const RpcLimits& limits,
                                      CancellationToken cancel) {
    RpcMessage req;
    req.requestId = requestId;
    req.kind = RpcMessageKind::Request;
    req.method = std::string(method);
    req.payload.assign(payload.begin(), payload.end());

    if (auto s = rpcSendImpl(stream, req, limits, cancel); !s) return std::unexpected(s.error());
    return rpcReceiveImpl(stream, limits, cancel);
}

template <typename StreamT>
NetworkStatus rpcServeOneImpl(StreamT& stream, const RpcRouter& router, const RpcLimits& limits,
                              CancellationToken cancel) {
    auto req = rpcReceiveImpl(stream, limits, cancel);
    if (!req) return std::unexpected(req.error());
    if (req->kind == RpcMessageKind::Notification) {
        (void)router.dispatch(*req);
        return {};
    }
    const RpcMessage resp = router.dispatch(*req);
    return rpcSendImpl(stream, resp, limits, cancel);
}

} // namespace

NetworkResult<std::vector<std::byte>> encodeRpcMessage(const RpcMessage& msg, const RpcLimits& limits) {
    if (msg.method.size() > 0xFFFFu || msg.errorMessage.size() > 0xFFFFu) {
        return std::unexpected(rpcErr(NetworkErrorCode::InvalidArgument,
                                                  "RPC method or errorMessage exceeds 65535 bytes"));
    }
    const usize bodySize = 1u + 8u + 4u + 2u + msg.method.size() + 2u + msg.errorMessage.size() + msg.payload.size();
    if (bodySize > limits.maxMessageBytes) {
        return std::unexpected(rpcErr(NetworkErrorCode::MessageTooLarge,
                                                  "RPC message exceeds maxMessageBytes"));
    }

    std::vector<std::byte> out;
    out.reserve(4u + bodySize);
    appendU32Be(out, static_cast<std::uint32_t>(bodySize));
    out.push_back(static_cast<std::byte>(msg.kind));
    appendU64Be(out, msg.requestId);
    appendU32Be(out, msg.errorCode);
    appendU16Be(out, static_cast<std::uint16_t>(msg.method.size()));
    for (char c : msg.method) out.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    appendU16Be(out, static_cast<std::uint16_t>(msg.errorMessage.size()));
    for (char c : msg.errorMessage) out.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    out.insert(out.end(), msg.payload.begin(), msg.payload.end());
    return out;
}

NetworkResult<RpcMessage> decodeRpcMessage(std::span<const std::byte> framePayload, const RpcLimits& limits) {
    if (framePayload.size() > limits.maxMessageBytes) {
        return std::unexpected(rpcErr(NetworkErrorCode::MessageTooLarge,
                                                  "RPC frame exceeds maxMessageBytes"));
    }
    if (framePayload.size() < 1u + 8u + 4u + 2u + 2u) {
        return std::unexpected(rpcErr(NetworkErrorCode::MalformedPacket, "Truncated RPC frame header"));
    }

    RpcMessage msg;
    usize pos = 0;
    msg.kind = static_cast<RpcMessageKind>(std::to_integer<u8>(framePayload[pos++]));
    msg.requestId = readU64Be(framePayload, pos);
    pos += 8u;
    msg.errorCode = readU32Be(framePayload, pos);
    pos += 4u;

    const std::uint16_t methodLen = readU16Be(framePayload, pos);
    pos += 2u;
    if (framePayload.size() - pos < static_cast<usize>(methodLen) + 2u) {
        return std::unexpected(rpcErr(NetworkErrorCode::MalformedPacket, "Truncated RPC method"));
    }
    msg.method.assign(reinterpret_cast<const char*>(framePayload.data() + pos), methodLen);
    pos += methodLen;

    const std::uint16_t errLen = readU16Be(framePayload, pos);
    pos += 2u;
    if (framePayload.size() - pos < errLen) {
        return std::unexpected(rpcErr(NetworkErrorCode::MalformedPacket, "Truncated RPC errorMessage"));
    }
    msg.errorMessage.assign(reinterpret_cast<const char*>(framePayload.data() + pos), errLen);
    pos += errLen;

    msg.payload.assign(framePayload.begin() + static_cast<std::ptrdiff_t>(pos), framePayload.end());
    return msg;
}

void RpcRouter::registerMethod(std::string methodName, RpcMethodHandler handler) {
    m_handlers[std::move(methodName)] = std::move(handler);
}

bool RpcRouter::hasMethod(std::string_view methodName) const noexcept {
    return m_handlers.find(std::string(methodName)) != m_handlers.end();
}

RpcMessage RpcRouter::dispatch(const RpcMessage& request) const {
    RpcMessage resp;
    resp.requestId = request.requestId;
    resp.method = request.method;

    auto it = m_handlers.find(request.method);
    if (it == m_handlers.end()) {
        resp.kind = RpcMessageKind::Error;
        resp.errorCode = 404u;
        resp.errorMessage = "Method not found: " + request.method;
        return resp;
    }

    auto res = it->second(request.payload);
    if (!res) {
        resp.kind = RpcMessageKind::Error;
        resp.errorCode = static_cast<u32>(res.error().code);
        resp.errorMessage = res.error().describe();
        return resp;
    }

    resp.kind = RpcMessageKind::Response;
    resp.payload = std::move(*res);
    return resp;
}

NetworkStatus rpcSendMessage(TcpSocket& socket, const RpcMessage& msg, const RpcLimits& limits,
                             CancellationToken cancel) {
    return rpcSendImpl(socket, msg, limits, cancel);
}

NetworkStatus rpcSendMessage(TlsStream& stream, const RpcMessage& msg, const RpcLimits& limits,
                             CancellationToken cancel) {
    return rpcSendImpl(stream, msg, limits, cancel);
}

NetworkResult<RpcMessage> rpcReceiveMessage(TcpSocket& socket, const RpcLimits& limits, CancellationToken cancel) {
    return rpcReceiveImpl(socket, limits, cancel);
}

NetworkResult<RpcMessage> rpcReceiveMessage(TlsStream& stream, const RpcLimits& limits, CancellationToken cancel) {
    return rpcReceiveImpl(stream, limits, cancel);
}

NetworkResult<RpcMessage> rpcCall(TcpSocket& socket, u64 requestId, std::string_view method,
                                  std::span<const std::byte> payload, const RpcLimits& limits,
                                  CancellationToken cancel) {
    return rpcCallImpl(socket, requestId, method, payload, limits, cancel);
}

NetworkResult<RpcMessage> rpcCall(TlsStream& stream, u64 requestId, std::string_view method,
                                  std::span<const std::byte> payload, const RpcLimits& limits,
                                  CancellationToken cancel) {
    return rpcCallImpl(stream, requestId, method, payload, limits, cancel);
}

NetworkStatus rpcServeOne(TcpSocket& socket, const RpcRouter& router, const RpcLimits& limits,
                          CancellationToken cancel) {
    return rpcServeOneImpl(socket, router, limits, cancel);
}

NetworkStatus rpcServeOne(TlsStream& stream, const RpcRouter& router, const RpcLimits& limits,
                          CancellationToken cancel) {
    return rpcServeOneImpl(stream, router, limits, cancel);
}

} // namespace nexoryta
