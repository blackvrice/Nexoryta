// 출처: Genesyra network/transport/SimulatedTransport.cpp. 기본 경로 (확장 꺼짐) 의 난수 소비 순서 · 시각 계산은 원본과
// 같다 — 바꾸면 tests/compatibility 의 Oracle 테스트가 실패한다.
#include <nexoryta/simulation/SimulatedTransport.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <format>

namespace nexoryta::inline NEXORYTA_ABI_NAMESPACE {

namespace {

f64 steadyMs() {
    using namespace std::chrono;
    return duration<f64, std::milli>(steady_clock::now().time_since_epoch()).count();
}

bool earlier(const auto& a, const auto& b) {
    return a.deliverAt != b.deliverAt ? a.deliverAt < b.deliverAt : a.order < b.order;
}

} // namespace

SimulatedTransport::SimulatedTransport(ITransport& inner, SimulatedLinkDesc desc, Clock now)
    : m_inner(inner), m_desc(desc), m_now(now ? std::move(now) : Clock(steadyMs)), m_rng(desc.seed) {}

f64 SimulatedTransport::random01() {
    return static_cast<f64>(m_rng.nextU64() >> 11) * (1.0 / 9007199254740992.0);
}

SimulatedTransport::LinkState& SimulatedTransport::link(ConnectionId c) {
    LinkState& l = m_links[c];
    const usize n = m_inner.channelLayout().size();
    if (l.lastOrderedAt.size() != n) {
        l.lastOrderedAt.assign(n, 0.0);
        l.nextSequence.assign(n, 1);
        l.lastForwarded.assign(n, 0);
    }
    return l;
}

const SimulatedTransport::Outage* SimulatedTransport::outageAt(f64 t) const noexcept {
    for (const auto& o : m_outages) {
        if (t >= o.start && t < o.end) {
            return &o;
        }
    }
    return nullptr;
}

void SimulatedTransport::addOutage(f64 startMs, f64 durationMs) {
    if (durationMs > 0) {
        m_outages.push_back(Outage{startMs, startMs + durationMs});
    }
}

void SimulatedTransport::enqueue(Pending p) {
    // 최소 힙: front() 가 가장 빠른 deliverAt (같으면 가장 작은 order)
    auto minHeapCmp = [](const Pending& a, const Pending& b) noexcept {
        return earlier(b, a);
    };
    m_queue.push_back(std::move(p));
    std::push_heap(m_queue.begin(), m_queue.end(), minHeapCmp);
}

NetworkStatus SimulatedTransport::send(ConnectionId to, ChannelId channel, std::span<const std::byte> data) {
    const ChannelLayout& layout = m_inner.channelLayout();
    if (!layout.contains(channel)) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument,
                                std::format("channel {} is outside the layout ({} channels)", channel, layout.size()));
    }
    const usize maxSize = m_inner.capabilities().maxMessageSize;
    if (maxSize != 0 && data.size() > maxSize) {
        return makeNetworkError(NetworkErrorCode::MessageTooLarge,
                                std::format("message of {} bytes exceeds {}", data.size(), maxSize));
    }
    const DeliveryMode mode = layout.mode(channel);
    const f64 now = m_now();
    LinkState& lk = link(to);
    Pending p;
    p.order = ++m_order;
    p.connection = to;
    p.channel = channel;
    p.data.assign(data.begin(), data.end());

    f64 at = now + m_desc.latencyMs + (m_desc.jitterMs > 0 ? (random01() * 2 - 1) * m_desc.jitterMs : 0.0);
    if (m_desc.bandwidthBytesPerSec > 0) {
        // 한 링크로 보낸다고 보고 직렬화 시간을 줄 세운다
        m_linkBusyUntil =
            std::max(m_linkBusyUntil, now) + static_cast<f64>(data.size()) * 1000.0 / m_desc.bandwidthBytesPerSec;
        at += m_linkBusyUntil - now;
    }
    // 손실 결정 — 몰린 손실 모델이 꺼져 있으면 Genesyra 와 같은 한 번의 추첨
    f64 lossRate = m_desc.lossRate;
    bool inBurst = false;
    if (m_desc.burstEnterRate > 0) {
        const f64 r = random01();
        m_burstBad = m_burstBad ? !(r < m_desc.burstExitRate) : (r < m_desc.burstEnterRate);
        inBurst = m_burstBad;
        if (inBurst) {
            lossRate = m_desc.burstLossRate;
        }
    }
    const bool lost = lossRate > 0 && random01() < lossRate;
    if (isReliable(mode)) {
        if (lost) {
            at += std::max(m_desc.latencyMs * 2, 1.0); // 재전송
            ++m_stats.retransmitted;
        }
        if (const Outage* o = outageAt(at)) {
            at = std::max(at, o->end + m_desc.latencyMs); // 단절이 풀린 뒤 재전송으로 도착
            ++m_stats.outageDelayed;
        }
        if (mode == DeliveryMode::ReliableOrdered) {
            auto& last = lk.lastOrderedAt[channel];
            at = std::max(at, last); // 신뢰 순서 채널은 순서를 지킨다
            last = at;
        }
    } else {
        if (mode == DeliveryMode::UnreliableSequenced) {
            p.sequence = lk.nextSequence[channel]++;
        }
        if (lost) {
            ++m_stats.dropped;
            if (inBurst) {
                ++m_stats.burstDropped;
            }
            return {};
        }
        if (m_desc.reorderRate > 0 && random01() < m_desc.reorderRate) {
            at += m_desc.reorderDelayMs;
            ++m_stats.reordered;
        }
        if (outageAt(at) != nullptr) {
            ++m_stats.outageDropped;
            return {};
        }
    }
    p.deliverAt = std::max(at, now);
    lk.lastAnyAt = std::max(lk.lastAnyAt, p.deliverAt);
    if (p.deliverAt > now) {
        ++m_stats.delayed;
    }
    const bool duplicate = !isReliable(mode) && m_desc.duplicateRate > 0 && random01() < m_desc.duplicateRate;
    if (duplicate) {
        Pending copy = p;
        copy.order = ++m_order;
        copy.deliverAt = p.deliverAt + m_desc.duplicateDelayMs;
        lk.lastAnyAt = std::max(lk.lastAnyAt, copy.deliverAt);
        ++m_stats.duplicated;
        enqueue(std::move(copy));
    }
    enqueue(std::move(p));
    return {};
}

void SimulatedTransport::disconnect(ConnectionId connection, DisconnectReason reason) {
    // 쌓인 것을 다 보낸 뒤에 끊는다
    Pending p;
    p.order = ++m_order;
    p.connection = connection;
    p.disconnect = true;
    p.reason = reason;
    const auto it = m_links.find(connection);
    p.deliverAt = std::max(m_now(), it == m_links.end() ? 0.0 : it->second.lastAnyAt);
    enqueue(std::move(p));
    pump();
}

void SimulatedTransport::pump() {
    const f64 now = m_now();
    const ChannelLayout& layout = m_inner.channelLayout();
    auto minHeapCmp = [](const Pending& a, const Pending& b) noexcept {
        return earlier(b, a);
    };
    while (!m_queue.empty() && m_queue.front().deliverAt <= now) {
        std::pop_heap(m_queue.begin(), m_queue.end(), minHeapCmp);
        Pending p = std::move(m_queue.back());
        m_queue.pop_back();
        if (p.disconnect) {
            m_inner.disconnect(p.connection, p.reason);
            m_links.erase(p.connection);
            continue;
        }
        if (layout.mode(p.channel) == DeliveryMode::UnreliableSequenced) {
            LinkState& lk = link(p.connection);
            // 먼저 간 것과 같거나 옛 번호 (재정렬 · 중복) 는 버린다
            if (p.sequence <= lk.lastForwarded[p.channel]) {
                ++m_stats.droppedStale;
                continue;
            }
            lk.lastForwarded[p.channel] = p.sequence;
        }
        (void)m_inner.send(p.connection, p.channel, p.data); // 그 사이 끊긴 연결이면 안쪽이 버린다
    }
}

void SimulatedTransport::flush() {
    pump();
    m_inner.flush();
}

void SimulatedTransport::poll(std::vector<TransportEvent>& out) {
    pump();
    m_inner.flush();
    const usize before = out.size();
    m_inner.poll(out);
    bool removed = false;
    for (usize i = before; i < out.size(); ++i) {
        if (out[i].type == TransportEvent::Type::Disconnected) {
            // 상대가 끊었다 — 이 연결로 보낼 것은 버린다
            const ConnectionId c = out[i].connection;
            const usize erased = std::erase_if(m_queue, [c](const Pending& q) { return q.connection == c; });
            if (erased > 0) {
                removed = true;
            }
            m_links.erase(c);
        }
    }
    if (removed) {
        auto minHeapCmp = [](const Pending& a, const Pending& b) noexcept {
            return earlier(b, a);
        };
        std::make_heap(m_queue.begin(), m_queue.end(), minHeapCmp);
    }
}

void SimulatedTransport::wait(u32 maxMs) {
    m_inner.wait(m_queue.empty() ? maxMs : std::min<u32>(maxMs, 1));
}

void SimulatedTransport::drain(u32 maxMs) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(maxMs);
    pump();
    while (!m_queue.empty() && std::chrono::steady_clock::now() < deadline) {
        m_inner.wait(1); // 안쪽을 돌리며 (ENet 서비스) 1 ms 씩
        pump();
    }
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
    m_inner.drain(static_cast<u32>(std::max<i64>(left.count(), 0)));
}

NetworkStatistics SimulatedTransport::stats(ConnectionId connection) const {
    NetworkStatistics s = m_inner.stats(connection);
    s.rttMs += static_cast<f32>(m_desc.latencyMs); // 이쪽 방향만 흉내 내므로 한 번만 더한다
    return s;
}

// ---- 링크 설명 글 ----

NetworkResult<SimulatedLinkDesc> parseSimulatedLink(std::string_view spec) {
    if (spec.empty()) {
        return makeNetworkError(NetworkErrorCode::InvalidArgument,
                                "link spec is empty (example: latency=80,jitter=10,loss=0.05)");
    }
    SimulatedLinkDesc d;
    usize begin = 0;
    while (begin <= spec.size()) {
        usize end = spec.find(',', begin);
        if (end == std::string_view::npos) {
            end = spec.size();
        }
        const std::string_view item = spec.substr(begin, end - begin);
        const usize eq = item.find('=');
        const std::string_view key = item.substr(0, eq);
        const std::string_view text = eq == std::string_view::npos ? std::string_view() : item.substr(eq + 1);
        if (key == "seed") {
            u64 seed = 0;
            const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), seed);
            if (text.empty() || ec != std::errc{} || ptr != text.data() + text.size()) {
                return makeNetworkError(NetworkErrorCode::InvalidArgument, "seed must be an unsigned integer", std::string(item));
            }
            d.seed = seed;
            begin = end + 1;
            continue;
        }
        // strtod — 부동소수 from_chars 가 없는 표준 라이브러리 (macOS libc++) 가 있다 (Genesyra 와 같은 길)
        const std::string number(text);
        char* end2 = nullptr;
        const f64 v = number.empty() ? 0.0 : std::strtod(number.c_str(), &end2);
        if (number.empty() || end2 != number.c_str() + number.size()) {
            return makeNetworkError(NetworkErrorCode::InvalidArgument, "link spec item must be <key>=<number>",
                                    std::string(item));
        }
        const auto range = [&](f64 lo, f64 hi) -> NetworkStatus {
            if (!(v >= lo && v <= hi)) {
                return makeNetworkError(NetworkErrorCode::InvalidArgument, std::format("{} must be in {} .. {}", key, lo, hi),
                                        std::string(item));
            }
            return {};
        };
        NetworkStatus ok;
        if (key == "latency") {
            ok = range(0, 2000);
            d.latencyMs = v;
        } else if (key == "jitter") {
            ok = range(0, 2000);
            d.jitterMs = v;
        } else if (key == "loss") {
            ok = range(0, 0.5);
            d.lossRate = v;
        } else if (key == "kbps") {
            ok = range(0, 1000000);
            d.bandwidthBytesPerSec = v * 1000.0 / 8.0;
        } else if (key == "dup") {
            ok = range(0, 0.5);
            d.duplicateRate = v;
        } else if (key == "dup_ms") {
            ok = range(0, 2000);
            d.duplicateDelayMs = v;
        } else if (key == "reorder") {
            ok = range(0, 0.5);
            d.reorderRate = v;
        } else if (key == "reorder_ms") {
            ok = range(0, 2000);
            d.reorderDelayMs = v;
        } else if (key == "burst_enter") {
            ok = range(0, 1);
            d.burstEnterRate = v;
        } else if (key == "burst_exit") {
            ok = range(0, 1);
            d.burstExitRate = v;
        } else if (key == "burst_loss") {
            ok = range(0, 1);
            d.burstLossRate = v;
        } else {
            return makeNetworkError(NetworkErrorCode::InvalidArgument,
                                    std::format("unknown link spec key '{}' (latency, jitter, loss, kbps, dup, dup_ms, "
                                                "reorder, reorder_ms, burst_enter, burst_exit, burst_loss, seed)",
                                                key));
        }
        if (!ok) {
            return std::unexpected(ok.error());
        }
        begin = end + 1;
    }
    return d;
}

std::string describeSimulatedLink(const SimulatedLinkDesc& d) {
    std::string s = std::format("latency {:.0f}±{:.0f} ms, loss {:.1f}%", d.latencyMs, d.jitterMs, d.lossRate * 100.0);
    if (d.bandwidthBytesPerSec > 0) {
        s += std::format(", {:.0f} kbps", d.bandwidthBytesPerSec * 8.0 / 1000.0);
    }
    if (d.duplicateRate > 0) {
        s += std::format(", dup {:.1f}%", d.duplicateRate * 100.0);
    }
    if (d.reorderRate > 0) {
        s += std::format(", reorder {:.1f}% (+{:.0f} ms)", d.reorderRate * 100.0, d.reorderDelayMs);
    }
    if (d.burstEnterRate > 0) {
        s += std::format(", burst loss {:.0f}% (enter {:.2f}, exit {:.2f})", d.burstLossRate * 100.0, d.burstEnterRate,
                         d.burstExitRate);
    }
    return s;
}

namespace {

// 안쪽을 갖고 SimulatedTransport 에 넘긴다 — 선언 순서가 소멸 순서를 정한다 (흉내 층이 먼저 없어진다)
class OwnedSimulatedTransport final : public ITransport {
public:
    OwnedSimulatedTransport(std::unique_ptr<ITransport> inner, SimulatedLinkDesc desc, SimulatedTransport::Clock now)
        : m_inner(std::move(inner)), m_sim(*m_inner, desc, std::move(now)) {}
    [[nodiscard]] NetworkStatus listen(const TransportEndpoint& at, u32 maxConnections) override {
        return m_sim.listen(at, maxConnections);
    }
    [[nodiscard]] u16 boundPort() const noexcept override { return m_sim.boundPort(); }
    [[nodiscard]] NetworkResult<ConnectionId> connect(const TransportEndpoint& to) override { return m_sim.connect(to); }
    [[nodiscard]] NetworkStatus send(ConnectionId to, ChannelId channel, std::span<const std::byte> data) override {
        return m_sim.send(to, channel, data);
    }
    void flush() override { m_sim.flush(); }
    void poll(std::vector<TransportEvent>& out) override { m_sim.poll(out); }
    void wait(u32 maxMs) override { m_sim.wait(maxMs); }
    void disconnect(ConnectionId connection, DisconnectReason reason) override { m_sim.disconnect(connection, reason); }
    void drain(u32 maxMs) override { m_sim.drain(maxMs); }
    [[nodiscard]] NetworkStatistics stats(ConnectionId connection) const override { return m_sim.stats(connection); }
    [[nodiscard]] std::optional<TransportEndpoint> remoteEndpoint(ConnectionId connection) const override {
        return m_sim.remoteEndpoint(connection);
    }
    [[nodiscard]] std::string_view name() const noexcept override { return m_inner->name(); }
    [[nodiscard]] TransportCapabilities capabilities() const noexcept override { return m_sim.capabilities(); }
    [[nodiscard]] const ChannelLayout& channelLayout() const noexcept override { return m_sim.channelLayout(); }

private:
    std::unique_ptr<ITransport> m_inner;
    SimulatedTransport m_sim;
};

} // namespace

std::unique_ptr<ITransport> wrapSimulated(std::unique_ptr<ITransport> inner, SimulatedLinkDesc desc,
                                          SimulatedTransport::Clock now) {
    return std::make_unique<OwnedSimulatedTransport>(std::move(inner), desc, std::move(now));
}

} // namespace nexoryta
