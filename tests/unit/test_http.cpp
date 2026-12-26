#include <doctest/doctest.h>

#include <nexoryta/address/Endpoint.hpp>
#include <nexoryta/http/Http.hpp>
#include <nexoryta/tcp/Tcp.hpp>
#include <nexoryta/tls/Tls.hpp>

#include <future>
#include <string>

#include "support/TestSupport.hpp"

using namespace nexoryta;

TEST_CASE("Http: encode/parse request, response, chunked body, and limits") {
    HttpRequest req;
    req.method = HttpMethod::Post;
    req.target = "/api/v1/echo";
    req.setHeader("Host", "example.local");
    req.setHeader("Content-Type", "text/plain");
    const std::string body = "hello http";
    req.body.assign(reinterpret_cast<const std::byte*>(body.data()),
                    reinterpret_cast<const std::byte*>(body.data() + body.size()));

    const auto rawReq = encodeHttpRequest(req);
    auto parsedReq = parseHttpRequest(rawReq);
    REQUIRE(parsedReq.has_value());
    CHECK(parsedReq->method == HttpMethod::Post);
    CHECK(parsedReq->target == "/api/v1/echo");
    CHECK(parsedReq->findHeader("host") == "example.local");
    CHECK(parsedReq->body.size() == body.size());

    // Chunked 응답 파싱 검증
    const std::string chunkedRaw =
        "HTTP/1.1 200 OK\r\n"
        "Transfer-Encoding: chunked\r\n"
        "\r\n"
        "5\r\nHello\r\n"
        "6\r\n World\r\n"
        "0\r\n\r\n";
    auto parsedChunked = parseHttpResponse({reinterpret_cast<const std::byte*>(chunkedRaw.data()), chunkedRaw.size()});
    REQUIRE(parsedChunked.has_value());
    CHECK(parsedChunked->statusCode == 200u);
    CHECK(parsedChunked->bodyAsString() == "Hello World");

    // 상한 초과 거부 검증
    HttpLimits tiny;
    tiny.maxBodyBytes = 4u;
    auto rejected = parseHttpResponse({reinterpret_cast<const std::byte*>(chunkedRaw.data()), chunkedRaw.size()}, tiny);
    CHECK_FALSE(rejected.has_value());
}

TEST_CASE("Http: loopback HTTP/1.1 exchange over TCP") {
    auto listener = TcpListener::bind(Endpoint{IpAddress::parse("127.0.0.1").value(), 0});
    REQUIRE(listener.has_value());
    const auto ep = listener->localEndpoint().value();

    std::promise<void> clientDone;
    auto doneFuture = clientDone.get_future();
    test::JoiningThread srv([&] {
        auto acc = listener->accept();
        if (!acc) return;
        (void)httpServeOne(acc->connection, [](const HttpRequest& r) {
            HttpResponse resp;
            resp.statusCode = 200u;
            resp.reasonPhrase = "OK";
            const std::string out = "ECHO:" + r.target;
            resp.body.assign(reinterpret_cast<const std::byte*>(out.data()),
                             reinterpret_cast<const std::byte*>(out.data() + out.size()));
            return resp;
        });
        doneFuture.wait();
    });

    auto cli = TcpSocket::connect(ep);
    REQUIRE(cli.has_value());
    HttpRequest req;
    req.method = HttpMethod::Get;
    req.target = "/health";
    req.setHeader("Host", "127.0.0.1");

    auto resp = httpExchange(*cli, req);
    clientDone.set_value();
    REQUIRE(resp.has_value());
    CHECK(resp->statusCode == 200u);
    CHECK(resp->bodyAsString() == "ECHO:/health");
}

#if defined(_WIN32)
TEST_CASE("Http: loopback HTTPS exchange over TlsStream (SChannel)") {
    auto cert = generateSelfSignedCert("localhost", "http-tls-pw");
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
        sc.pkcs12Password = "http-tls-pw";
        auto tls = TlsStream::accept(std::move(acc->connection), sc);
        if (!tls) return;
        (void)httpServeOne(*tls, [](const HttpRequest& r) {
            HttpResponse resp;
            resp.statusCode = 201u;
            resp.reasonPhrase = "Created";
            const std::string s = "HTTPS:" + r.target;
            resp.body.assign(reinterpret_cast<const std::byte*>(s.data()),
                             reinterpret_cast<const std::byte*>(s.data() + s.size()));
            return resp;
        });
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

    HttpRequest req;
    req.method = HttpMethod::Post;
    req.target = "/secure";
    req.setHeader("Host", "localhost");
    auto resp = httpExchange(*tls, req);
    clientDone.set_value();
    REQUIRE(resp.has_value());
    CHECK(resp->statusCode == 201u);
    CHECK(resp->bodyAsString() == "HTTPS:/secure");
    (void)tls->shutdown();
}
#endif
