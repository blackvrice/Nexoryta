#include <doctest/doctest.h>

#include <nexoryta/diagnostics/Metrics.hpp>

using namespace nexoryta;

TEST_CASE("Jitter: constant transit gives zero, alternating transit converges") {
    JitterEstimator j;
    for (int i = 0; i < 10; ++i) {
        j.addSample(i * 10.0, i * 10.0 + 50.0);
    }
    CHECK(j.jitterMs() == doctest::Approx(0.0));
    JitterEstimator k;
    for (int i = 0; i < 2000; ++i) {
        k.addSample(i * 10.0, i * 10.0 + ((i % 2) != 0 ? 60.0 : 40.0));
    }
    CHECK(k.jitterMs() == doctest::Approx(20.0).epsilon(0.05)); // RFC 3550: |D| 의 평균으로 수렴
    CHECK(k.samples() == 2000);
}

TEST_CASE("PacketLoss: gaps, duplicates, reordering and wrap") {
    PacketLossEstimator p;
    for (u16 s : {u16{1}, u16{2}, u16{4}, u16{5}}) {
        p.onReceived(s);
    }
    CHECK(p.expected() == 5);
    CHECK(p.received() == 4);
    CHECK(p.lossRatio() == doctest::Approx(0.2));
    p.onReceived(3); // 늦게 온 것 — 손실에서 빠진다
    CHECK(p.reordered() == 1);
    CHECK(p.lossRatio() == doctest::Approx(0.0));
    p.onReceived(3);
    CHECK(p.duplicates() == 1);

    PacketLossEstimator w;
    for (u32 s = 65530; s < 65536 + 6; ++s) {
        w.onReceived(static_cast<u16>(s));
    }
    CHECK(w.expected() == 12);
    CHECK(w.lossRatio() == doctest::Approx(0.0));
}

TEST_CASE("PacketLoss: packets older than the window are late") {
    PacketLossEstimator p;
    p.onReceived(0);
    p.onReceived(200);
    p.onReceived(10);
    CHECK(p.late() == 1);
}

TEST_CASE("Throughput: bytes per second over a sliding window") {
    ThroughputMeter m(1000.0);
    for (int i = 0; i < 10; ++i) {
        m.add(NetworkTimestamp::fromMilliseconds(i * 100.0), 1000);
    }
    CHECK(m.totalBytes() == 10000);
    CHECK(m.bytesPerSecond(NetworkTimestamp::fromMilliseconds(999.0)) == doctest::Approx(10000.0).epsilon(0.15));
    CHECK(m.bytesPerSecond(NetworkTimestamp::fromMilliseconds(5000.0)) == doctest::Approx(0.0));
}

TEST_CASE("LatencyHistogram: percentiles within bucket resolution") {
    LatencyHistogram h;
    for (int i = 1; i <= 1000; ++i) {
        h.add(i * 0.1); // 0.1 ~ 100 ms 균등
    }
    CHECK(h.count() == 1000);
    CHECK(h.min() == doctest::Approx(0.1));
    CHECK(h.max() == doctest::Approx(100.0));
    CHECK(h.mean() == doctest::Approx(50.05));
    CHECK(h.percentile(50) == doctest::Approx(50.0).epsilon(0.06));
    CHECK(h.percentile(99) == doctest::Approx(99.0).epsilon(0.06));
    CHECK(h.percentile(100) <= 100.0 * 1.0001);
    LatencyHistogram empty;
    CHECK(empty.percentile(50) == 0.0);
}

TEST_CASE("Metrics: line and JSON formatting contain the fields") {
    ConnectionMetrics m;
    m.transport.rttMs = 12.5f;
    m.transport.packetLoss = 0.02f;
    m.jitterMs = 1.25;
    const auto line = formatMetricsLine(m);
    CHECK(line.find("12.5") != std::string::npos);
    const auto json = formatMetricsJson(m);
    CHECK(json.front() == '{');
    CHECK(json.back() == '}');
    CHECK(json.find("\"rttMs\"") != std::string::npos);
    CHECK(json.find("\"jitterMs\"") != std::string::npos);
}

TEST_CASE("Diagnostics: LatencySummary and NetworkRuntimeMetrics JSON") {
    LatencyHistogram h;
    for (int i = 1; i <= 100; ++i) {
        h.add(static_cast<f64>(i));
    }
    const auto summary = LatencySummary::fromHistogram(h);
    CHECK(summary.samples == 100);
    CHECK(summary.p50Ms <= summary.p95Ms);
    CHECK(summary.p95Ms <= summary.p99Ms);
    CHECK(summary.p99Ms <= summary.p999Ms);

    NetworkRuntimeMetrics rm;
    rm.activeConnections = 128;
    rm.queueDepth = 16;
    rm.ioCompletionLatency = summary;
    const std::string json = formatRuntimeMetricsJson(rm);
    CHECK(json.find("\"activeConnections\":128") != std::string::npos);
    CHECK(json.find("\"p999\":") != std::string::npos);
}
