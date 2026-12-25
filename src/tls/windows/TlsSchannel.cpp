// Windows SChannel (SSPI + CryptoAPI) 기반 TLS 1.2 / 1.3 구현 (Tls 모듈, v0.4.0).
// 자체 암호 알고리즘을 구현하지 않고 OS 검증 SChannel 스택만 호출한다.

#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <wincrypt.h>
#include <schannel.h>
#include <security.h>

#include <nexoryta/tls/Tls.hpp>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <format>
#include <string>
#include <vector>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

namespace {

std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<usize>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string wideToUtf8(const wchar_t* ws) {
    if (!ws || !*ws) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(static_cast<usize>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws, -1, out.data(), n - 1, nullptr, nullptr);
    return out;
}

NetworkError tlsErr(NetworkErrorCode code, std::string msg, SECURITY_STATUS ss = 0, std::string ctx = {}) {
    return NetworkError{
        .code = code,
        .message = std::move(msg),
        .context = std::move(ctx),
        .systemCode = static_cast<i32>(ss),
    };
}

DWORD enabledProtocolsMask(TlsRole role, TlsVersion minV, TlsVersion maxV) noexcept {
    const bool isServer = (role == TlsRole::Server);
    const DWORD tls12 = isServer ? SP_PROT_TLS1_2_SERVER : SP_PROT_TLS1_2_CLIENT;
    // Windows SCHANNEL_CRED 에서 0 은 OS 기본 정책(TLS 1.2 / 1.3 자동 협상)을 사용한다.
    // 명시적으로 TLS 1.2 전용으로 고정할 때만 SP_PROT_TLS1_2_* 비트를 설정한다.
    if (minV == TlsVersion::Tls12 && maxV == TlsVersion::Tls12) {
        return tls12;
    }
    return 0;
}

std::string certSubjectName(PCCERT_CONTEXT cert) {
    if (!cert) return {};
    wchar_t buf[512]{};
    const DWORD n = CertGetNameStringW(cert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, buf, 512);
    if (n <= 1) return {};
    return wideToUtf8(buf);
}

bool matchHostnameSimple(std::string_view expected, std::string_view subject) noexcept {
    if (expected.empty() || subject.empty()) return false;
    auto ieq = [](char a, char b) noexcept {
        auto lower = [](char c) noexcept { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; };
        return lower(a) == lower(b);
    };
    if (expected.size() == subject.size() && std::equal(expected.begin(), expected.end(), subject.begin(), ieq)) {
        return true;
    }
    // 단순 와일드카드 (*.example.com)
    if (subject.size() > 2 && subject[0] == '*' && subject[1] == '.') {
        const std::string_view suffix = subject.substr(1); // ".example.com"
        if (expected.size() > suffix.size()) {
            const std::string_view tail = expected.substr(expected.size() - suffix.size());
            if (std::equal(tail.begin(), tail.end(), suffix.begin(), ieq)) {
                return true;
            }
        }
    }
    return false;
}

NetworkStatus verifyPeerCert(PCCERT_CONTEXT peerCert, const TlsConfig& cfg, std::string& outSubject, bool& outVerified) {
    outVerified = false;
    if (!peerCert) {
        return std::unexpected(tlsErr(NetworkErrorCode::CertificateVerificationFailed, "peer presented no certificate"));
    }
    outSubject = certSubjectName(peerCert);

    if (cfg.verifyMode == CertificateVerifyMode::InsecureSkipVerify) {
        outVerified = false;
        return {};
    }

    // 1. 유효 기간 검사
    if (CertVerifyTimeValidity(nullptr, peerCert->pCertInfo) != 0) {
        return std::unexpected(tlsErr(NetworkErrorCode::CertificateExpired, "peer certificate is expired or not yet valid"));
    }

    // 2. 커스텀 trustedDerCerts 에 직접 일치하는 인증서(프라이빗 PKI / 테스트용 자체 서명)가 있는지 확인
    bool trustedByPin = false;
    for (const auto& der : cfg.trustedDerCerts) {
        if (der.size() == peerCert->cbCertEncoded &&
            std::memcmp(der.data(), peerCert->pbCertEncoded, der.size()) == 0) {
            trustedByPin = true;
            break;
        }
    }

    if (!trustedByPin) {
        // OS 신뢰 저장소 + 선택적 커스텀 CA 메모리 스토어 체인 검증
        HCERTSTORE extraStore = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, nullptr);
        if (extraStore) {
            for (const auto& der : cfg.trustedDerCerts) {
                CertAddEncodedCertificateToStore(extraStore, X509_ASN_ENCODING,
                                                 reinterpret_cast<const BYTE*>(der.data()),
                                                 static_cast<DWORD>(der.size()), CERT_STORE_ADD_USE_EXISTING, nullptr);
            }
        }

        CERT_CHAIN_PARA chainPara{};
        chainPara.cbSize = sizeof(chainPara);
        PCCERT_CHAIN_CONTEXT chainCtx = nullptr;
        const BOOL ok = CertGetCertificateChain(nullptr, peerCert, nullptr, extraStore, &chainPara, 0, nullptr, &chainCtx);
        if (extraStore) CertCloseStore(extraStore, 0);
        if (!ok || !chainCtx) {
            return std::unexpected(tlsErr(NetworkErrorCode::CertificateVerificationFailed, "CertGetCertificateChain failed"));
        }

        const std::wstring wHost = utf8ToWide(cfg.serverName);
        SSL_EXTRA_CERT_CHAIN_POLICY_PARA sslPara{};
        sslPara.cbSize = sizeof(sslPara);
        sslPara.dwAuthType = (cfg.role == TlsRole::Client) ? AUTHTYPE_SERVER : AUTHTYPE_CLIENT;
        if (cfg.verifyMode == CertificateVerifyMode::Strict && cfg.role == TlsRole::Client && !wHost.empty()) {
            sslPara.pwszServerName = const_cast<LPWSTR>(wHost.c_str());
        } else {
            constexpr DWORD kIgnoreCertCnInvalid = 0x00001000u;
            sslPara.fdwChecks = kIgnoreCertCnInvalid;
        }

        CERT_CHAIN_POLICY_PARA policyPara{};
        policyPara.cbSize = sizeof(policyPara);
        policyPara.pvExtraPolicyPara = &sslPara;
        CERT_CHAIN_POLICY_STATUS policyStatus{};
        policyStatus.cbSize = sizeof(policyStatus);

        const BOOL polOk = CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chainCtx, &policyPara, &policyStatus);
        CertFreeCertificateChain(chainCtx);

        if (!polOk || policyStatus.dwError != 0) {
            const DWORD errCode = policyStatus.dwError;
            if (errCode == static_cast<DWORD>(CERT_E_CN_NO_MATCH)) {
                return std::unexpected(tlsErr(NetworkErrorCode::CertificateHostnameMismatch,
                                              "peer certificate hostname does not match serverName",
                                              static_cast<SECURITY_STATUS>(errCode), cfg.serverName));
            }
            if (errCode == static_cast<DWORD>(CERT_E_EXPIRED)) {
                return std::unexpected(tlsErr(NetworkErrorCode::CertificateExpired, "peer certificate expired",
                                              static_cast<SECURITY_STATUS>(errCode)));
            }
            return std::unexpected(tlsErr(NetworkErrorCode::CertificateVerificationFailed,
                                          "peer certificate chain verification failed",
                                          static_cast<SECURITY_STATUS>(errCode), outSubject));
        }
        outVerified = true;
        return {};
    }

    // 핀닝된 커스텀 인증서의 경우 Strict 모드에서 호스트명(CN) 검사 수행
    if (cfg.verifyMode == CertificateVerifyMode::Strict && cfg.role == TlsRole::Client && !cfg.serverName.empty()) {
        if (!matchHostnameSimple(cfg.serverName, outSubject)) {
            return std::unexpected(tlsErr(NetworkErrorCode::CertificateHostnameMismatch,
                                          std::format("certificate subject '{}' does not match '{}'", outSubject, cfg.serverName),
                                          0, cfg.serverName));
        }
    }

    outVerified = true;
    return {};
}

} // namespace

TlsBackendKind activeTlsBackend() noexcept { return TlsBackendKind::SChannel; }
bool isTlsSupported() noexcept { return true; }

std::string_view tlsBackendName(TlsBackendKind kind) noexcept {
    switch (kind) {
    case TlsBackendKind::None: return "None";
    case TlsBackendKind::SChannel: return "SChannel";
    case TlsBackendKind::OpenSsl: return "OpenSSL";
    case TlsBackendKind::SecureTransport: return "SecureTransport";
    }
    return "None";
}

std::string_view tlsVersionName(TlsVersion ver) noexcept {
    switch (ver) {
    case TlsVersion::Auto: return "Auto";
    case TlsVersion::Tls12: return "TLS 1.2";
    case TlsVersion::Tls13: return "TLS 1.3";
    }
    return "Auto";
}

NetworkResult<SelfSignedCertBundle> generateSelfSignedCert(std::string_view commonName, std::string_view password) {
    if (commonName.empty()) {
        return std::unexpected(tlsErr(NetworkErrorCode::InvalidArgument, "commonName must not be empty"));
    }

    static std::atomic<u64> s_seq{0};
    const std::wstring containerName =
        std::format(L"NexorytaTempCert_{}_{}", GetCurrentProcessId(), s_seq.fetch_add(1, std::memory_order_relaxed));

    HCRYPTPROV hProv = 0;
    if (!CryptAcquireContextW(&hProv, containerName.c_str(), MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET)) {
        return std::unexpected(tlsErr(NetworkErrorCode::SystemError, "CryptAcquireContextW failed",
                                      static_cast<SECURITY_STATUS>(GetLastError())));
    }

    struct ProvGuard {
        HCRYPTPROV prov;
        std::wstring name;
        ~ProvGuard() {
            if (prov) CryptReleaseContext(prov, 0);
            HCRYPTPROV tmp = 0;
            CryptAcquireContextW(&tmp, name.c_str(), MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET);
        }
    } provGuard{hProv, containerName};

    HCRYPTKEY hKey = 0;
    // RSA 2048-bit key exchange 키 생성
    if (!CryptGenKey(hProv, AT_KEYEXCHANGE, (2048u << 16) | CRYPT_EXPORTABLE, &hKey)) {
        return std::unexpected(tlsErr(NetworkErrorCode::SystemError, "CryptGenKey failed",
                                      static_cast<SECURITY_STATUS>(GetLastError())));
    }
    CryptDestroyKey(hKey);

    const std::wstring subjectStr = L"CN=" + utf8ToWide(commonName);
    DWORD encodedSize = 0;
    if (!CertStrToNameW(X509_ASN_ENCODING, subjectStr.c_str(), CERT_X500_NAME_STR, nullptr, nullptr, &encodedSize, nullptr)) {
        return std::unexpected(tlsErr(NetworkErrorCode::InvalidArgument, "CertStrToNameW sizing failed"));
    }
    std::vector<BYTE> encodedName(encodedSize);
    if (!CertStrToNameW(X509_ASN_ENCODING, subjectStr.c_str(), CERT_X500_NAME_STR, nullptr, encodedName.data(), &encodedSize, nullptr)) {
        return std::unexpected(tlsErr(NetworkErrorCode::InvalidArgument, "CertStrToNameW failed"));
    }

    CERT_NAME_BLOB subjectBlob{encodedSize, encodedName.data()};
    CRYPT_KEY_PROV_INFO keyProvInfo{};
    keyProvInfo.pwszContainerName = const_cast<LPWSTR>(containerName.c_str());
    keyProvInfo.pwszProvName = const_cast<LPWSTR>(MS_ENH_RSA_AES_PROV_W);
    keyProvInfo.dwProvType = PROV_RSA_AES;
    keyProvInfo.dwKeySpec = AT_KEYEXCHANGE;

    CRYPT_ALGORITHM_IDENTIFIER sigAlg{};
    sigAlg.pszObjId = const_cast<LPSTR>(szOID_RSA_SHA256RSA);

    SYSTEMTIME stStart{};
    GetSystemTime(&stStart);
    SYSTEMTIME stEnd = stStart;
    stEnd.wYear += 1;

    PCCERT_CONTEXT cert = CertCreateSelfSignCertificate(hProv, &subjectBlob, 0, &keyProvInfo, &sigAlg, &stStart, &stEnd, nullptr);
    if (!cert) {
        return std::unexpected(tlsErr(NetworkErrorCode::SystemError, "CertCreateSelfSignCertificate failed",
                                      static_cast<SECURITY_STATUS>(GetLastError())));
    }

    SelfSignedCertBundle bundle;
    bundle.derCert.resize(cert->cbCertEncoded);
    std::memcpy(bundle.derCert.data(), cert->pbCertEncoded, cert->cbCertEncoded);

    HCERTSTORE memStore = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, nullptr);
    if (!memStore) {
        CertFreeCertificateContext(cert);
        return std::unexpected(tlsErr(NetworkErrorCode::SystemError, "CertOpenStore failed"));
    }
    CertAddCertificateContextToStore(memStore, cert, CERT_STORE_ADD_ALWAYS, nullptr);
    CertFreeCertificateContext(cert);

    const std::wstring wPass = utf8ToWide(password);
    CRYPT_DATA_BLOB pfxBlob{};
    if (!PFXExportCertStoreEx(memStore, &pfxBlob, wPass.c_str(), nullptr, EXPORT_PRIVATE_KEYS | REPORT_NOT_ABLE_TO_EXPORT_PRIVATE_KEY)) {
        CertCloseStore(memStore, 0);
        return std::unexpected(tlsErr(NetworkErrorCode::SystemError, "PFXExportCertStoreEx sizing failed",
                                      static_cast<SECURITY_STATUS>(GetLastError())));
    }
    std::vector<BYTE> pfxBytes(pfxBlob.cbData);
    pfxBlob.pbData = pfxBytes.data();
    if (!PFXExportCertStoreEx(memStore, &pfxBlob, wPass.c_str(), nullptr, EXPORT_PRIVATE_KEYS)) {
        CertCloseStore(memStore, 0);
        return std::unexpected(tlsErr(NetworkErrorCode::SystemError, "PFXExportCertStoreEx failed",
                                      static_cast<SECURITY_STATUS>(GetLastError())));
    }
    CertCloseStore(memStore, 0);

    bundle.pkcs12.resize(pfxBlob.cbData);
    std::memcpy(bundle.pkcs12.data(), pfxBytes.data(), pfxBlob.cbData);
    return bundle;
}

struct TlsStream::Impl {
    TcpSocket socket;
    TlsConfig config;
    CredHandle cred{};
    CtxtHandle ctxt{};
    bool hasCred = false;
    bool hasCtxt = false;
    bool handshakeDone = false;
    bool peerClosed = false;
    HCERTSTORE pfxStore = nullptr;
    PCCERT_CONTEXT ownCert = nullptr;
    SecPkgContext_StreamSizes streamSizes{};
    TlsSessionInfo info{};
    std::vector<std::byte> encRecvBuf;
    std::vector<std::byte> plainRecvBuf;
    usize plainOffset = 0;

    ~Impl() { cleanup(); }

    void cleanup() noexcept {
        if (hasCtxt) {
            DeleteSecurityContext(&ctxt);
            hasCtxt = false;
        }
        if (hasCred) {
            FreeCredentialsHandle(&cred);
            hasCred = false;
        }
        if (ownCert) {
            CertFreeCertificateContext(ownCert);
            ownCert = nullptr;
        }
        if (pfxStore) {
            CertCloseStore(pfxStore, 0);
            pfxStore = nullptr;
        }
    }

    NetworkStatus loadIdentityAndAcquireCred() {
        if (!config.pkcs12Identity.empty()) {
            CRYPT_DATA_BLOB blob{};
            blob.cbData = static_cast<DWORD>(config.pkcs12Identity.size());
            blob.pbData = reinterpret_cast<BYTE*>(const_cast<std::byte*>(config.pkcs12Identity.data()));
            const std::wstring wPass = utf8ToWide(config.pkcs12Password);
            pfxStore = PFXImportCertStore(&blob, wPass.c_str(), CRYPT_EXPORTABLE | CRYPT_USER_KEYSET);
            if (!pfxStore) {
                return std::unexpected(tlsErr(NetworkErrorCode::InvalidArgument, "PFXImportCertStore failed",
                                              static_cast<SECURITY_STATUS>(GetLastError())));
            }
            ownCert = CertFindCertificateInStore(pfxStore, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0,
                                                 CERT_FIND_HAS_PRIVATE_KEY, nullptr, nullptr);
            if (!ownCert) {
                return std::unexpected(tlsErr(NetworkErrorCode::InvalidArgument, "PKCS#12 bundle contains no private key"));
            }
        } else if (config.role == TlsRole::Server) {
            return std::unexpected(tlsErr(NetworkErrorCode::InvalidArgument, "TLS server requires pkcs12Identity"));
        }

        SCHANNEL_CRED scred{};
        scred.dwVersion = SCHANNEL_CRED_VERSION;
        scred.grbitEnabledProtocols = enabledProtocolsMask(config.role, config.minVersion, config.maxVersion);
        if (ownCert) {
            scred.cCreds = 1;
            scred.paCred = &ownCert;
        }
        if (config.role == TlsRole::Client) {
            scred.dwFlags = SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS | SCH_USE_STRONG_CRYPTO;
        } else {
            scred.dwFlags = SCH_USE_STRONG_CRYPTO;
        }

        const ULONG usage = (config.role == TlsRole::Server) ? SECPKG_CRED_INBOUND : SECPKG_CRED_OUTBOUND;
        TimeStamp expiry{};
        const SECURITY_STATUS ss = AcquireCredentialsHandleW(
            nullptr, const_cast<LPWSTR>(UNISP_NAME_W), usage, nullptr, &scred, nullptr, nullptr, &cred, &expiry);
        if (ss != SEC_E_OK) {
            return std::unexpected(tlsErr(NetworkErrorCode::TlsHandshakeFailed, "AcquireCredentialsHandleW failed", ss));
        }
        hasCred = true;
        return {};
    }

    NetworkStatus queryConnectionInfo() {
        const SECURITY_STATUS sz = QueryContextAttributesW(&ctxt, SECPKG_ATTR_STREAM_SIZES, &streamSizes);
        if (sz != SEC_E_OK) {
            return std::unexpected(tlsErr(NetworkErrorCode::TlsHandshakeFailed, "QueryContextAttributes(STREAM_SIZES) failed", sz));
        }
        info.backend = TlsBackendKind::SChannel;
        SecPkgContext_ConnectionInfo ci{};
        if (QueryContextAttributesW(&ctxt, SECPKG_ATTR_CONNECTION_INFO, &ci) == SEC_E_OK) {
#if defined(SP_PROT_TLS1_3_CLIENT) && defined(SP_PROT_TLS1_3_SERVER)
            if (ci.dwProtocol & (SP_PROT_TLS1_3_CLIENT | SP_PROT_TLS1_3_SERVER)) {
                info.negotiatedVersion = TlsVersion::Tls13;
            } else
#endif
            if (ci.dwProtocol & (SP_PROT_TLS1_2_CLIENT | SP_PROT_TLS1_2_SERVER)) {
                info.negotiatedVersion = TlsVersion::Tls12;
            }
            info.cipherSuite = std::format("alg=0x{:x}/{}bit", ci.aiCipher, ci.dwCipherStrength);
        }
        return {};
    }

    NetworkStatus doClientHandshake(CancellationToken cancel) {
        const std::wstring wServer = utf8ToWide(config.serverName);
        const ULONG flags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY |
                            ISC_REQ_EXTENDED_ERROR | ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM |
                            (ownCert ? ISC_REQ_USE_SUPPLIED_CREDS : 0u);
        ULONG outFlags = 0;
        TimeStamp expiry{};

        // 1단계: 초기 ClientHello 생성
        SecBuffer outBuf{0, SECBUFFER_TOKEN, nullptr};
        SecBufferDesc outDesc{SECBUFFER_VERSION, 1, &outBuf};
        SECURITY_STATUS ss = InitializeSecurityContextW(
            &cred, nullptr, wServer.empty() ? nullptr : const_cast<LPWSTR>(wServer.c_str()), flags, 0, 0, nullptr, 0,
            &ctxt, &outDesc, &outFlags, &expiry);
        if (ss != SEC_I_CONTINUE_NEEDED && ss != SEC_E_OK) {
            return std::unexpected(tlsErr(NetworkErrorCode::TlsHandshakeFailed, "Initial ClientHello failed", ss));
        }
        hasCtxt = true;

        if (outBuf.cbBuffer > 0 && outBuf.pvBuffer) {
            auto sendSt = socket.sendAll(
                {reinterpret_cast<const std::byte*>(outBuf.pvBuffer), outBuf.cbBuffer}, cancel);
            FreeContextBuffer(outBuf.pvBuffer);
            if (!sendSt) return sendSt;
        }

        // 2단계: 핸드셰이크 루프
        std::vector<std::byte> ioChunk(16384);
        while (ss == SEC_I_CONTINUE_NEEDED || ss == SEC_E_INCOMPLETE_MESSAGE) {
            if (cancel.isCancelled()) {
                return std::unexpected(tlsErr(NetworkErrorCode::Cancelled, "TLS client handshake cancelled"));
            }
            if (encRecvBuf.empty() || ss == SEC_E_INCOMPLETE_MESSAGE) {
                auto rec = socket.receive(ioChunk);
                if (!rec) return std::unexpected(rec.error());
                if (*rec == 0) {
                    return std::unexpected(tlsErr(NetworkErrorCode::TlsHandshakeFailed, "Peer closed during TLS handshake"));
                }
                encRecvBuf.insert(encRecvBuf.end(), ioChunk.begin(), ioChunk.begin() + static_cast<std::ptrdiff_t>(*rec));
            }

            SecBuffer inBufs[2]{};
            inBufs[0] = {static_cast<ULONG>(encRecvBuf.size()), SECBUFFER_TOKEN, encRecvBuf.data()};
            inBufs[1] = {0, SECBUFFER_EMPTY, nullptr};
            SecBufferDesc inDesc{SECBUFFER_VERSION, 2, inBufs};

            SecBuffer outBuf2{0, SECBUFFER_TOKEN, nullptr};
            SecBufferDesc outDesc2{SECBUFFER_VERSION, 1, &outBuf2};

            ss = InitializeSecurityContextW(
                &cred, &ctxt, wServer.empty() ? nullptr : const_cast<LPWSTR>(wServer.c_str()), flags, 0, 0, &inDesc, 0,
                nullptr, &outDesc2, &outFlags, &expiry);

            if (ss == SEC_E_INCOMPLETE_MESSAGE) {
                if (outBuf2.pvBuffer) FreeContextBuffer(outBuf2.pvBuffer);
                continue;
            }

            if (outBuf2.cbBuffer > 0 && outBuf2.pvBuffer) {
                auto sendSt = socket.sendAll(
                    {reinterpret_cast<const std::byte*>(outBuf2.pvBuffer), outBuf2.cbBuffer}, cancel);
                FreeContextBuffer(outBuf2.pvBuffer);
                if (!sendSt) return sendSt;
            }

            if (inBufs[1].BufferType == SECBUFFER_EXTRA && inBufs[1].cbBuffer > 0) {
                const usize extra = inBufs[1].cbBuffer;
                std::memmove(encRecvBuf.data(), encRecvBuf.data() + (encRecvBuf.size() - extra), extra);
                encRecvBuf.resize(extra);
            } else {
                encRecvBuf.clear();
            }

            if (ss == SEC_I_INCOMPLETE_CREDENTIALS) {
                ss = SEC_I_CONTINUE_NEEDED;
                continue;
            }
            if (ss != SEC_E_OK && ss != SEC_I_CONTINUE_NEEDED) {
                return std::unexpected(tlsErr(NetworkErrorCode::TlsHandshakeFailed, "TLS client handshake failed", ss));
            }
        }

        // 피어 서버 인증서 검증
        PCCERT_CONTEXT peerCert = nullptr;
        if (QueryContextAttributesW(&ctxt, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &peerCert) == SEC_E_OK && peerCert) {
            auto vSt = verifyPeerCert(peerCert, config, info.peerSubject, info.peerVerified);
            CertFreeCertificateContext(peerCert);
            if (!vSt) return vSt;
        } else if (config.verifyMode != CertificateVerifyMode::InsecureSkipVerify) {
            return std::unexpected(tlsErr(NetworkErrorCode::CertificateVerificationFailed, "Failed to query server certificate"));
        }

        if (auto qSt = queryConnectionInfo(); !qSt) return qSt;
        handshakeDone = true;
        return {};
    }

    NetworkStatus doServerHandshake(CancellationToken cancel) {
        const ULONG flags = ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT | ASC_REQ_CONFIDENTIALITY |
                            ASC_REQ_EXTENDED_ERROR | ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_STREAM |
                            (config.requireClientCert ? ASC_REQ_MUTUAL_AUTH : 0u);
        ULONG outFlags = 0;
        TimeStamp expiry{};
        SECURITY_STATUS ss = SEC_I_CONTINUE_NEEDED;
        bool firstCall = true;

        std::vector<std::byte> ioChunk(16384);
        while (ss == SEC_I_CONTINUE_NEEDED || ss == SEC_E_INCOMPLETE_MESSAGE) {
            if (cancel.isCancelled()) {
                return std::unexpected(tlsErr(NetworkErrorCode::Cancelled, "TLS server handshake cancelled"));
            }
            if (encRecvBuf.empty() || ss == SEC_E_INCOMPLETE_MESSAGE) {
                auto rec = socket.receive(ioChunk);
                if (!rec) return std::unexpected(rec.error());
                if (*rec == 0) {
                    return std::unexpected(tlsErr(NetworkErrorCode::TlsHandshakeFailed, "Client closed during TLS handshake"));
                }
                encRecvBuf.insert(encRecvBuf.end(), ioChunk.begin(), ioChunk.begin() + static_cast<std::ptrdiff_t>(*rec));
            }

            SecBuffer inBufs[2]{};
            inBufs[0] = {static_cast<ULONG>(encRecvBuf.size()), SECBUFFER_TOKEN, encRecvBuf.data()};
            inBufs[1] = {0, SECBUFFER_EMPTY, nullptr};
            SecBufferDesc inDesc{SECBUFFER_VERSION, 2, inBufs};

            SecBuffer outBuf{0, SECBUFFER_TOKEN, nullptr};
            SecBufferDesc outDesc{SECBUFFER_VERSION, 1, &outBuf};

            ss = AcceptSecurityContext(
                &cred, firstCall ? nullptr : &ctxt, &inDesc, flags, 0, firstCall ? &ctxt : nullptr,
                &outDesc, &outFlags, &expiry);

            if (ss == SEC_E_INCOMPLETE_MESSAGE) {
                if (outBuf.pvBuffer) FreeContextBuffer(outBuf.pvBuffer);
                continue;
            }
            if (firstCall && (ss == SEC_I_CONTINUE_NEEDED || ss == SEC_E_OK)) {
                hasCtxt = true;
                firstCall = false;
            }

            if (outBuf.cbBuffer > 0 && outBuf.pvBuffer) {
                auto sendSt = socket.sendAll(
                    {reinterpret_cast<const std::byte*>(outBuf.pvBuffer), outBuf.cbBuffer}, cancel);
                FreeContextBuffer(outBuf.pvBuffer);
                if (!sendSt) return sendSt;
            }

            if (inBufs[1].BufferType == SECBUFFER_EXTRA && inBufs[1].cbBuffer > 0) {
                const usize extra = inBufs[1].cbBuffer;
                std::memmove(encRecvBuf.data(), encRecvBuf.data() + (encRecvBuf.size() - extra), extra);
                encRecvBuf.resize(extra);
            } else {
                encRecvBuf.clear();
            }

            if (ss != SEC_E_OK && ss != SEC_I_CONTINUE_NEEDED) {
                return std::unexpected(tlsErr(NetworkErrorCode::TlsHandshakeFailed, "TLS server handshake failed", ss));
            }
        }

        // Mutual TLS: 클라이언트 인증서 요구 시 검증
        if (config.requireClientCert) {
            PCCERT_CONTEXT clientCert = nullptr;
            if (QueryContextAttributesW(&ctxt, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &clientCert) == SEC_E_OK && clientCert) {
                auto vSt = verifyPeerCert(clientCert, config, info.peerSubject, info.peerVerified);
                CertFreeCertificateContext(clientCert);
                if (!vSt) return vSt;
                info.mutualTlsAuthenticated = true;
            } else {
                return std::unexpected(tlsErr(NetworkErrorCode::CertificateVerificationFailed,
                                              "Mutual TLS required but client presented no certificate"));
            }
        }

        if (auto qSt = queryConnectionInfo(); !qSt) return qSt;
        handshakeDone = true;
        return {};
    }

    NetworkResult<usize> sendChunk(std::span<const std::byte> data) {
        if (!handshakeDone || !socket.isOpen()) {
            return std::unexpected(tlsErr(NetworkErrorCode::InvalidState, "TlsStream is not connected"));
        }
        if (data.empty()) return 0;

        const usize chunkLen = std::min<usize>(data.size(), streamSizes.cbMaximumMessage);
        std::vector<std::byte> wire(streamSizes.cbHeader + chunkLen + streamSizes.cbTrailer);
        std::memcpy(wire.data() + streamSizes.cbHeader, data.data(), chunkLen);

        SecBuffer bufs[4]{};
        bufs[0] = {streamSizes.cbHeader, SECBUFFER_STREAM_HEADER, wire.data()};
        bufs[1] = {static_cast<ULONG>(chunkLen), SECBUFFER_DATA, wire.data() + streamSizes.cbHeader};
        bufs[2] = {streamSizes.cbTrailer, SECBUFFER_STREAM_TRAILER, wire.data() + streamSizes.cbHeader + chunkLen};
        bufs[3] = {0, SECBUFFER_EMPTY, nullptr};
        SecBufferDesc desc{SECBUFFER_VERSION, 4, bufs};

        const SECURITY_STATUS ss = EncryptMessage(&ctxt, 0, &desc, 0);
        if (ss != SEC_E_OK) {
            return std::unexpected(tlsErr(NetworkErrorCode::TlsHandshakeFailed, "EncryptMessage failed", ss));
        }
        const usize totalWire = bufs[0].cbBuffer + bufs[1].cbBuffer + bufs[2].cbBuffer;
        if (auto st = socket.sendAll({wire.data(), totalWire}); !st) {
            return std::unexpected(st.error());
        }
        return chunkLen;
    }

    NetworkResult<usize> recvSome(std::span<std::byte> out) {
        if (!handshakeDone) {
            return std::unexpected(tlsErr(NetworkErrorCode::InvalidState, "TlsStream is not connected"));
        }
        if (out.empty()) return 0;

        auto drainPlain = [&]() -> usize {
            const usize avail = plainRecvBuf.size() - plainOffset;
            if (avail == 0) return 0;
            const usize take = std::min(avail, out.size());
            std::memcpy(out.data(), plainRecvBuf.data() + plainOffset, take);
            plainOffset += take;
            if (plainOffset == plainRecvBuf.size()) {
                plainRecvBuf.clear();
                plainOffset = 0;
            }
            return take;
        };

        if (const usize got = drainPlain(); got > 0) return got;
        if (peerClosed) return 0;

        std::vector<std::byte> ioChunk(16384);
        while (true) {
            if (!encRecvBuf.empty()) {
                SecBuffer bufs[4]{};
                bufs[0] = {static_cast<ULONG>(encRecvBuf.size()), SECBUFFER_DATA, encRecvBuf.data()};
                bufs[1] = {0, SECBUFFER_EMPTY, nullptr};
                bufs[2] = {0, SECBUFFER_EMPTY, nullptr};
                bufs[3] = {0, SECBUFFER_EMPTY, nullptr};
                SecBufferDesc desc{SECBUFFER_VERSION, 4, bufs};

                const SECURITY_STATUS ss = DecryptMessage(&ctxt, &desc, 0, nullptr);
                if (ss == SEC_E_OK || ss == SEC_I_CONTEXT_EXPIRED || ss == SEC_I_RENEGOTIATE) {
                    const SecBuffer* dataBuf = nullptr;
                    const SecBuffer* extraBuf = nullptr;
                    for (const auto& b : bufs) {
                        if (b.BufferType == SECBUFFER_DATA && b.cbBuffer > 0) dataBuf = &b;
                        if (b.BufferType == SECBUFFER_EXTRA && b.cbBuffer > 0) extraBuf = &b;
                    }
                    if (dataBuf) {
                        const auto* p = reinterpret_cast<const std::byte*>(dataBuf->pvBuffer);
                        plainRecvBuf.insert(plainRecvBuf.end(), p, p + dataBuf->cbBuffer);
                    }
                    if (extraBuf) {
                        const usize extra = extraBuf->cbBuffer;
                        std::memmove(encRecvBuf.data(), extraBuf->pvBuffer, extra);
                        encRecvBuf.resize(extra);
                    } else {
                        encRecvBuf.clear();
                    }
                    if (ss == SEC_I_CONTEXT_EXPIRED) {
                        peerClosed = true;
                    }
                    if (const usize got = drainPlain(); got > 0) return got;
                    if (peerClosed) return 0;
                    continue;
                }
                if (ss != SEC_E_INCOMPLETE_MESSAGE) {
                    return std::unexpected(tlsErr(NetworkErrorCode::TlsHandshakeFailed, "DecryptMessage failed", ss));
                }
            }

            auto rec = socket.receive(ioChunk);
            if (!rec) return std::unexpected(rec.error());
            if (*rec == 0) {
                peerClosed = true;
                return 0;
            }
            encRecvBuf.insert(encRecvBuf.end(), ioChunk.begin(), ioChunk.begin() + static_cast<std::ptrdiff_t>(*rec));
        }
    }

    NetworkStatus sendCloseNotify() noexcept {
        if (!hasCtxt || !socket.isOpen()) return {};
        try {
            DWORD shutType = SCHANNEL_SHUTDOWN;
            SecBuffer shutBuf{sizeof(shutType), SECBUFFER_TOKEN, &shutType};
            SecBufferDesc shutDesc{SECBUFFER_VERSION, 1, &shutBuf};
            if (ApplyControlToken(&ctxt, &shutDesc) == SEC_E_OK) {
                SecBuffer outBuf{0, SECBUFFER_TOKEN, nullptr};
                SecBufferDesc outDesc{SECBUFFER_VERSION, 1, &outBuf};
                ULONG outFlags = 0;
                TimeStamp expiry{};
                SECURITY_STATUS ss = SEC_E_OK;
                if (config.role == TlsRole::Client) {
                    const ULONG flags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY |
                                        ISC_REQ_EXTENDED_ERROR | ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM;
                    ss = InitializeSecurityContextW(&cred, &ctxt, nullptr, flags, 0, 0, nullptr, 0, nullptr, &outDesc, &outFlags, &expiry);
                } else {
                    const ULONG flags = ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT | ASC_REQ_CONFIDENTIALITY |
                                        ASC_REQ_EXTENDED_ERROR | ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_STREAM;
                    ss = AcceptSecurityContext(&cred, &ctxt, nullptr, flags, 0, nullptr, &outDesc, &outFlags, &expiry);
                }
                if ((ss == SEC_E_OK || ss == SEC_I_CONTEXT_EXPIRED) && outBuf.cbBuffer > 0 && outBuf.pvBuffer) {
                    (void)socket.sendAll({reinterpret_cast<const std::byte*>(outBuf.pvBuffer), outBuf.cbBuffer});
                    FreeContextBuffer(outBuf.pvBuffer);
                }
            }
        } catch (...) {
        }
        return socket.gracefulClose();
    }
};

TlsStream::TlsStream() noexcept = default;
TlsStream::TlsStream(std::unique_ptr<Impl> impl) noexcept : m_impl(std::move(impl)) {}
TlsStream::~TlsStream() {
    if (m_impl) {
        (void)m_impl->sendCloseNotify();
    }
}
TlsStream::TlsStream(TlsStream&&) noexcept = default;
TlsStream& TlsStream::operator=(TlsStream&&) noexcept = default;

NetworkResult<TlsStream> TlsStream::connect(TcpSocket socket, const TlsConfig& config, CancellationToken cancel) {
    auto impl = std::make_unique<Impl>();
    impl->socket = std::move(socket);
    impl->config = config;
    impl->config.role = TlsRole::Client;
    if (impl->config.handshakeTimeout.count() > 0) {
        (void)impl->socket.setReadTimeout(impl->config.handshakeTimeout);
        (void)impl->socket.setWriteTimeout(impl->config.handshakeTimeout);
    }
    if (auto st = impl->loadIdentityAndAcquireCred(); !st) return std::unexpected(st.error());
    if (auto st = impl->doClientHandshake(cancel); !st) return std::unexpected(st.error());
    return TlsStream(std::move(impl));
}

NetworkResult<TlsStream> TlsStream::accept(TcpSocket socket, const TlsConfig& config, CancellationToken cancel) {
    auto impl = std::make_unique<Impl>();
    impl->socket = std::move(socket);
    impl->config = config;
    impl->config.role = TlsRole::Server;
    if (impl->config.handshakeTimeout.count() > 0) {
        (void)impl->socket.setReadTimeout(impl->config.handshakeTimeout);
        (void)impl->socket.setWriteTimeout(impl->config.handshakeTimeout);
    }
    if (auto st = impl->loadIdentityAndAcquireCred(); !st) return std::unexpected(st.error());
    if (auto st = impl->doServerHandshake(cancel); !st) return std::unexpected(st.error());
    return TlsStream(std::move(impl));
}

bool TlsStream::isOpen() const noexcept { return m_impl && m_impl->socket.isOpen(); }
bool TlsStream::handshakeCompleted() const noexcept { return m_impl && m_impl->handshakeDone; }
TlsSessionInfo TlsStream::sessionInfo() const { return m_impl ? m_impl->info : TlsSessionInfo{}; }

NetworkResult<usize> TlsStream::send(std::span<const std::byte> data) {
    if (!m_impl) return std::unexpected(tlsErr(NetworkErrorCode::InvalidState, "empty TlsStream"));
    return m_impl->sendChunk(data);
}

NetworkStatus TlsStream::sendAll(std::span<const std::byte> data, CancellationToken cancel) {
    usize sent = 0;
    while (sent < data.size()) {
        if (cancel.isCancelled()) {
            return std::unexpected(tlsErr(NetworkErrorCode::Cancelled, "TlsStream::sendAll cancelled"));
        }
        auto n = send(data.subspan(sent));
        if (!n) return std::unexpected(n.error());
        if (*n == 0) return std::unexpected(tlsErr(NetworkErrorCode::ConnectionClosed, "TlsStream closed during sendAll"));
        sent += *n;
    }
    return {};
}

NetworkResult<usize> TlsStream::receive(std::span<std::byte> buffer) {
    if (!m_impl) return std::unexpected(tlsErr(NetworkErrorCode::InvalidState, "empty TlsStream"));
    return m_impl->recvSome(buffer);
}

NetworkStatus TlsStream::receiveExact(std::span<std::byte> buffer, CancellationToken cancel) {
    usize got = 0;
    while (got < buffer.size()) {
        if (cancel.isCancelled()) {
            return std::unexpected(tlsErr(NetworkErrorCode::Cancelled, "TlsStream::receiveExact cancelled"));
        }
        auto n = receive(buffer.subspan(got));
        if (!n) return std::unexpected(n.error());
        if (*n == 0) return std::unexpected(tlsErr(NetworkErrorCode::ConnectionClosed, "TlsStream closed during receiveExact"));
        got += *n;
    }
    return {};
}

NetworkStatus TlsStream::shutdown() noexcept {
    if (!m_impl) return {};
    return m_impl->sendCloseNotify();
}

NetworkStatus TlsStream::close() noexcept {
    if (!m_impl) return {};
    auto st = m_impl->socket.close();
    m_impl->cleanup();
    return st;
}

TcpSocket& TlsStream::underlyingSocket() noexcept { return m_impl->socket; }
const TcpSocket& TlsStream::underlyingSocket() const noexcept { return m_impl->socket; }

} // namespace nexoryta
