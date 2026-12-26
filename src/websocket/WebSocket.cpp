#include <nexoryta/websocket/WebSocket.hpp>

#include <nexoryta/http/Http.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <wincrypt.h>
#endif

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

namespace {

constexpr std::string_view kWebSocketGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

NetworkError wsErr(NetworkErrorCode code, std::string msg) {
    return NetworkError{code, std::move(msg), "websocket", 0};
}

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string base64Encode(std::span<const std::uint8_t> data) {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2u) / 3u) * 4u);
    for (usize i = 0; i < data.size(); i += 3u) {
        const std::uint32_t b0 = data[i];
        const std::uint32_t b1 = (i + 1u < data.size()) ? data[i + 1u] : 0u;
        const std::uint32_t b2 = (i + 2u < data.size()) ? data[i + 2u] : 0u;
        const std::uint32_t triple = (b0 << 16u) | (b1 << 8u) | b2;
        out.push_back(kTable[(triple >> 18u) & 0x3Fu]);
        out.push_back(kTable[(triple >> 12u) & 0x3Fu]);
        out.push_back((i + 1u < data.size()) ? kTable[(triple >> 6u) & 0x3Fu] : '=');
        out.push_back((i + 2u < data.size()) ? kTable[triple & 0x3Fu] : '=');
    }
    return out;
}

// RFC 6455 핸드셰이크용 SHA-1 다이제스트 (Windows CryptoAPI 사용, 비-Windows는 RFC 3174 폴백)
std::array<std::uint8_t, 20> sha1Digest(std::string_view input) {
    std::array<std::uint8_t, 20> digest{};
#if defined(_WIN32)
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    if (CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
        if (CryptCreateHash(prov, CALG_SHA1, 0, 0, &hash)) {
            if (CryptHashData(hash, reinterpret_cast<const BYTE*>(input.data()),
                              static_cast<DWORD>(input.size()), 0)) {
                DWORD len = static_cast<DWORD>(digest.size());
                (void)CryptGetHashParam(hash, HP_HASHVAL, digest.data(), &len, 0);
            }
            CryptDestroyHash(hash);
        }
        CryptReleaseContext(prov, 0);
    }
#else
    // POSIX 폴백: RFC 3174 SHA-1 (WebSocket 핸드셰이크 전용, 보안 암호화 목적이 아님)
    std::vector<std::uint8_t> msg(input.begin(), input.end());
    const std::uint64_t bitLen = static_cast<std::uint64_t>(msg.size()) * 8ULL;
    msg.push_back(0x80u);
    while ((msg.size() % 64u) != 56u) msg.push_back(0u);
    for (int i = 7; i >= 0; --i) msg.push_back(static_cast<std::uint8_t>((bitLen >> (i * 8)) & 0xFFu));

    std::uint32_t h0 = 0x67452301u, h1 = 0xEFCDAB89u, h2 = 0x98BADCFEu, h3 = 0x10325476u, h4 = 0xC3D2E1F0u;
    auto rotl = [](std::uint32_t v, unsigned n) { return (v << n) | (v >> (32u - n)); };
    for (usize chunk = 0; chunk < msg.size(); chunk += 64u) {
        std::uint32_t w[80]{};
        for (usize i = 0; i < 16; ++i) {
            w[i] = (static_cast<std::uint32_t>(msg[chunk + i * 4]) << 24u) |
                   (static_cast<std::uint32_t>(msg[chunk + i * 4 + 1]) << 16u) |
                   (static_cast<std::uint32_t>(msg[chunk + i * 4 + 2]) << 8u) |
                   static_cast<std::uint32_t>(msg[chunk + i * 4 + 3]);
        }
        for (int i = 16; i < 80; ++i) w[i] = rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        std::uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            std::uint32_t f = 0, k = 0;
            if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
            const std::uint32_t temp = rotl(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rotl(b, 30); b = a; a = temp;
        }
        h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
    }
    const std::uint32_t hs[5] = {h0, h1, h2, h3, h4};
    for (usize i = 0; i < 5; ++i) {
        digest[i * 4 + 0] = static_cast<std::uint8_t>((hs[i] >> 24u) & 0xFFu);
        digest[i * 4 + 1] = static_cast<std::uint8_t>((hs[i] >> 16u) & 0xFFu);
        digest[i * 4 + 2] = static_cast<std::uint8_t>((hs[i] >> 8u) & 0xFFu);
        digest[i * 4 + 3] = static_cast<std::uint8_t>(hs[i] & 0xFFu);
    }
#endif
    return digest;
}

template <typename StreamT>
NetworkStatus streamSendAll(StreamT& stream, std::span<const std::byte> data, CancellationToken cancel) {
    if (cancel.isCancelled()) {
        return std::unexpected(wsErr(NetworkErrorCode::Cancelled, "WebSocket send cancelled"));
    }
    if constexpr (std::is_same_v<StreamT, TcpSocket>) {
        return stream.sendAll(data);
    } else {
        return stream.sendAll(data, cancel);
    }
}

template <typename StreamT>
NetworkStatus streamReceiveExact(StreamT& stream, std::span<std::byte> buf, CancellationToken cancel) {
    if (cancel.isCancelled()) {
        return std::unexpected(wsErr(NetworkErrorCode::Cancelled, "WebSocket receive cancelled"));
    }
    if constexpr (std::is_same_v<StreamT, TcpSocket>) {
        usize offset = 0;
        while (offset < buf.size()) {
            if (cancel.isCancelled()) {
                return std::unexpected(wsErr(NetworkErrorCode::Cancelled, "WebSocket receive cancelled"));
            }
            auto r = stream.receive(buf.subspan(offset));
            if (!r) return std::unexpected(r.error());
            if (*r == 0) {
                return std::unexpected(wsErr(NetworkErrorCode::ConnectionClosed,
                                                          "WebSocket peer closed connection"));
            }
            offset += *r;
        }
        return {};
    } else {
        return stream.receiveExact(buf, cancel);
    }
}

template <typename StreamT>
NetworkResult<std::vector<std::byte>> readHttpHeaderBlock(StreamT& stream, CancellationToken cancel) {
    std::vector<std::byte> buf;
    buf.reserve(512);
    constexpr usize kMaxHandshakeHeader = 16u * 1024u;
    std::array<std::byte, 1> ch{};
    while (buf.size() < kMaxHandshakeHeader) {
        auto r = streamReceiveExact(stream, ch, cancel);
        if (!r) return std::unexpected(r.error());
        buf.push_back(ch[0]);
        if (buf.size() >= 4u) {
            const usize n = buf.size();
            if (buf[n - 4u] == std::byte{'\r'} && buf[n - 3u] == std::byte{'\n'} &&
                buf[n - 2u] == std::byte{'\r'} && buf[n - 1u] == std::byte{'\n'}) {
                return buf;
            }
        }
    }
    return std::unexpected(wsErr(NetworkErrorCode::MessageTooLarge, "WebSocket handshake header too large"));
}

template <typename StreamT>
NetworkStatus clientHandshakeImpl(StreamT& stream, std::string_view host, std::string_view path,
                                  CancellationToken cancel) {
    std::array<std::uint8_t, 16> nonce{};
    std::random_device rd;
    for (auto& b : nonce) b = static_cast<std::uint8_t>(rd() & 0xFFu);
    const std::string key = base64Encode(nonce);
    const std::string expectedAccept = computeWebSocketAccept(key);

    HttpRequest req;
    req.method = HttpMethod::Get;
    req.target = path.empty() ? "/" : std::string(path);
    req.setHeader("Host", std::string(host));
    req.setHeader("Upgrade", "websocket");
    req.setHeader("Connection", "Upgrade");
    req.setHeader("Sec-WebSocket-Key", key);
    req.setHeader("Sec-WebSocket-Version", "13");

    const auto wire = encodeHttpRequest(req);
    if (auto s = streamSendAll(stream, wire, cancel); !s) return s;

    auto rawResp = readHttpHeaderBlock(stream, cancel);
    if (!rawResp) return std::unexpected(rawResp.error());

    auto resp = parseHttpResponse(*rawResp);
    if (!resp) return std::unexpected(resp.error());

    if (resp->statusCode != 101u) {
        return std::unexpected(wsErr(NetworkErrorCode::MalformedPacket,
                                                  "WebSocket server did not return 101 Switching Protocols"));
    }
    if (resp->findHeader("Sec-WebSocket-Accept") != expectedAccept) {
        return std::unexpected(wsErr(NetworkErrorCode::MalformedPacket,
                                                  "WebSocket Sec-WebSocket-Accept mismatch"));
    }
    return {};
}

template <typename StreamT>
NetworkStatus serverHandshakeImpl(StreamT& stream, CancellationToken cancel) {
    auto rawReq = readHttpHeaderBlock(stream, cancel);
    if (!rawReq) return std::unexpected(rawReq.error());

    auto req = parseHttpRequest(*rawReq);
    if (!req) return std::unexpected(req.error());

    if (toLowerAscii(req->findHeader("Upgrade")) != "websocket") {
        return std::unexpected(wsErr(NetworkErrorCode::MalformedPacket,
                                                  "Missing Upgrade: websocket header"));
    }
    const auto key = req->findHeader("Sec-WebSocket-Key");
    if (key.empty()) {
        return std::unexpected(wsErr(NetworkErrorCode::MalformedPacket,
                                                  "Missing Sec-WebSocket-Key header"));
    }

    HttpResponse resp;
    resp.statusCode = 101u;
    resp.reasonPhrase = "Switching Protocols";
    resp.setHeader("Upgrade", "websocket");
    resp.setHeader("Connection", "Upgrade");
    resp.setHeader("Sec-WebSocket-Accept", computeWebSocketAccept(key));

    const auto wire = encodeHttpResponse(resp);
    return streamSendAll(stream, wire, cancel);
}

template <typename StreamT>
NetworkResult<WebSocketFrame> receiveFrameImpl(StreamT& stream, const WebSocketLimits& limits,
                                               CancellationToken cancel) {
    std::array<std::byte, 2> hdr{};
    if (auto r = streamReceiveExact(stream, hdr, cancel); !r) return std::unexpected(r.error());

    const std::uint8_t b0 = std::to_integer<std::uint8_t>(hdr[0]);
    const std::uint8_t b1 = std::to_integer<std::uint8_t>(hdr[1]);

    WebSocketFrame frame;
    frame.fin = (b0 & 0x80u) != 0u;
    frame.opcode = static_cast<WebSocketOpcode>(b0 & 0x0Fu);
    frame.masked = (b1 & 0x80u) != 0u;

    std::uint64_t payloadLen = b1 & 0x7Fu;
    if (payloadLen == 126u) {
        std::array<std::byte, 2> ext{};
        if (auto r = streamReceiveExact(stream, ext, cancel); !r) return std::unexpected(r.error());
        payloadLen = (static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(ext[0])) << 8u) |
                     static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(ext[1]));
    } else if (payloadLen == 127u) {
        std::array<std::byte, 8> ext{};
        if (auto r = streamReceiveExact(stream, ext, cancel); !r) return std::unexpected(r.error());
        payloadLen = 0;
        for (usize i = 0; i < 8; ++i) {
            payloadLen = (payloadLen << 8u) | static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(ext[i]));
        }
    }

    if (payloadLen > limits.maxFrameBytes) {
        return std::unexpected(wsErr(NetworkErrorCode::MessageTooLarge,
                                                  "WebSocket frame exceeds maxFrameBytes"));
    }

    std::array<std::uint8_t, 4> maskBytes{};
    if (frame.masked) {
        std::array<std::byte, 4> m{};
        if (auto r = streamReceiveExact(stream, m, cancel); !r) return std::unexpected(r.error());
        for (usize i = 0; i < 4; ++i) maskBytes[i] = std::to_integer<std::uint8_t>(m[i]);
        frame.maskKey = (static_cast<u32>(maskBytes[0]) << 24u) | (static_cast<u32>(maskBytes[1]) << 16u) |
                        (static_cast<u32>(maskBytes[2]) << 8u) | static_cast<u32>(maskBytes[3]);
    }

    frame.payload.resize(static_cast<usize>(payloadLen));
    if (payloadLen > 0) {
        if (auto r = streamReceiveExact(stream, frame.payload, cancel); !r) return std::unexpected(r.error());
        if (frame.masked) {
            for (usize i = 0; i < frame.payload.size(); ++i) {
                frame.payload[i] = static_cast<std::byte>(
                    std::to_integer<std::uint8_t>(frame.payload[i]) ^ maskBytes[i & 3u]);
            }
        }
    }
    return frame;
}

} // namespace

std::string WebSocketFrame::payloadAsString() const {
    if (payload.empty()) return {};
    return std::string(reinterpret_cast<const char*>(payload.data()), payload.size());
}

std::string computeWebSocketAccept(std::string_view clientKey) {
    std::string combined;
    combined.reserve(clientKey.size() + kWebSocketGuid.size());
    combined.append(clientKey);
    combined.append(kWebSocketGuid);
    const auto digest = sha1Digest(combined);
    return base64Encode(digest);
}

std::vector<std::byte> encodeWebSocketFrame(const WebSocketFrame& frame) {
    // 머리 (최대 14 바이트: 2 + 확장 길이 8 + 마스크 4) 를 고정 버퍼에 만들고 출력은 한 번만 할당한다
    std::array<std::byte, 14> head{};
    usize headSize = 0;
    const auto put = [&](std::byte v) { head[headSize++] = v; };

    const std::uint8_t b0 = static_cast<std::uint8_t>((frame.fin ? 0x80u : 0x00u) |
                                                      (static_cast<std::uint8_t>(frame.opcode) & 0x0Fu));
    put(static_cast<std::byte>(b0));

    const std::uint8_t maskBit = frame.masked ? 0x80u : 0x00u;
    const std::uint64_t len = frame.payload.size();
    if (len < 126u) {
        put(static_cast<std::byte>(maskBit | static_cast<std::uint8_t>(len)));
    } else if (len <= 0xFFFFu) {
        put(static_cast<std::byte>(maskBit | 126u));
        put(static_cast<std::byte>((len >> 8u) & 0xFFu));
        put(static_cast<std::byte>(len & 0xFFu));
    } else {
        put(static_cast<std::byte>(maskBit | 127u));
        for (int i = 7; i >= 0; --i) {
            put(static_cast<std::byte>((len >> (i * 8)) & 0xFFu));
        }
    }

    std::array<std::uint8_t, 4> maskBytes{};
    if (frame.masked) {
        maskBytes[0] = static_cast<std::uint8_t>((frame.maskKey >> 24u) & 0xFFu);
        maskBytes[1] = static_cast<std::uint8_t>((frame.maskKey >> 16u) & 0xFFu);
        maskBytes[2] = static_cast<std::uint8_t>((frame.maskKey >> 8u) & 0xFFu);
        maskBytes[3] = static_cast<std::uint8_t>(frame.maskKey & 0xFFu);
        for (auto m : maskBytes) put(static_cast<std::byte>(m));
    }

    const usize baseOffset = headSize;
    std::vector<std::byte> out(baseOffset + frame.payload.size());
    std::memcpy(out.data(), head.data(), baseOffset);
    if (!frame.payload.empty()) {
        if (frame.masked) {
            for (usize i = 0; i < frame.payload.size(); ++i) {
                out[baseOffset + i] = static_cast<std::byte>(
                    std::to_integer<std::uint8_t>(frame.payload[i]) ^ maskBytes[i & 3u]);
            }
        } else {
            std::memcpy(out.data() + baseOffset, frame.payload.data(), frame.payload.size());
        }
    }
    return out;
}

NetworkResult<WebSocketFrame> decodeWebSocketFrame(std::span<const std::byte> data,
                                                   usize* outConsumed,
                                                   const WebSocketLimits& limits) {
    if (data.size() < 2u) {
        return std::unexpected(wsErr(NetworkErrorCode::MalformedPacket, "Truncated WebSocket frame header"));
    }
    const std::uint8_t b0 = std::to_integer<std::uint8_t>(data[0]);
    const std::uint8_t b1 = std::to_integer<std::uint8_t>(data[1]);

    WebSocketFrame frame;
    frame.fin = (b0 & 0x80u) != 0u;
    frame.opcode = static_cast<WebSocketOpcode>(b0 & 0x0Fu);
    frame.masked = (b1 & 0x80u) != 0u;

    usize pos = 2u;
    std::uint64_t payloadLen = b1 & 0x7Fu;
    if (payloadLen == 126u) {
        if (data.size() < pos + 2u) {
            return std::unexpected(wsErr(NetworkErrorCode::MalformedPacket, "Truncated 16-bit length"));
        }
        payloadLen = (static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(data[pos])) << 8u) |
                     static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(data[pos + 1u]));
        pos += 2u;
    } else if (payloadLen == 127u) {
        if (data.size() < pos + 8u) {
            return std::unexpected(wsErr(NetworkErrorCode::MalformedPacket, "Truncated 64-bit length"));
        }
        payloadLen = 0;
        for (usize i = 0; i < 8; ++i) {
            payloadLen = (payloadLen << 8u) | static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(data[pos + i]));
        }
        pos += 8u;
    }

    if (payloadLen > limits.maxFrameBytes) {
        return std::unexpected(wsErr(NetworkErrorCode::MessageTooLarge,
                                                  "WebSocket frame exceeds maxFrameBytes"));
    }

    std::array<std::uint8_t, 4> maskBytes{};
    if (frame.masked) {
        if (data.size() < pos + 4u) {
            return std::unexpected(wsErr(NetworkErrorCode::MalformedPacket, "Truncated masking key"));
        }
        for (usize i = 0; i < 4; ++i) maskBytes[i] = std::to_integer<std::uint8_t>(data[pos + i]);
        frame.maskKey = (static_cast<u32>(maskBytes[0]) << 24u) | (static_cast<u32>(maskBytes[1]) << 16u) |
                        (static_cast<u32>(maskBytes[2]) << 8u) | static_cast<u32>(maskBytes[3]);
        pos += 4u;
    }

    if (data.size() - pos < payloadLen) {
        return std::unexpected(wsErr(NetworkErrorCode::MalformedPacket, "Truncated WebSocket payload"));
    }

    frame.payload.resize(static_cast<usize>(payloadLen));
    for (usize i = 0; i < frame.payload.size(); ++i) {
        const std::uint8_t raw = std::to_integer<std::uint8_t>(data[pos + i]);
        frame.payload[i] = static_cast<std::byte>(frame.masked ? (raw ^ maskBytes[i & 3u]) : raw);
    }
    pos += static_cast<usize>(payloadLen);
    if (outConsumed != nullptr) *outConsumed = pos;
    return frame;
}

NetworkStatus webSocketClientHandshake(TcpSocket& socket, std::string_view host, std::string_view path,
                                       CancellationToken cancel) {
    return clientHandshakeImpl(socket, host, path, cancel);
}

NetworkStatus webSocketClientHandshake(TlsStream& stream, std::string_view host, std::string_view path,
                                       CancellationToken cancel) {
    return clientHandshakeImpl(stream, host, path, cancel);
}

NetworkStatus webSocketServerHandshake(TcpSocket& socket, CancellationToken cancel) {
    return serverHandshakeImpl(socket, cancel);
}

NetworkStatus webSocketServerHandshake(TlsStream& stream, CancellationToken cancel) {
    return serverHandshakeImpl(stream, cancel);
}

NetworkStatus webSocketSendFrame(TcpSocket& socket, const WebSocketFrame& frame, CancellationToken cancel) {
    const auto wire = encodeWebSocketFrame(frame);
    return streamSendAll(socket, wire, cancel);
}

NetworkStatus webSocketSendFrame(TlsStream& stream, const WebSocketFrame& frame, CancellationToken cancel) {
    const auto wire = encodeWebSocketFrame(frame);
    return streamSendAll(stream, wire, cancel);
}

NetworkResult<WebSocketFrame> webSocketReceiveFrame(TcpSocket& socket, const WebSocketLimits& limits,
                                                    CancellationToken cancel) {
    return receiveFrameImpl(socket, limits, cancel);
}

NetworkResult<WebSocketFrame> webSocketReceiveFrame(TlsStream& stream, const WebSocketLimits& limits,
                                                    CancellationToken cancel) {
    return receiveFrameImpl(stream, limits, cancel);
}

} // namespace nexoryta
