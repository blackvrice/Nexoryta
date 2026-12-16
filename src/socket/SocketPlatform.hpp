#pragma once
// Socket 모듈 내부: 운영체제 헤더와 플랫폼 함수. 공개 헤더에 새지 않는다 (tools/check_module_deps.cmake).
// 구현: src/socket/windows/SocketWindows.cpp · src/socket/posix/SocketPosix.cpp

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/types.h>
#endif

#include <string>
#include <string_view>

#include <nexoryta/socket/Socket.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE::detail {

#if defined(_WIN32)
using NativeHandle = SOCKET;
using SockLen = int;
using IoSize = int; // send/recv 길이 인자
#else
using NativeHandle = int;
using SockLen = socklen_t;
using IoSize = size_t;
#endif

[[nodiscard]] inline NativeHandle toHandle(NativeSocket s) noexcept {
    return static_cast<NativeHandle>(s);
}
[[nodiscard]] inline NativeSocket fromHandle(NativeHandle h) noexcept {
    return static_cast<NativeSocket>(h);
}

// 소켓 라이브러리 초기화 (Windows WSAStartup, 한 번). POSIX: SIGPIPE 를 막는 설정은 송신마다 (MSG_NOSIGNAL · SO_NOSIGPIPE)
[[nodiscard]] NetworkStatus ensureSocketRuntime();
[[nodiscard]] int lastSocketError() noexcept;
[[nodiscard]] NetworkErrorCode mapSocketError(int code) noexcept;
[[nodiscard]] bool isWouldBlockError(int code) noexcept;
[[nodiscard]] bool isInProgressError(int code) noexcept;
[[nodiscard]] bool isMessageSizeError(int code) noexcept;
[[nodiscard]] bool isInterruptedError(int code) noexcept;
int closeNative(NativeSocket s) noexcept;
[[nodiscard]] NetworkStatus setNativeNonBlocking(NativeSocket s, bool enable);
// 새 소켓에 플랫폼별 기본값 (macOS SO_NOSIGPIPE, close-on-exec)
void configureNewSocket(NativeSocket s) noexcept;
// 송신 플래그 (Linux MSG_NOSIGNAL)
[[nodiscard]] int sendFlags() noexcept;
// 데이터그램 수신: 잘림을 알아낸다 (Windows WSAEMSGSIZE · POSIX recvmsg MSG_TRUNC)
[[nodiscard]] NetworkResult<ReceiveFromResult> receiveFromNative(Socket& socket, std::span<std::byte> buffer,
                                                                 bool timeoutConfigured);
[[nodiscard]] NetworkResult<usize> sendBuffersNative(Socket& socket,
                                                     std::span<const std::span<const std::byte>> buffers,
                                                     bool timeoutConfigured);
[[nodiscard]] NetworkResult<usize> receiveBuffersNative(Socket& socket,
                                                        std::span<const std::span<std::byte>> buffers,
                                                        bool timeoutConfigured);
[[nodiscard]] NetworkStatus setTimeoutOption(NativeSocket s, int option, std::chrono::milliseconds timeout);
[[nodiscard]] NetworkStatus setUdpConnReset(NativeSocket s, bool ignore);
[[nodiscard]] NetworkStatus setExclusiveAddr(NativeSocket s, bool enable);
[[nodiscard]] NetworkResult<usize> pollNative(std::span<PollEntry> entries, int timeoutMs);

// 운영체제 오류 → NetworkError (systemCode 에 원래 번호, message 에 무엇을 하다가)
[[nodiscard]] std::unexpected<NetworkError> socketError(std::string_view what, int code, std::string context = {});
// 블로킹 소켓에 시간 제한이 걸렸을 때의 WouldBlock 은 Timeout 으로 본다
[[nodiscard]] std::unexpected<NetworkError> ioError(std::string_view what, int code, bool timeoutConfigured,
                                                    std::string context = {});

// Endpoint ↔ sockaddr
[[nodiscard]] SockLen toSockaddr(const Endpoint& ep, sockaddr_storage& out) noexcept;
[[nodiscard]] NetworkResult<Endpoint> fromSockaddr(const sockaddr_storage& in, SockLen len);

} // namespace nexoryta::detail
