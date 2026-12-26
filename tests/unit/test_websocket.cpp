#include <doctest/doctest.h>

#include <nexoryta/address/Endpoint.hpp>
#include <nexoryta/tcp/Tcp.hpp>
#include <nexoryta/tls/Tls.hpp>
#include <nexoryta/websocket/WebSocket.hpp>

#include <future>
#include <string>

#include "support/TestSupport.hpp"

using namespace nexoryta;

TEST_CASE("WebSocket: RFC 6455 Sec-WebSocket-Accept vector and frame encode/decode") {
    // RFC 6455 Section 1.3 공식 테스트 벡터
    CHECK(computeWebSocketAccept("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

    // 마스킹 + 16비트 확장 길이 프레임 왕복 검증
    WebSocketFrame f;
    f.fin = true;
    f.opcode = WebSocketOpcode::Binary;
    f.masked = true;
    f.maskKey = 0x37FA213Du;
    f.payload.resize(300u);
    for (usize i = 0; i < f.payload.size(); ++i) {
        f.payload[i] = static_cast<std::byte>(i & 0xFFu);
    }

    const auto wire = encodeWebSocketFrame(f);
    usize consumed = 0;
    auto decoded = decodeWebSocketFrame(wire, &consumed);
    REQUIRE(decoded.has_value());
    CHECK(consumed == wire.size());
    CHECK(decoded->fin);
    CHECK(decoded->opcode == WebSocketOpcode::Binary);
    CHECK(decoded->masked);
    CHECK(decoded->maskKey == 0x37FA213Du);
    CHECK(decoded->payload == f.payload);
}

TEST_CASE("WebSocket: loopback ws:// handshake and text frame roundtrip") {
    auto listener = TcpListener::bind(Endpoint{IpAddress::parse("127.0.0.1").value(), 0});
    REQUIRE(listener.has_value());
    const auto ep = listener->localEndpoint().value();

    std::promise<void> clientDone;
    auto doneFuture = clientDone.get_future();
    test::JoiningThread srv([&] {
        auto acc = listener->accept();
        if (!acc) return;
        if (!webSocketServerHandshake(acc->connection)) return;
        auto msg = webSocketReceiveFrame(acc->connection);
        if (!msg) return;
        WebSocketFrame reply;
        reply.opcode = WebSocketOpcode::Text;
        const std::string s = "WS_ECHO:" + msg->payloadAsString();
        reply.payload.assign(reinterpret_cast<const std::byte*>(s.data()),
                             reinterpret_cast<const std::byte*>(s.data() + s.size()));
        (void)webSocketSendFrame(acc->connection, reply);
        doneFuture.wait();
    });

    auto cli = TcpSocket::connect(ep);
    REQUIRE(cli.has_value());
    REQUIRE(webSocketClientHandshake(*cli, "127.0.0.1", "/ws").has_value());

    WebSocketFrame send;
    send.opcode = WebSocketOpcode::Text;
    send.masked = true;
    send.maskKey = 0x11223344u;
    const std::string txt = "hello-ws";
    send.payload.assign(reinterpret_cast<const std::byte*>(txt.data()),
                        reinterpret_cast<const std::byte*>(txt.data() + txt.size()));
    REQUIRE(webSocketSendFrame(*cli, send).has_value());

    auto resp = webSocketReceiveFrame(*cli);
    clientDone.set_value();
    REQUIRE(resp.has_value());
    CHECK(resp->opcode == WebSocketOpcode::Text);
    CHECK(resp->payloadAsString() == "WS_ECHO:hello-ws");
}

#if defined(_WIN32)
TEST_CASE("WebSocket: loopback wss:// handshake and frame over TLS") {
    auto cert = generateSelfSignedCert("localhost", "ws-tls-pw");
    REQUIRE(cert.has_value());

    auto listener = TcpListener::bind(Endpoint{IpAddress::parse("127.0.0.1").value(), 0});
    REQUIRE(listener.has_value());
    const auto ep = listener->localEndpoint().value();

    std::promise<void> clientDone;
    auto doneFuture = clientDone.get_future();
    test::JoiningThread srv([&] {
        auto acc = listener->accept();
        if (!acc) return;
        TlsConfig sc;
        sc.role = TlsRole::Server;
        sc.pkcs12Identity = cert->pkcs12;
        sc.pkcs12Password = "ws-tls-pw";
        auto tls = TlsStream::accept(std::move(acc->connection), sc);
        if (!tls) return;
        if (!webSocketServerHandshake(*tls)) return;
        auto f = webSocketReceiveFrame(*tls);
        if (!f) return;
        WebSocketFrame reply;
        reply.opcode = WebSocketOpcode::Text;
        const std::string s = "WSS:" + f->payloadAsString();
        reply.payload.assign(reinterpret_cast<const std::byte*>(s.data()),
                             reinterpret_cast<const std::byte*>(s.data() + s.size()));
        (void)webSocketSendFrame(*tls, reply);
        doneFuture.wait();
        (void)tls->shutdown();
    });

    auto tcp = TcpSocket::connect(ep);
    REQUIRE(tcp.has_value());
    TlsConfig cc;
    cc.role = TlsRole::Client;
    cc.serverName = "localhost";
    cc.verifyMode = CertificateVerifyMode::Strict;
    cc.trustedDerCerts.push_back(cert->derCert);
    auto tls = TlsStream::connect(std::move(*tcp), cc);
    REQUIRE(tls.has_value());

    REQUIRE(webSocketClientHandshake(*tls, "localhost", "/wss").has_value());
    WebSocketFrame send;
    send.opcode = WebSocketOpcode::Text;
    send.masked = true;
    send.maskKey = 0xAABBCCDDu;
    const std::string txt = "secure-ws";
    send.payload.assign(reinterpret_cast<const std::byte*>(txt.data()),
                        reinterpret_cast<const std::byte*>(txt.data() + txt.size()));
    REQUIRE(webSocketSendFrame(*tls, send).has_value());

    auto resp = webSocketReceiveFrame(*tls);
    clientDone.set_value();
    REQUIRE(resp.has_value());
    CHECK(resp->payloadAsString() == "WSS:secure-ws");
    (void)tls->shutdown();
}
#endif
