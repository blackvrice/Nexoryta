#pragma once
// WebSocket (RFC 6455) 프로토콜 모듈 (WebSocket 모듈, v0.5.0).
//
// - RFC 6455 핸드셰이크 (Sec-WebSocket-Key / Sec-WebSocket-Accept SHA-1 + Base64)
// - 프레임 인코딩/디코딩 (Text · Binary · Close · Ping · Pong, 7/16/64비트 길이, 마스킹)
// - TcpSocket (ws://) 및 TlsStream (wss://) 위에서 동작

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <nexoryta/base/Cancellation.hpp>
#include <nexoryta/base/Error.hpp>
#include <nexoryta/base/Types.hpp>
#include <nexoryta/tcp/Tcp.hpp>
#include <nexoryta/tls/Tls.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

enum class WebSocketOpcode : u8 {
    Continuation = 0x0,
    Text = 0x1,
    Binary = 0x2,
    Close = 0x8,
    Ping = 0x9,
    Pong = 0xA,
};

struct WebSocketFrame {
    bool fin = true;
    WebSocketOpcode opcode = WebSocketOpcode::Text;
    bool masked = false;
    u32 maskKey = 0;
    std::vector<std::byte> payload;

    [[nodiscard]] std::string payloadAsString() const;
};

struct WebSocketLimits {
    usize maxFrameBytes = 16u * 1024u * 1024u; // 16 MiB
};

// RFC 6455 Sec-WebSocket-Accept 값 계산: Base64(SHA1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"))
[[nodiscard]] std::string computeWebSocketAccept(std::string_view clientKey);

// 단일 프레임 직렬화 / 파싱
[[nodiscard]] std::vector<std::byte> encodeWebSocketFrame(const WebSocketFrame& frame);
[[nodiscard]] NetworkResult<WebSocketFrame> decodeWebSocketFrame(std::span<const std::byte> data,
                                                                 usize* outConsumed = nullptr,
                                                                 const WebSocketLimits& limits = {});

// HTTP Upgrade 핸드셰이크 (ws:// over TcpSocket, wss:// over TlsStream)
[[nodiscard]] NetworkStatus webSocketClientHandshake(TcpSocket& socket, std::string_view host, std::string_view path,
                                                     CancellationToken cancel = {});
[[nodiscard]] NetworkStatus webSocketClientHandshake(TlsStream& stream, std::string_view host, std::string_view path,
                                                     CancellationToken cancel = {});
[[nodiscard]] NetworkStatus webSocketServerHandshake(TcpSocket& socket, CancellationToken cancel = {});
[[nodiscard]] NetworkStatus webSocketServerHandshake(TlsStream& stream, CancellationToken cancel = {});

// 프레임 송수신
[[nodiscard]] NetworkStatus webSocketSendFrame(TcpSocket& socket, const WebSocketFrame& frame,
                                               CancellationToken cancel = {});
[[nodiscard]] NetworkStatus webSocketSendFrame(TlsStream& stream, const WebSocketFrame& frame,
                                               CancellationToken cancel = {});
[[nodiscard]] NetworkResult<WebSocketFrame> webSocketReceiveFrame(TcpSocket& socket,
                                                                  const WebSocketLimits& limits = {},
                                                                  CancellationToken cancel = {});
[[nodiscard]] NetworkResult<WebSocketFrame> webSocketReceiveFrame(TlsStream& stream,
                                                                  const WebSocketLimits& limits = {},
                                                                  CancellationToken cancel = {});

} // namespace nexoryta
