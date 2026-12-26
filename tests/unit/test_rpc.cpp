#include <doctest/doctest.h>

#include <nexoryta/address/Endpoint.hpp>
#include <nexoryta/rpc/Rpc.hpp>
#include <nexoryta/tcp/Tcp.hpp>
#include <nexoryta/tls/Tls.hpp>

#include <future>
#include <string>

#include "support/TestSupport.hpp"

using namespace nexoryta;

TEST_CASE("Rpc: encode/decode wire format and router dispatch") {
    RpcMessage msg;
    msg.requestId = 42u;
    msg.kind = RpcMessageKind::Request;
    msg.method = "math.add";
    const std::string p = "10,20";
    msg.payload.assign(reinterpret_cast<const std::byte*>(p.data()),
                       reinterpret_cast<const std::byte*>(p.data() + p.size()));

    auto encoded = encodeRpcMessage(msg);
    REQUIRE(encoded.has_value());
    REQUIRE(encoded->size() > 4u);

    // 앞 4바이트는 길이 접두어이므로 이후 슬라이스를 decodeRpcMessage 로 검증
    auto decoded = decodeRpcMessage(std::span<const std::byte>(encoded->data() + 4u, encoded->size() - 4u));
    REQUIRE(decoded.has_value());
    CHECK(decoded->requestId == 42u);
    CHECK(decoded->kind == RpcMessageKind::Request);
    CHECK(decoded->method == "math.add");
    CHECK(decoded->payload == msg.payload);

    RpcRouter router;
    router.registerMethod("echo", [](std::span<const std::byte> in) -> NetworkResult<std::vector<std::byte>> {
        return std::vector<std::byte>(in.begin(), in.end());
    });
    CHECK(router.hasMethod("echo"));
    CHECK_FALSE(router.hasMethod("missing"));

    RpcMessage missingReq;
    missingReq.requestId = 99u;
    missingReq.method = "missing";
    const auto errResp = router.dispatch(missingReq);
    CHECK(errResp.kind == RpcMessageKind::Error);
    CHECK(errResp.errorCode == 404u);
}

TEST_CASE("Rpc: loopback TCP and TLS RPC call") {
    RpcRouter router;
    router.registerMethod("greet", [](std::span<const std::byte> in) -> NetworkResult<std::vector<std::byte>> {
        const std::string name(reinterpret_cast<const char*>(in.data()), in.size());
        const std::string out = "Hello, " + name + "!";
        return std::vector<std::byte>(reinterpret_cast<const std::byte*>(out.data()),
                                      reinterpret_cast<const std::byte*>(out.data() + out.size()));
    });

    // 1. 평문 TCP RPC
    {
        auto listener = TcpListener::bind(Endpoint{IpAddress::parse("127.0.0.1").value(), 0});
        REQUIRE(listener.has_value());
        const auto ep = listener->localEndpoint().value();

        std::promise<void> clientDone;
        auto doneFuture = clientDone.get_future();
        test::JoiningThread srv([&] {
            auto acc = listener->accept();
            if (!acc) return;
            (void)rpcServeOne(acc->connection, router);
            doneFuture.wait();
        });

        auto cli = TcpSocket::connect(ep);
        REQUIRE(cli.has_value());
        const std::string arg = "Nexoryta";
        auto resp = rpcCall(*cli, 7u, "greet",
                            {reinterpret_cast<const std::byte*>(arg.data()), arg.size()});
        clientDone.set_value();
        REQUIRE(resp.has_value());
        CHECK(resp->kind == RpcMessageKind::Response);
        CHECK(resp->requestId == 7u);
        const std::string out(reinterpret_cast<const char*>(resp->payload.data()), resp->payload.size());
        CHECK(out == "Hello, Nexoryta!");
    }

#if defined(_WIN32)
    // 2. 보안 TLS RPC
    {
        auto cert = generateSelfSignedCert("localhost", "rpc-tls-pw");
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
            sc.pkcs12Password = "rpc-tls-pw";
            auto tls = TlsStream::accept(std::move(acc->connection), sc);
            if (!tls) return;
            (void)rpcServeOne(*tls, router);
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

        const std::string arg = "SecureRPC";
        auto resp = rpcCall(*tls, 100u, "greet",
                            {reinterpret_cast<const std::byte*>(arg.data()), arg.size()});
        clientDone.set_value();
        REQUIRE(resp.has_value());
        CHECK(resp->kind == RpcMessageKind::Response);
        CHECK(resp->requestId == 100u);
        const std::string out(reinterpret_cast<const char*>(resp->payload.data()), resp->payload.size());
        CHECK(out == "Hello, SecureRPC!");
        (void)tls->shutdown();
    }
#endif
}
