#pragma once
// HTTP/1.1 및 HTTPS 클라이언트 · 서버 프로토콜 모듈 (Http 모듈, v0.5.0).
//
// TcpSocket (평문 HTTP/1.1) 및 TlsStream (HTTPS) 위에서 동작한다.
// - Content-Length 및 Transfer-Encoding: chunked 디코딩 지원
// - 헤더 크기 / 바디 크기 보안 상한(HttpLimits) 강제
//
// 스레드 안전: 값 타입 및 상태 없는 프로토콜 함수는 다중 스레드 안전.

#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nexoryta/base/Cancellation.hpp>
#include <nexoryta/base/Error.hpp>
#include <nexoryta/base/Types.hpp>
#include <nexoryta/tcp/Tcp.hpp>
#include <nexoryta/tls/Tls.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

enum class HttpMethod : u8 {
    Get = 0,
    Post,
    Put,
    Delete,
    Head,
    Patch,
    Options,
};

[[nodiscard]] std::string_view httpMethodName(HttpMethod m) noexcept;
[[nodiscard]] NetworkResult<HttpMethod> parseHttpMethod(std::string_view text);

struct HttpHeader {
    std::string name;
    std::string value;
};

struct HttpLimits {
    usize maxHeaderBytes = 64u * 1024u;      // 64 KiB
    usize maxHeaderCount = 128u;
    usize maxBodyBytes = 16u * 1024u * 1024u; // 16 MiB
};

struct HttpRequest {
    HttpMethod method = HttpMethod::Get;
    std::string target = "/";
    std::string version = "HTTP/1.1";
    std::vector<HttpHeader> headers;
    std::vector<std::byte> body;

    void setHeader(std::string name, std::string value);
    [[nodiscard]] std::string_view findHeader(std::string_view name) const noexcept;
};

struct HttpResponse {
    std::string version = "HTTP/1.1";
    u16 statusCode = 200;
    std::string reasonPhrase = "OK";
    std::vector<HttpHeader> headers;
    std::vector<std::byte> body;

    void setHeader(std::string name, std::string value);
    [[nodiscard]] std::string_view findHeader(std::string_view name) const noexcept;
    [[nodiscard]] std::string bodyAsString() const;
};

// 직렬화 / 파싱 (메모리 버퍼 단위)
[[nodiscard]] std::vector<std::byte> encodeHttpRequest(const HttpRequest& req);
[[nodiscard]] std::vector<std::byte> encodeHttpResponse(const HttpResponse& resp);
[[nodiscard]] NetworkResult<HttpRequest> parseHttpRequest(std::span<const std::byte> raw, const HttpLimits& limits = {});
[[nodiscard]] NetworkResult<HttpResponse> parseHttpResponse(std::span<const std::byte> raw, const HttpLimits& limits = {});

// TCP / TLS 스트림 위에서 단일 HTTP/1.1 요청-응답 수행
[[nodiscard]] NetworkResult<HttpResponse> httpExchange(TcpSocket& socket, const HttpRequest& req,
                                                       const HttpLimits& limits = {}, CancellationToken cancel = {});
[[nodiscard]] NetworkResult<HttpResponse> httpExchange(TlsStream& stream, const HttpRequest& req,
                                                       const HttpLimits& limits = {}, CancellationToken cancel = {});

using HttpRequestHandler = std::function<HttpResponse(const HttpRequest&)>;

// TCP / TLS 스트림에서 단일 HTTP/1.1 요청을 수신해 핸들러 응답을 송신한다.
[[nodiscard]] NetworkStatus httpServeOne(TcpSocket& socket, const HttpRequestHandler& handler,
                                         const HttpLimits& limits = {}, CancellationToken cancel = {});
[[nodiscard]] NetworkStatus httpServeOne(TlsStream& stream, const HttpRequestHandler& handler,
                                         const HttpLimits& limits = {}, CancellationToken cancel = {});

} // namespace nexoryta
