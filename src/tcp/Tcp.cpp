#include <nexoryta/tcp/Tcp.hpp>

#include <algorithm>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

namespace {

NetworkStatus applyStreamOptions(Socket& s, const TcpOptions& opt, bool applyNonBlocking) {
    if (auto ok = s.setNoDelay(opt.noDelay); !ok) {
        return ok;
    }
    if (opt.keepAlive) {
        if (auto ok = s.setKeepAlive(true); !ok) {
            return ok;
        }
    }
    if (opt.receiveBufferSize > 0) {
        if (auto ok = s.setReceiveBufferSize(opt.receiveBufferSize); !ok) {
            return ok;
        }
    }
    if (opt.sendBufferSize > 0) {
        if (auto ok = s.setSendBufferSize(opt.sendBufferSize); !ok) {
            return ok;
        }
    }
    if (opt.timeouts.read.count() > 0) {
        if (auto ok = s.setReceiveTimeout(opt.timeouts.read); !ok) {
            return ok;
        }
    }
    if (opt.timeouts.write.count() > 0) {
        if (auto ok = s.setSendTimeout(opt.timeouts.write); !ok) {
            return ok;
        }
    }
    if (applyNonBlocking && opt.nonBlocking) {
        if (auto ok = s.setNonBlocking(true); !ok) {
            return ok;
        }
    }
    return {};
}

} // namespace

NetworkResult<TcpSocket> TcpSocket::connect(const Endpoint& remote, const TcpOptions& options, CancellationToken cancel) {
    if (cancel.isCancelled()) {
        return makeNetworkError(NetworkErrorCode::Cancelled, "TCP connect cancelled before start", remote.toString());
    }
    auto sock = Socket::open(remote.family(), SocketType::Stream);
    if (!sock) {
        return std::unexpected(sock.error());
    }
    if (auto ok = applyStreamOptions(*sock, options, false); !ok) {
        return std::unexpected(ok.error());
    }

    const bool useTimedPoll = options.timeouts.connect.count() > 0 || cancel.canBeCancelled();
    if (!useTimedPoll && !options.nonBlocking) {
        if (auto ok = sock->connect(remote); !ok) {
            return std::unexpected(ok.error());
        }
        return TcpSocket(std::move(*sock), ConnectionState::Connected);
    }

    if (auto ok = sock->setNonBlocking(true); !ok) {
        return std::unexpected(ok.error());
    }

    auto st = sock->connect(remote);
    if (st) {
        if (!options.nonBlocking) {
            if (auto restore = sock->setNonBlocking(false); !restore) {
                return std::unexpected(restore.error());
            }
        }
        return TcpSocket(std::move(*sock), ConnectionState::Connected);
    }

    if (st.error().code != NetworkErrorCode::InProgress && st.error().code != NetworkErrorCode::WouldBlock) {
        return std::unexpected(st.error());
    }

    if (options.nonBlocking && !useTimedPoll) {
        return TcpSocket(std::move(*sock), ConnectionState::Connecting);
    }

    const Deadline deadline = options.timeouts.connect.count() > 0
                                  ? Deadline::after(options.timeouts.connect)
                                  : Deadline::infinite();

    while (true) {
        if (cancel.isCancelled()) {
            return makeNetworkError(NetworkErrorCode::Cancelled, "TCP connect cancelled", remote.toString());
        }
        if (deadline.isExpired()) {
            return makeNetworkError(NetworkErrorCode::Timeout, "TCP connect timed out", remote.toString());
        }
        auto rem = deadline.remaining();
        auto slice = std::min(rem, std::chrono::milliseconds{50});
        if (!cancel.canBeCancelled() && !deadline.isInfinite()) {
            slice = rem;
        }
        PollEntry entry{sock->native(), PollEvents::Writable, PollEvents::None};
        auto pr = pollSockets(std::span<PollEntry>(&entry, 1), slice);
        if (!pr) {
            if (pr.error().code == NetworkErrorCode::Interrupted) {
                continue;
            }
            return std::unexpected(pr.error());
        }
        if (*pr == 0) {
            continue;
        }
        if (auto pending = sock->pendingError(); !pending) {
            return std::unexpected(pending.error());
        }
        if (hasEvent(entry.returned, PollEvents::Error) || hasEvent(entry.returned, PollEvents::HangUp)) {
            return makeNetworkError(NetworkErrorCode::ConnectionFailed, "TCP connect failed", remote.toString());
        }
        if (hasEvent(entry.returned, PollEvents::Writable)) {
            break;
        }
    }

    if (!options.nonBlocking) {
        if (auto restore = sock->setNonBlocking(false); !restore) {
            return std::unexpected(restore.error());
        }
    }
    return TcpSocket(std::move(*sock), ConnectionState::Connected);
}

NetworkResult<usize> TcpSocket::send(std::span<const std::byte> data) {
    auto r = m_socket.send(data);
    if (r) {
        m_stats.bytesSent += *r;
        if (*r > 0) {
            ++m_stats.packetsSent;
        }
    } else if (isConnectionLoss(r.error().code)) {
        m_state = ConnectionState::Disconnected;
    }
    return r;
}

NetworkResult<usize> TcpSocket::receive(std::span<std::byte> buffer) {
    auto r = m_socket.receive(buffer);
    if (r) {
        if (*r == 0) {
            m_state = ConnectionState::Disconnected;
        } else {
            m_stats.bytesReceived += *r;
            ++m_stats.packetsReceived;
        }
    } else if (isConnectionLoss(r.error().code)) {
        m_state = ConnectionState::Disconnected;
    }
    return r;
}

NetworkResult<usize> TcpSocket::sendBuffers(std::span<const std::span<const std::byte>> buffers) {
    auto r = m_socket.sendBuffers(buffers);
    if (r) {
        m_stats.bytesSent += *r;
        if (*r > 0) {
            ++m_stats.packetsSent;
        }
    } else if (isConnectionLoss(r.error().code)) {
        m_state = ConnectionState::Disconnected;
    }
    return r;
}

NetworkResult<usize> TcpSocket::receiveBuffers(std::span<const std::span<std::byte>> buffers) {
    auto r = m_socket.receiveBuffers(buffers);
    if (r) {
        if (*r == 0) {
            m_state = ConnectionState::Disconnected;
        } else {
            m_stats.bytesReceived += *r;
            ++m_stats.packetsReceived;
        }
    } else if (isConnectionLoss(r.error().code)) {
        m_state = ConnectionState::Disconnected;
    }
    return r;
}

NetworkStatus TcpSocket::sendAll(std::span<const std::byte> data, CancellationToken cancel) {
    usize offset = 0;
    while (offset < data.size()) {
        if (cancel.isCancelled()) {
            return makeNetworkError(NetworkErrorCode::Cancelled, "TCP sendAll cancelled");
        }
        auto r = send(data.subspan(offset));
        if (!r) {
            if (r.error().code == NetworkErrorCode::Interrupted) {
                continue;
            }
            if (r.error().code == NetworkErrorCode::WouldBlock) {
                auto w = waitWritable(m_socket, std::chrono::milliseconds{50});
                if (!w) {
                    return std::unexpected(w.error());
                }
                continue;
            }
            return std::unexpected(r.error());
        }
        if (*r == 0) {
            m_state = ConnectionState::Disconnected;
            return makeNetworkError(NetworkErrorCode::ConnectionClosed, "TCP peer closed during sendAll");
        }
        offset += *r;
    }
    return {};
}

NetworkStatus TcpSocket::receiveExact(std::span<std::byte> buffer, CancellationToken cancel) {
    usize offset = 0;
    while (offset < buffer.size()) {
        if (cancel.isCancelled()) {
            return makeNetworkError(NetworkErrorCode::Cancelled, "TCP receiveExact cancelled");
        }
        auto r = receive(buffer.subspan(offset));
        if (!r) {
            if (r.error().code == NetworkErrorCode::Interrupted) {
                continue;
            }
            if (r.error().code == NetworkErrorCode::WouldBlock) {
                auto w = waitReadable(m_socket, std::chrono::milliseconds{50});
                if (!w) {
                    return std::unexpected(w.error());
                }
                continue;
            }
            return std::unexpected(r.error());
        }
        if (*r == 0) {
            m_state = ConnectionState::Disconnected;
            return makeNetworkError(NetworkErrorCode::ConnectionClosed, "TCP peer closed before receiveExact completed");
        }
        offset += *r;
    }
    return {};
}

NetworkStatus TcpSocket::shutdown(ShutdownMode mode) {
    if (mode == ShutdownMode::Both || mode == ShutdownMode::Send) {
        m_state = ConnectionState::Disconnecting;
    }
    return m_socket.shutdown(mode);
}

NetworkStatus TcpSocket::gracefulClose() noexcept {
    if (m_socket.isOpen()) {
        (void)m_socket.shutdown(ShutdownMode::Send);
    }
    return close();
}

NetworkStatus TcpSocket::close() noexcept {
    m_state = ConnectionState::Disconnected;
    return m_socket.close();
}

NetworkResult<TcpListener> TcpListener::bind(const Endpoint& local, int backlog, const TcpOptions& options) {
    auto sock = Socket::open(local.family(), SocketType::Stream);
    if (!sock) {
        return std::unexpected(sock.error());
    }
    if (options.reuseAddress) {
        if (auto ok = sock->setReuseAddress(true); !ok) {
            return std::unexpected(ok.error());
        }
    }
    if (local.family() == AddressFamily::IPv6) {
        if (auto ok = sock->setIPv6Only(!options.dualStack); !ok) {
            return std::unexpected(ok.error());
        }
    }
    if (auto ok = sock->bind(local); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto ok = sock->listen(backlog); !ok) {
        return std::unexpected(ok.error());
    }
    if (options.nonBlocking) {
        if (auto ok = sock->setNonBlocking(true); !ok) {
            return std::unexpected(ok.error());
        }
    }
    return TcpListener(std::move(*sock), options);
}

NetworkResult<TcpAcceptResult> TcpListener::accept() {
    auto r = m_socket.accept();
    if (!r) {
        return std::unexpected(r.error());
    }
    if (auto ok = applyStreamOptions(r->socket, m_acceptedOptions, true); !ok) {
        return std::unexpected(ok.error());
    }
    return TcpAcceptResult{TcpSocket(std::move(r->socket), ConnectionState::Connected), r->remote};
}

NetworkResult<TcpAcceptResult> TcpListener::accept(std::chrono::milliseconds timeout, CancellationToken cancel) {
    const Deadline deadline = timeout.count() > 0 ? Deadline::after(timeout) : Deadline::infinite();
    while (true) {
        if (cancel.isCancelled()) {
            return makeNetworkError(NetworkErrorCode::Cancelled, "TCP accept cancelled");
        }
        if (deadline.isExpired()) {
            return makeNetworkError(NetworkErrorCode::Timeout, "TCP accept timed out");
        }
        auto slice = std::min(deadline.remaining(), std::chrono::milliseconds{50});
        if (!cancel.canBeCancelled() && !deadline.isInfinite()) {
            slice = deadline.remaining();
        }
        auto ready = waitReadable(m_socket, slice);
        if (!ready) {
            if (ready.error().code == NetworkErrorCode::Interrupted) {
                continue;
            }
            return std::unexpected(ready.error());
        }
        if (*ready) {
            return accept();
        }
    }
}

NetworkStatus TcpServer::start(const Endpoint& local, u32 maxConnections, int backlog, const TcpOptions& options) {
    if (maxConnections == 0) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument, "maxConnections must be at least 1");
    }
    auto l = TcpListener::bind(local, backlog, options);
    if (!l) {
        return std::unexpected(l.error());
    }
    m_listener = std::move(*l);
    m_maxConnections = maxConnections;
    return {};
}

void TcpServer::stop() noexcept {
    (void)m_listener.close();
}

NetworkResult<TcpAcceptResult> TcpServer::acceptOne(std::chrono::milliseconds timeout, CancellationToken cancel) {
    if (!m_listener.isOpen()) {
        return makeNetworkError(NetworkErrorCode::InvalidState, "TcpServer is not running");
    }
    if (timeout.count() > 0 || cancel.canBeCancelled()) {
        return m_listener.accept(timeout, std::move(cancel));
    }
    return m_listener.accept();
}

} // namespace nexoryta
