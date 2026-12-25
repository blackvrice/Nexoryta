// HTTP/1.1 및 HTTPS 프로토콜 구현 (Http 모듈, v0.5.0).

#include <nexoryta/http/Http.hpp>

#include <algorithm>
#include <charconv>
#include <cstring>
#include <format>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

namespace {

bool iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (usize i = 0; i < a.size(); ++i) {
        const char ca = (a[i] >= 'A' && a[i] <= 'Z') ? static_cast<char>(a[i] - 'A' + 'a') : a[i];
        const char cb = (b[i] >= 'A' && b[i] <= 'Z') ? static_cast<char>(b[i] - 'A' + 'a') : b[i];
        if (ca != cb) return false;
    }
    return true;
}

std::string_view trimSpaces(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

NetworkError httpErr(NetworkErrorCode code, std::string msg) {
    return NetworkError{code, std::move(msg), "http", 0};
}

NetworkResult<std::vector<std::byte>> decodeChunkedBody(std::string_view raw, usize maxBodyBytes) {
    std::vector<std::byte> out;
    usize pos = 0;
    while (pos < raw.size()) {
        const usize crlf = raw.find("\r\n", pos);
        if (crlf == std::string_view::npos) {
            return std::unexpected(httpErr(NetworkErrorCode::MalformedPacket, "chunked: missing size CRLF"));
        }
        std::string_view sizeLine = raw.substr(pos, crlf - pos);
        if (const usize semi = sizeLine.find(';'); semi != std::string_view::npos) {
            sizeLine = sizeLine.substr(0, semi);
        }
        sizeLine = trimSpaces(sizeLine);
        usize chunkSize = 0;
        const auto [ptr, ec] = std::from_chars(sizeLine.data(), sizeLine.data() + sizeLine.size(), chunkSize, 16);
        if (ec != std::errc{} || ptr != sizeLine.data() + sizeLine.size()) {
            return std::unexpected(httpErr(NetworkErrorCode::MalformedPacket, "chunked: invalid hex size"));
        }
        pos = crlf + 2;
        if (chunkSize == 0) {
            return out;
        }
        if (out.size() + chunkSize > maxBodyBytes) {
            return std::unexpected(httpErr(NetworkErrorCode::ResourceLimitExceeded, "chunked: maxBodyBytes exceeded"));
        }
        if (pos + chunkSize + 2 > raw.size()) {
            return std::unexpected(httpErr(NetworkErrorCode::MalformedPacket, "chunked: truncated chunk data"));
        }
        const auto* p = reinterpret_cast<const std::byte*>(raw.data() + pos);
        out.insert(out.end(), p, p + chunkSize);
        pos += chunkSize;
        if (raw.substr(pos, 2) != "\r\n") {
            return std::unexpected(httpErr(NetworkErrorCode::MalformedPacket, "chunked: missing trailing CRLF"));
        }
        pos += 2;
    }
    return std::unexpected(httpErr(NetworkErrorCode::MalformedPacket, "chunked: missing terminating 0 chunk"));
}

template <class StreamT>
NetworkResult<std::vector<std::byte>> readHttpMessageRaw(StreamT& stream, const HttpLimits& limits, CancellationToken cancel) {
    std::vector<std::byte> buf;
    std::vector<std::byte> chunk(4096);
    usize headerEnd = std::string_view::npos;

    // 1. 헤더 끝("\r\n\r\n") 탐색
    while (headerEnd == std::string_view::npos) {
        if (cancel.isCancelled()) return std::unexpected(httpErr(NetworkErrorCode::Cancelled, "HTTP read cancelled"));
        auto n = stream.receive(chunk);
        if (!n) return std::unexpected(n.error());
        if (*n == 0) return std::unexpected(httpErr(NetworkErrorCode::ConnectionClosed, "EOF before HTTP headers completed"));
        buf.insert(buf.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(*n));
        std::string_view sv(reinterpret_cast<const char*>(buf.data()), buf.size());
        headerEnd = sv.find("\r\n\r\n");
        if (headerEnd == std::string_view::npos && buf.size() > limits.maxHeaderBytes) {
            return std::unexpected(httpErr(NetworkErrorCode::ResourceLimitExceeded, "HTTP header exceeds maxHeaderBytes"));
        }
    }

    const usize bodyStart = headerEnd + 4;
    std::string_view headSv(reinterpret_cast<const char*>(buf.data()), headerEnd);

    // Content-Length 또는 Transfer-Encoding: chunked 확인
    usize contentLength = 0;
    bool hasContentLength = false;
    bool isChunked = false;
    usize lineStart = headSv.find("\r\n");
    while (lineStart != std::string_view::npos) {
        lineStart += 2;
        const usize lineEnd = headSv.find("\r\n", lineStart);
        const std::string_view line = (lineEnd == std::string_view::npos)
                                          ? headSv.substr(lineStart)
                                          : headSv.substr(lineStart, lineEnd - lineStart);
        if (const usize colon = line.find(':'); colon != std::string_view::npos) {
            const std::string_view k = trimSpaces(line.substr(0, colon));
            const std::string_view v = trimSpaces(line.substr(colon + 1));
            if (iequals(k, "Content-Length")) {
                const auto [ptr, ec] = std::from_chars(v.data(), v.data() + v.size(), contentLength);
                if (ec != std::errc{} || ptr != v.data() + v.size()) {
                    return std::unexpected(httpErr(NetworkErrorCode::MalformedPacket, "Invalid Content-Length"));
                }
                if (contentLength > limits.maxBodyBytes) {
                    return std::unexpected(httpErr(NetworkErrorCode::ResourceLimitExceeded, "Content-Length exceeds maxBodyBytes"));
                }
                hasContentLength = true;
            } else if (iequals(k, "Transfer-Encoding") && iequals(v, "chunked")) {
                isChunked = true;
            }
        }
        lineStart = lineEnd;
    }

    if (hasContentLength) {
        const usize totalNeed = bodyStart + contentLength;
        while (buf.size() < totalNeed) {
            if (cancel.isCancelled()) return std::unexpected(httpErr(NetworkErrorCode::Cancelled, "HTTP body read cancelled"));
            auto n = stream.receive(chunk);
            if (!n) return std::unexpected(n.error());
            if (*n == 0) return std::unexpected(httpErr(NetworkErrorCode::ConnectionClosed, "EOF during HTTP body"));
            buf.insert(buf.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(*n));
        }
    } else if (isChunked) {
        while (true) {
            std::string_view bodySv(reinterpret_cast<const char*>(buf.data() + bodyStart), buf.size() - bodyStart);
            if (bodySv.find("0\r\n\r\n") != std::string_view::npos) break;
            if (buf.size() - bodyStart > limits.maxBodyBytes) {
                return std::unexpected(httpErr(NetworkErrorCode::ResourceLimitExceeded, "Chunked body exceeds maxBodyBytes"));
            }
            auto n = stream.receive(chunk);
            if (!n) return std::unexpected(n.error());
            if (*n == 0) break;
            buf.insert(buf.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(*n));
        }
    }
    return buf;
}

} // namespace

std::string_view httpMethodName(HttpMethod m) noexcept {
    switch (m) {
    case HttpMethod::Get: return "GET";
    case HttpMethod::Post: return "POST";
    case HttpMethod::Put: return "PUT";
    case HttpMethod::Delete: return "DELETE";
    case HttpMethod::Head: return "HEAD";
    case HttpMethod::Patch: return "PATCH";
    case HttpMethod::Options: return "OPTIONS";
    }
    return "GET";
}

NetworkResult<HttpMethod> parseHttpMethod(std::string_view text) {
    if (text == "GET") return HttpMethod::Get;
    if (text == "POST") return HttpMethod::Post;
    if (text == "PUT") return HttpMethod::Put;
    if (text == "DELETE") return HttpMethod::Delete;
    if (text == "HEAD") return HttpMethod::Head;
    if (text == "PATCH") return HttpMethod::Patch;
    if (text == "OPTIONS") return HttpMethod::Options;
    return std::unexpected(httpErr(NetworkErrorCode::MalformedPacket, "Unknown HTTP method"));
}

void HttpRequest::setHeader(std::string name, std::string value) {
    for (auto& h : headers) {
        if (iequals(h.name, name)) {
            h.value = std::move(value);
            return;
        }
    }
    headers.push_back({std::move(name), std::move(value)});
}

std::string_view HttpRequest::findHeader(std::string_view name) const noexcept {
    for (const auto& h : headers) {
        if (iequals(h.name, name)) return h.value;
    }
    return {};
}

void HttpResponse::setHeader(std::string name, std::string value) {
    for (auto& h : headers) {
        if (iequals(h.name, name)) {
            h.value = std::move(value);
            return;
        }
    }
    headers.push_back({std::move(name), std::move(value)});
}

std::string_view HttpResponse::findHeader(std::string_view name) const noexcept {
    for (const auto& h : headers) {
        if (iequals(h.name, name)) return h.value;
    }
    return {};
}

std::string HttpResponse::bodyAsString() const {
    return std::string(reinterpret_cast<const char*>(body.data()), body.size());
}

std::vector<std::byte> encodeHttpRequest(const HttpRequest& req) {
    std::string head = std::format("{} {} {}\r\n", httpMethodName(req.method), req.target.empty() ? "/" : req.target,
                                   req.version.empty() ? "HTTP/1.1" : req.version);
    bool hasCL = false;
    for (const auto& h : req.headers) {
        if (iequals(h.name, "Content-Length")) hasCL = true;
        head += std::format("{}: {}\r\n", h.name, h.value);
    }
    if (!hasCL && !req.body.empty()) {
        head += std::format("Content-Length: {}\r\n", req.body.size());
    }
    head += "\r\n";

    std::vector<std::byte> out(head.size() + req.body.size());
    std::memcpy(out.data(), head.data(), head.size());
    if (!req.body.empty()) {
        std::memcpy(out.data() + head.size(), req.body.data(), req.body.size());
    }
    return out;
}

std::vector<std::byte> encodeHttpResponse(const HttpResponse& resp) {
    std::string head = std::format("{} {} {}\r\n", resp.version.empty() ? "HTTP/1.1" : resp.version, resp.statusCode,
                                   resp.reasonPhrase.empty() ? "OK" : resp.reasonPhrase);
    bool hasCL = false;
    for (const auto& h : resp.headers) {
        if (iequals(h.name, "Content-Length")) hasCL = true;
        head += std::format("{}: {}\r\n", h.name, h.value);
    }
    if (!hasCL) {
        head += std::format("Content-Length: {}\r\n", resp.body.size());
    }
    head += "\r\n";

    std::vector<std::byte> out(head.size() + resp.body.size());
    std::memcpy(out.data(), head.data(), head.size());
    if (!resp.body.empty()) {
        std::memcpy(out.data() + head.size(), resp.body.data(), resp.body.size());
    }
    return out;
}

NetworkResult<HttpRequest> parseHttpRequest(std::span<const std::byte> raw, const HttpLimits& limits) {
    std::string_view sv(reinterpret_cast<const char*>(raw.data()), raw.size());
    const usize headerEnd = sv.find("\r\n\r\n");
    if (headerEnd == std::string_view::npos) {
        return std::unexpected(httpErr(NetworkErrorCode::MalformedPacket, "Missing HTTP header terminator"));
    }
    if (headerEnd > limits.maxHeaderBytes) {
        return std::unexpected(httpErr(NetworkErrorCode::ResourceLimitExceeded, "Header exceeds maxHeaderBytes"));
    }

    const usize firstCrlf = sv.find("\r\n");
    const std::string_view startLine = sv.substr(0, firstCrlf);
    const usize sp1 = startLine.find(' ');
    const usize sp2 = (sp1 == std::string_view::npos) ? std::string_view::npos : startLine.find(' ', sp1 + 1);
    if (sp1 == std::string_view::npos || sp2 == std::string_view::npos) {
        return std::unexpected(httpErr(NetworkErrorCode::MalformedPacket, "Invalid HTTP request line"));
    }

    auto method = parseHttpMethod(startLine.substr(0, sp1));
    if (!method) return std::unexpected(method.error());

    HttpRequest req;
    req.method = *method;
    req.target = std::string(startLine.substr(sp1 + 1, sp2 - sp1 - 1));
    req.version = std::string(startLine.substr(sp2 + 1));

    usize pos = firstCrlf + 2;
    while (pos < headerEnd) {
        const usize next = sv.find("\r\n", pos);
        const usize end = (next == std::string_view::npos || next > headerEnd) ? headerEnd : next;
        const std::string_view line = sv.substr(pos, end - pos);
        const usize colon = line.find(':');
        if (colon == std::string_view::npos) {
            return std::unexpected(httpErr(NetworkErrorCode::MalformedPacket, "Malformed HTTP header line"));
        }
        if (req.headers.size() >= limits.maxHeaderCount) {
            return std::unexpected(httpErr(NetworkErrorCode::ResourceLimitExceeded, "Too many HTTP headers"));
        }
        req.headers.push_back({std::string(trimSpaces(line.substr(0, colon))),
                               std::string(trimSpaces(line.substr(colon + 1)))});
        pos = end + 2;
    }

    const std::string_view bodySv = sv.substr(headerEnd + 4);
    if (iequals(req.findHeader("Transfer-Encoding"), "chunked")) {
        auto decoded = decodeChunkedBody(bodySv, limits.maxBodyBytes);
        if (!decoded) return std::unexpected(decoded.error());
        req.body = std::move(*decoded);
    } else if (!bodySv.empty()) {
        if (bodySv.size() > limits.maxBodyBytes) {
            return std::unexpected(httpErr(NetworkErrorCode::ResourceLimitExceeded, "HTTP body exceeds maxBodyBytes"));
        }
        const auto* p = reinterpret_cast<const std::byte*>(bodySv.data());
        req.body.assign(p, p + bodySv.size());
    }
    return req;
}

NetworkResult<HttpResponse> parseHttpResponse(std::span<const std::byte> raw, const HttpLimits& limits) {
    std::string_view sv(reinterpret_cast<const char*>(raw.data()), raw.size());
    const usize headerEnd = sv.find("\r\n\r\n");
    if (headerEnd == std::string_view::npos) {
        return std::unexpected(httpErr(NetworkErrorCode::MalformedPacket, "Missing HTTP header terminator"));
    }
    if (headerEnd > limits.maxHeaderBytes) {
        return std::unexpected(httpErr(NetworkErrorCode::ResourceLimitExceeded, "Header exceeds maxHeaderBytes"));
    }

    const usize firstCrlf = sv.find("\r\n");
    const std::string_view startLine = sv.substr(0, firstCrlf);
    const usize sp1 = startLine.find(' ');
    if (sp1 == std::string_view::npos) {
        return std::unexpected(httpErr(NetworkErrorCode::MalformedPacket, "Invalid HTTP status line"));
    }
    const usize sp2 = startLine.find(' ', sp1 + 1);
    const std::string_view codeSv = (sp2 == std::string_view::npos)
                                        ? startLine.substr(sp1 + 1)
                                        : startLine.substr(sp1 + 1, sp2 - sp1 - 1);
    u16 code = 0;
    const auto [ptr, ec] = std::from_chars(codeSv.data(), codeSv.data() + codeSv.size(), code);
    if (ec != std::errc{} || ptr != codeSv.data() + codeSv.size()) {
        return std::unexpected(httpErr(NetworkErrorCode::MalformedPacket, "Invalid HTTP status code"));
    }

    HttpResponse resp;
    resp.version = std::string(startLine.substr(0, sp1));
    resp.statusCode = code;
    resp.reasonPhrase = (sp2 == std::string_view::npos) ? std::string{} : std::string(startLine.substr(sp2 + 1));

    usize pos = firstCrlf + 2;
    while (pos < headerEnd) {
        const usize next = sv.find("\r\n", pos);
        const usize end = (next == std::string_view::npos || next > headerEnd) ? headerEnd : next;
        const std::string_view line = sv.substr(pos, end - pos);
        const usize colon = line.find(':');
        if (colon == std::string_view::npos) {
            return std::unexpected(httpErr(NetworkErrorCode::MalformedPacket, "Malformed HTTP response header"));
        }
        if (resp.headers.size() >= limits.maxHeaderCount) {
            return std::unexpected(httpErr(NetworkErrorCode::ResourceLimitExceeded, "Too many HTTP headers"));
        }
        resp.headers.push_back({std::string(trimSpaces(line.substr(0, colon))),
                                std::string(trimSpaces(line.substr(colon + 1)))});
        pos = end + 2;
    }

    const std::string_view bodySv = sv.substr(headerEnd + 4);
    if (iequals(resp.findHeader("Transfer-Encoding"), "chunked")) {
        auto decoded = decodeChunkedBody(bodySv, limits.maxBodyBytes);
        if (!decoded) return std::unexpected(decoded.error());
        resp.body = std::move(*decoded);
    } else if (!bodySv.empty()) {
        if (bodySv.size() > limits.maxBodyBytes) {
            return std::unexpected(httpErr(NetworkErrorCode::ResourceLimitExceeded, "HTTP body exceeds maxBodyBytes"));
        }
        const auto* p = reinterpret_cast<const std::byte*>(bodySv.data());
        resp.body.assign(p, p + bodySv.size());
    }
    return resp;
}

NetworkResult<HttpResponse> httpExchange(TcpSocket& socket, const HttpRequest& req, const HttpLimits& limits,
                                         CancellationToken cancel) {
    const auto wire = encodeHttpRequest(req);
    if (auto st = socket.sendAll(wire, cancel); !st) return std::unexpected(st.error());
    auto raw = readHttpMessageRaw(socket, limits, cancel);
    if (!raw) return std::unexpected(raw.error());
    return parseHttpResponse(*raw, limits);
}

NetworkResult<HttpResponse> httpExchange(TlsStream& stream, const HttpRequest& req, const HttpLimits& limits,
                                         CancellationToken cancel) {
    const auto wire = encodeHttpRequest(req);
    if (auto st = stream.sendAll(wire, cancel); !st) return std::unexpected(st.error());
    auto raw = readHttpMessageRaw(stream, limits, cancel);
    if (!raw) return std::unexpected(raw.error());
    return parseHttpResponse(*raw, limits);
}

NetworkStatus httpServeOne(TcpSocket& socket, const HttpRequestHandler& handler, const HttpLimits& limits,
                           CancellationToken cancel) {
    auto raw = readHttpMessageRaw(socket, limits, cancel);
    if (!raw) return std::unexpected(raw.error());
    auto req = parseHttpRequest(*raw, limits);
    if (!req) return std::unexpected(req.error());
    const HttpResponse resp = handler(*req);
    return socket.sendAll(encodeHttpResponse(resp), cancel);
}

NetworkStatus httpServeOne(TlsStream& stream, const HttpRequestHandler& handler, const HttpLimits& limits,
                           CancellationToken cancel) {
    auto raw = readHttpMessageRaw(stream, limits, cancel);
    if (!raw) return std::unexpected(raw.error());
    auto req = parseHttpRequest(*raw, limits);
    if (!req) return std::unexpected(req.error());
    const HttpResponse resp = handler(*req);
    return stream.sendAll(encodeHttpResponse(resp), cancel);
}

} // namespace nexoryta
