#pragma once
// UDP 소켓 (Udp 모듈). Socket 위에 데이터그램 의미를 더한다.
//
//   auto sock = nexoryta::UdpSocket::bind(nexoryta::Endpoint::anyIPv4(9000));
//   sock->sendTo(peer, bytes);                       // 한 데이터그램 — 전부 보내거나 오류
//   std::array<std::byte, 1500> buf;
//   auto d = sock->receiveFrom(buf);                  // d->bytes · d->from · d->truncated
//
// 의미
//   경계     한 sendTo = 한 데이터그램. 받는 쪽은 그대로 한 덩어리로 받는다 (스트림처럼 합치거나 나누지 않는다).
//   크기     sendTo 는 payload 가 maxDatagramSize() (IPv4 65507 · IPv6 65527) 를 넘으면 보내기 전에 MessageTooLarge.
//            인터넷 경로에서 IP 조각화를 피하려면 kSafeDatagramSize (1200) 이하를 권장한다 — 큰 데이터그램은 조각 하나만
//            잃어도 통째로 사라진다. 경로 MTU 탐색은 하지 않는다.
//   잘림     받는 버퍼보다 큰 데이터그램은 truncated = true 로 돌려준다 (남은 바이트는 운영체제가 버렸다). 운영체제
//            오류 (ConnectionReset 등) 와 구분된다.
//   신뢰성   없다 — 잃음 · 중복 · 순서 바뀜이 그대로 보인다. 신뢰 전송은 Transport (Enet) 를 쓴다.
//   ICMP     Windows 는 기본으로 SIO_UDP_CONNRESET 을 끈다 (UdpOptions::ignoreConnectionReset) — Genesyra ADR-0261.
// 스레드 안전: Socket 과 같다 (한 객체를 여러 스레드가 동시에 쓰지 않는다).

#include <chrono>

#include <nexoryta/address/Endpoint.hpp>
#include <nexoryta/socket/Socket.hpp>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

inline constexpr usize kMaxUdpPayloadIPv4 = 65507; // 65535 − IPv4 헤더 20 − UDP 헤더 8
inline constexpr usize kMaxUdpPayloadIPv6 = 65527; // 65535 − UDP 헤더 8 (점보그램 제외)
inline constexpr usize kSafeDatagramSize = 1200;   // IPv6 최소 MTU 1280 − 헤더 — 조각화 없이 거의 모든 경로를 지난다
inline constexpr usize kEthernetDatagramSizeIPv4 = 1472; // 1500 − 20 − 8

struct UdpOptions {
    bool reuseAddress = false;
    bool broadcast = false;
    bool dualStack = false;            // IPv6 소켓이 IPv4-mapped 주소도 받는다 (IPV6_V6ONLY = 0)
    bool nonBlocking = false;
    bool ignoreConnectionReset = true; // Windows SIO_UDP_CONNRESET 끄기 (Socket::setUdpIgnoreConnectionReset)
    usize receiveBufferSize = 0;       // 0 = 운영체제 기본
    usize sendBufferSize = 0;
};

struct Datagram {
    usize bytes = 0;
    Endpoint from{};
    bool truncated = false;
};

struct UdpBatchSendEntry {
    Endpoint to{};
    std::span<const std::byte> data;
};

struct UdpBatchReceiveEntry {
    std::span<std::byte> buffer;
    usize bytes = 0;
    Endpoint from{};
    bool truncated = false;
};

class UdpSocket {
public:
    UdpSocket() noexcept = default;

    // 소켓을 열고 local 에 bind 한다 (포트 0 = 운영체제가 고른다 → localEndpoint())
    [[nodiscard]] static NetworkResult<UdpSocket> bind(const Endpoint& local, const UdpOptions& options = {});
    // bind 하지 않은 송신 전용 소켓 (첫 sendTo 때 운영체제가 임시 포트를 준다)
    [[nodiscard]] static NetworkResult<UdpSocket> open(AddressFamily family, const UdpOptions& options = {});

    [[nodiscard]] bool isOpen() const noexcept { return m_socket.isOpen(); }
    NetworkStatus close() noexcept { return m_socket.close(); }
    [[nodiscard]] AddressFamily family() const noexcept { return m_socket.family(); }
    [[nodiscard]] usize maxDatagramSize() const noexcept {
        return family() == AddressFamily::IPv6 ? kMaxUdpPayloadIPv6 : kMaxUdpPayloadIPv4;
    }

    // 한 데이터그램을 보낸다. 운영체제가 일부만 보냈다고 하면 PartialTransfer
    [[nodiscard]] NetworkStatus sendTo(const Endpoint& to, std::span<const std::byte> data);
    [[nodiscard]] NetworkResult<Datagram> receiveFrom(std::span<std::byte> buffer);
    // 읽을 데이터그램이 생길 때까지 (true) 또는 시간 초과 (false)
    [[nodiscard]] NetworkResult<bool> waitReadable(std::chrono::milliseconds timeout) const;

    // 기본 상대 (connect): 이후 send/receive 는 그 상대와만. 다른 주소에서 온 데이터그램은 운영체제가 버린다
    [[nodiscard]] NetworkStatus connect(const Endpoint& peer);
    [[nodiscard]] NetworkStatus send(std::span<const std::byte> data);
    [[nodiscard]] NetworkResult<usize> receive(std::span<std::byte> buffer);

    // 배치 송수신: 실제로 보낸/받은 개수를 돌려준다. 첫 항목에서 실패하면 오류, 일부 처리 뒤 WouldBlock 이면 처리한 개수를 반환
    [[nodiscard]] NetworkResult<usize> sendBatch(std::span<const UdpBatchSendEntry> entries);
    [[nodiscard]] NetworkResult<usize> receiveBatch(std::span<UdpBatchReceiveEntry> entries);

    [[nodiscard]] NetworkStatus joinMulticastGroup(const IpAddress& group, u32 interfaceIndex = 0) {
        return m_socket.joinMulticastGroup(group, interfaceIndex);
    }
    [[nodiscard]] NetworkStatus leaveMulticastGroup(const IpAddress& group, u32 interfaceIndex = 0) {
        return m_socket.leaveMulticastGroup(group, interfaceIndex);
    }
    [[nodiscard]] NetworkStatus setMulticastTtl(u8 hops) { return m_socket.setMulticastTtl(hops); }
    [[nodiscard]] NetworkStatus setMulticastLoopback(bool enable) { return m_socket.setMulticastLoopback(enable); }

    [[nodiscard]] NetworkResult<Endpoint> localEndpoint() const { return m_socket.localEndpoint(); }
    // 옵션 조정 · 다른 API 에 넘기기 위한 안쪽 Socket
    [[nodiscard]] Socket& socket() noexcept { return m_socket; }
    [[nodiscard]] const Socket& socket() const noexcept { return m_socket; }

private:
    explicit UdpSocket(Socket s) noexcept : m_socket(std::move(s)) {}
    [[nodiscard]] static NetworkResult<UdpSocket> create(AddressFamily family, const UdpOptions& options);
    [[nodiscard]] NetworkStatus checkSize(usize size, const Endpoint* to) const;

    Socket m_socket;
};

} // namespace nexoryta
