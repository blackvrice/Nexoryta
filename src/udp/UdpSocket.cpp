#include <nexoryta/udp/UdpSocket.hpp>

#include <format>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

NetworkResult<UdpSocket> UdpSocket::create(AddressFamily family, const UdpOptions& options) {
    auto s = Socket::open(family, SocketType::Datagram);
    if (!s) {
        return std::unexpected(s.error());
    }
    auto apply = [](NetworkStatus st) { return st; };
    if (options.reuseAddress) {
        if (auto ok = apply(s->setReuseAddress(true)); !ok) {
            return std::unexpected(ok.error());
        }
    }
    if (options.broadcast) {
        if (auto ok = s->setBroadcast(true); !ok) {
            return std::unexpected(ok.error());
        }
    }
    if (family == AddressFamily::IPv6) {
        if (auto ok = s->setIPv6Only(!options.dualStack); !ok) {
            return std::unexpected(ok.error());
        }
    }
    if (options.ignoreConnectionReset) {
        if (auto ok = s->setUdpIgnoreConnectionReset(true); !ok) {
            return std::unexpected(ok.error());
        }
    }
    if (options.receiveBufferSize > 0) {
        if (auto ok = s->setReceiveBufferSize(options.receiveBufferSize); !ok) {
            return std::unexpected(ok.error());
        }
    }
    if (options.sendBufferSize > 0) {
        if (auto ok = s->setSendBufferSize(options.sendBufferSize); !ok) {
            return std::unexpected(ok.error());
        }
    }
    if (options.nonBlocking) {
        if (auto ok = s->setNonBlocking(true); !ok) {
            return std::unexpected(ok.error());
        }
    }
    return UdpSocket(std::move(*s));
}

NetworkResult<UdpSocket> UdpSocket::bind(const Endpoint& local, const UdpOptions& options) {
    auto u = create(local.family(), options);
    if (!u) {
        return u;
    }
    if (auto ok = u->m_socket.bind(local); !ok) {
        return std::unexpected(ok.error());
    }
    return u;
}

NetworkResult<UdpSocket> UdpSocket::open(AddressFamily family, const UdpOptions& options) {
    return create(family, options);
}

NetworkStatus UdpSocket::checkSize(usize size, const Endpoint* to) const {
    if (size > maxDatagramSize()) {
        return makeNetworkError(NetworkErrorCode::MessageTooLarge,
                                std::format("datagram of {} bytes exceeds the UDP maximum {}", size, maxDatagramSize()),
                                to != nullptr ? to->toString() : std::string{});
    }
    return {};
}

NetworkStatus UdpSocket::sendTo(const Endpoint& to, std::span<const std::byte> data) {
    if (auto ok = checkSize(data.size(), &to); !ok) {
        return ok;
    }
    auto n = m_socket.sendTo(data, to);
    if (!n) {
        return std::unexpected(n.error());
    }
    if (*n != data.size()) {
        return makeNetworkError(NetworkErrorCode::PartialTransfer,
                                std::format("sent {} of {} datagram bytes", *n, data.size()), to.toString());
    }
    return {};
}

NetworkStatus UdpSocket::send(std::span<const std::byte> data) {
    if (auto ok = checkSize(data.size(), nullptr); !ok) {
        return ok;
    }
    auto n = m_socket.send(data);
    if (!n) {
        return std::unexpected(n.error());
    }
    if (*n != data.size()) {
        return makeNetworkError(NetworkErrorCode::PartialTransfer, std::format("sent {} of {} datagram bytes", *n, data.size()));
    }
    return {};
}

NetworkResult<Datagram> UdpSocket::receiveFrom(std::span<std::byte> buffer) {
    auto r = m_socket.receiveFrom(buffer);
    if (!r) {
        return std::unexpected(r.error());
    }
    return Datagram{r->bytes, r->from, r->truncated};
}

NetworkResult<bool> UdpSocket::waitReadable(std::chrono::milliseconds timeout) const {
    return nexoryta::waitReadable(m_socket, timeout);
}

NetworkStatus UdpSocket::connect(const Endpoint& peer) {
    return m_socket.connect(peer);
}

NetworkResult<usize> UdpSocket::receive(std::span<std::byte> buffer) {
    return m_socket.receive(buffer);
}

NetworkResult<usize> UdpSocket::sendBatch(std::span<const UdpBatchSendEntry> entries) {
    usize sent = 0;
    for (const auto& entry : entries) {
        auto st = sendTo(entry.to, entry.data);
        if (!st) {
            if (sent > 0 && st.error().code == NetworkErrorCode::WouldBlock) {
                return sent;
            }
            return std::unexpected(st.error());
        }
        ++sent;
    }
    return sent;
}

NetworkResult<usize> UdpSocket::receiveBatch(std::span<UdpBatchReceiveEntry> entries) {
    usize received = 0;
    for (auto& entry : entries) {
        auto r = receiveFrom(entry.buffer);
        if (!r) {
            if (received > 0 && r.error().code == NetworkErrorCode::WouldBlock) {
                return received;
            }
            return std::unexpected(r.error());
        }
        entry.bytes = r->bytes;
        entry.from = r->from;
        entry.truncated = r->truncated;
        ++received;
    }
    return received;
}

} // namespace nexoryta
