#include <doctest/doctest.h>

#include <nexoryta/address/Endpoint.hpp>
#include <nexoryta/tcp/Tcp.hpp>
#include <nexoryta/tls/Tls.hpp>

#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace nexoryta;

TEST_CASE("Tls: backend query and self-signed cert generation") {
#if defined(_WIN32)
    CHECK(isTlsSupported());
    CHECK(activeTlsBackend() == TlsBackendKind::SChannel);
    CHECK(tlsBackendName(activeTlsBackend()) == "SChannel");

    auto cert = generateSelfSignedCert("localhost", "test-pass");
    REQUIRE(cert.has_value());
    CHECK(!cert->pkcs12.empty());
    CHECK(!cert->derCert.empty());
#else
    CHECK_FALSE(isTlsSupported());
    CHECK(activeTlsBackend() == TlsBackendKind::None);
#endif
}

#if defined(_WIN32)
TEST_CASE("Tls: loopback TLS 1.2/1.3 handshake, encrypted large payload roundtrip, and clean shutdown") {
    auto serverCert = generateSelfSignedCert("localhost", "srv-secret");
    REQUIRE(serverCert.has_value());

    auto listenerRes = TcpListener::bind(Endpoint{IpAddress::parse("127.0.0.1").value(), 0});
    REQUIRE(listenerRes.has_value());
    auto localEp = listenerRes->localEndpoint();
    REQUIRE(localEp.has_value());

    // 64 KiB 암호화 페이로드 (SChannel 단일 레코드 16 KiB 를 넘어 멀티-레코드 청크 송수신 검증)
    std::vector<std::byte> bigPayload(65536);
    for (usize i = 0; i < bigPayload.size(); ++i) {
        bigPayload[i] = static_cast<std::byte>((i * 31u + 7u) & 0xFFu);
    }

    bool serverOk = false;
    std::string serverErr;
    std::jthread serverThread([&] {
        auto accepted = listenerRes->accept();
        if (!accepted) { serverErr = accepted.error().describe(); return; }

        TlsConfig srvCfg;
        srvCfg.role = TlsRole::Server;
        srvCfg.pkcs12Identity = serverCert->pkcs12;
        srvCfg.pkcs12Password = "srv-secret";

        auto tlsSrv = TlsStream::accept(std::move(accepted->connection), srvCfg);
        if (!tlsSrv) { serverErr = tlsSrv.error().describe(); return; }

        std::vector<std::byte> recvBuf(bigPayload.size());
        if (auto r = tlsSrv->receiveExact(recvBuf); !r) { serverErr = r.error().describe(); return; }
        if (recvBuf != bigPayload) { serverErr = "payload mismatch"; return; }

        const std::string ack = "TLS_OK_64K";
        if (auto s = tlsSrv->sendAll({reinterpret_cast<const std::byte*>(ack.data()), ack.size()}); !s) {
            serverErr = s.error().describe();
            return;
        }
        (void)tlsSrv->shutdown();
        serverOk = true;
    });

    auto tcpCli = TcpSocket::connect(*localEp);
    REQUIRE(tcpCli.has_value());

    TlsConfig cliCfg;
    cliCfg.role = TlsRole::Client;
    cliCfg.serverName = "localhost";
    cliCfg.verifyMode = CertificateVerifyMode::Strict;
    cliCfg.trustedDerCerts.push_back(serverCert->derCert);

    auto tlsCli = TlsStream::connect(std::move(*tcpCli), cliCfg);
    if (!tlsCli) {
        serverThread.join();
        FAIL("Client TLS connect failed: " << tlsCli.error().describe() << " | Server: " << serverErr);
    }
    CHECK(tlsCli->handshakeCompleted());

    const auto info = tlsCli->sessionInfo();
    CHECK(info.backend == TlsBackendKind::SChannel);
    CHECK(info.peerVerified);
    CHECK(info.peerSubject == "localhost");
    CHECK((info.negotiatedVersion == TlsVersion::Tls12 || info.negotiatedVersion == TlsVersion::Tls13));

    REQUIRE(tlsCli->sendAll(bigPayload).has_value());
    std::vector<std::byte> ackBuf(10);
    REQUIRE(tlsCli->receiveExact(ackBuf).has_value());
    CHECK(std::string(reinterpret_cast<const char*>(ackBuf.data()), ackBuf.size()) == "TLS_OK_64K");
    (void)tlsCli->shutdown();

    serverThread.join();
    CHECK(serverOk);
}

TEST_CASE("Tls: reject untrusted certificate and hostname mismatch in Strict mode") {
    auto serverCert = generateSelfSignedCert("localhost", "srv-secret");
    REQUIRE(serverCert.has_value());

    // 1. 신뢰 저장소에 등록되지 않은 자체 서명 인증서 거부 검증
    {
        auto listener = TcpListener::bind(Endpoint{IpAddress::parse("127.0.0.1").value(), 0});
        REQUIRE(listener.has_value());
        auto ep = listener->localEndpoint().value();

        std::thread srv([&] {
            auto acc = listener->accept();
            if (!acc) return;
            TlsConfig sc;
            sc.role = TlsRole::Server;
            sc.pkcs12Identity = serverCert->pkcs12;
            sc.pkcs12Password = "srv-secret";
            (void)TlsStream::accept(std::move(acc->connection), sc);
        });

        auto tcpCli = TcpSocket::connect(ep);
        REQUIRE(tcpCli.has_value());
        TlsConfig cc;
        cc.role = TlsRole::Client;
        cc.serverName = "localhost";
        cc.verifyMode = CertificateVerifyMode::Strict; // trustedDerCerts 비어 있음

        auto res = TlsStream::connect(std::move(*tcpCli), cc);
        CHECK_FALSE(res.has_value());
        if (!res) {
            CHECK(res.error().code == NetworkErrorCode::CertificateVerificationFailed);
        }
        srv.join();
    }

    // 2. 신뢰된 인증서라도 호스트명(serverName)이 다르면 CertificateHostnameMismatch 거부 검증
    {
        auto listener = TcpListener::bind(Endpoint{IpAddress::parse("127.0.0.1").value(), 0});
        REQUIRE(listener.has_value());
        auto ep = listener->localEndpoint().value();

        std::thread srv([&] {
            auto acc = listener->accept();
            if (!acc) return;
            TlsConfig sc;
            sc.role = TlsRole::Server;
            sc.pkcs12Identity = serverCert->pkcs12;
            sc.pkcs12Password = "srv-secret";
            (void)TlsStream::accept(std::move(acc->connection), sc);
        });

        auto tcpCli = TcpSocket::connect(ep);
        REQUIRE(tcpCli.has_value());
        TlsConfig cc;
        cc.role = TlsRole::Client;
        cc.serverName = "wrong-host.example";
        cc.verifyMode = CertificateVerifyMode::Strict;
        cc.trustedDerCerts.push_back(serverCert->derCert);

        auto res = TlsStream::connect(std::move(*tcpCli), cc);
        CHECK_FALSE(res.has_value());
        if (!res) {
            CHECK(res.error().code == NetworkErrorCode::CertificateHostnameMismatch);
        }
        srv.join();
    }
}
#endif
