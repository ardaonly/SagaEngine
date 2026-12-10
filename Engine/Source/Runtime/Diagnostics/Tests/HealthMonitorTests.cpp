// SPDX-License-Identifier: MPL-2.0
/// @file HealthMonitorTests.cpp
/// @brief Verifies HealthMonitor metric lifecycle, concurrency, and snapshot reliability.

#include <SagaEngine/Diagnostics/Health/HealthMonitor.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <thread>
#include <vector>

namespace
{

using SagaEngine::Diagnostics::HealthMetric;
using SagaEngine::Diagnostics::HealthMetricType;
using SagaEngine::Diagnostics::HealthMonitor;
using SagaEngine::Diagnostics::HealthRule;
using SagaEngine::Diagnostics::HealthRuleType;
using SagaEngine::Diagnostics::HealthSeverity;
using SagaEngine::Diagnostics::HealthSnapshot;

HealthRule MakeRule(std::string ruleName,
                    std::string metricName,
                    HealthRuleType type,
                    double threshold,
                    HealthSeverity severity = HealthSeverity::Warning)
{
    HealthRule rule;
    rule.ruleName = std::move(ruleName);
    rule.metricName = std::move(metricName);
    rule.type = type;
    rule.threshold = threshold;
    rule.severity = severity;
    return rule;
}

} // namespace

TEST(HealthMonitorTests, RegisterMetricCreatesTypedMetricsWithInitialValues)
{
    HealthMonitor monitor;

    EXPECT_TRUE(monitor.RegisterMetric("world.entities.active",
                                       HealthMetricType::Gauge,
                                       12.0));
    EXPECT_TRUE(monitor.RegisterMetric("net.packets.total",
                                       HealthMetricType::Counter));
    EXPECT_TRUE(monitor.RegisterMetric("server.tick.ms",
                                       HealthMetricType::Timing,
                                       1.25));

    EXPECT_EQ(monitor.MetricCount(), 3u);
    EXPECT_TRUE(monitor.HasMetric("world.entities.active"));
    EXPECT_TRUE(monitor.HasMetric("net.packets.total"));
    EXPECT_TRUE(monitor.HasMetric("server.tick.ms"));

    const auto entities = monitor.FindMetric("world.entities.active");
    ASSERT_TRUE(entities.has_value());
    EXPECT_EQ(entities->name, "world.entities.active");
    EXPECT_EQ(entities->type, HealthMetricType::Gauge);
    EXPECT_DOUBLE_EQ(entities->value, 12.0);

    const auto packets = monitor.FindMetric("net.packets.total");
    ASSERT_TRUE(packets.has_value());
    EXPECT_EQ(packets->type, HealthMetricType::Counter);
    EXPECT_DOUBLE_EQ(packets->value, 0.0);

    const auto tick = monitor.FindMetric("server.tick.ms");
    ASSERT_TRUE(tick.has_value());
    EXPECT_EQ(tick->type, HealthMetricType::Timing);
    EXPECT_DOUBLE_EQ(tick->value, 1.25);
}

TEST(HealthMonitorTests, DuplicateRegistrationFailsWithoutModifyingExistingMetric)
{
    HealthMonitor monitor;
    ASSERT_TRUE(monitor.RegisterMetric("server.load",
                                       HealthMetricType::Gauge,
                                       42.5));
    const auto original = monitor.FindMetric("server.load");
    ASSERT_TRUE(original.has_value());

    EXPECT_FALSE(monitor.RegisterMetric("server.load",
                                        HealthMetricType::Gauge,
                                        99.0));
    EXPECT_FALSE(monitor.RegisterMetric("server.load",
                                        HealthMetricType::Counter,
                                        0.0));

    EXPECT_EQ(monitor.MetricCount(), 1u);
    const auto after = monitor.FindMetric("server.load");
    ASSERT_TRUE(after.has_value());
    EXPECT_EQ(after->type, HealthMetricType::Gauge);
    EXPECT_DOUBLE_EQ(after->value, 42.5);
    EXPECT_EQ(after->updatedAt, original->updatedAt);
}

TEST(HealthMonitorTests, UpdatesPreserveTypeAndRejectTypeMismatch)
{
    HealthMonitor monitor;

    EXPECT_TRUE(monitor.SetGauge("gauge.delta", -5.0));
    EXPECT_TRUE(monitor.SetGauge("gauge.delta", 7.5));
    EXPECT_FALSE(monitor.IncrementCounter("gauge.delta", 1.0));
    EXPECT_FALSE(monitor.RecordTiming("gauge.delta", 3.0));

    const auto gauge = monitor.FindMetric("gauge.delta");
    ASSERT_TRUE(gauge.has_value());
    EXPECT_EQ(gauge->type, HealthMetricType::Gauge);
    EXPECT_DOUBLE_EQ(gauge->value, 7.5);

    EXPECT_TRUE(monitor.IncrementCounter("counter.events"));
    EXPECT_TRUE(monitor.IncrementCounter("counter.events", 4.0));
    EXPECT_TRUE(monitor.IncrementCounter("counter.events", 0.0));
    EXPECT_FALSE(monitor.SetGauge("counter.events", 10.0));
    EXPECT_FALSE(monitor.RecordTiming("counter.events", 2.0));

    const auto counter = monitor.FindMetric("counter.events");
    ASSERT_TRUE(counter.has_value());
    EXPECT_EQ(counter->type, HealthMetricType::Counter);
    EXPECT_DOUBLE_EQ(counter->value, 5.0);

    EXPECT_TRUE(monitor.RecordTiming("timing.frame", 2.0));
    EXPECT_TRUE(monitor.RecordTiming("timing.frame", 4.5));
    EXPECT_FALSE(monitor.SetGauge("timing.frame", 1.0));
    EXPECT_FALSE(monitor.IncrementCounter("timing.frame", 1.0));

    const auto timing = monitor.FindMetric("timing.frame");
    ASSERT_TRUE(timing.has_value());
    EXPECT_EQ(timing->type, HealthMetricType::Timing);
    EXPECT_DOUBLE_EQ(timing->value, 4.5);
}

TEST(HealthMonitorTests, RemoveMetricRemovesTargetAndAllowsReRegistration)
{
    HealthMonitor monitor;
    ASSERT_TRUE(monitor.SetGauge("alpha", 1.0));
    ASSERT_TRUE(monitor.IncrementCounter("beta", 2.0));
    ASSERT_TRUE(monitor.RegisterRule(MakeRule(
        "beta-limit",
        "beta",
        HealthRuleType::CounterGreaterThan,
        1.0)));

    EXPECT_TRUE(monitor.RemoveMetric("beta"));
    EXPECT_FALSE(monitor.HasMetric("beta"));
    EXPECT_FALSE(monitor.FindMetric("beta").has_value());
    EXPECT_TRUE(monitor.HasMetric("alpha"));
    EXPECT_EQ(monitor.MetricCount(), 1u);

    // Rules remain intact and report missing metric after removal.
    const auto ruleResults = monitor.EvaluateRules(monitor.Snapshot());
    ASSERT_EQ(ruleResults.size(), 1u);
    EXPECT_FALSE(ruleResults[0].evaluated);
    EXPECT_EQ(ruleResults[0].message, "Metric not present.");

    // Removing a metric allows re-registering the same key with a new type.
    EXPECT_TRUE(monitor.RegisterMetric("beta", HealthMetricType::Timing, 8.0));
    const auto reRegistered = monitor.FindMetric("beta");
    ASSERT_TRUE(reRegistered.has_value());
    EXPECT_EQ(reRegistered->type, HealthMetricType::Timing);
    EXPECT_DOUBLE_EQ(reRegistered->value, 8.0);
}

TEST(HealthMonitorTests, MissingMetricQueriesAndRemovalsAreDeterministic)
{
    HealthMonitor monitor;
    ASSERT_TRUE(monitor.SetGauge("existing", 3.0));

    EXPECT_FALSE(monitor.HasMetric("missing"));
    EXPECT_FALSE(monitor.FindMetric("missing").has_value());
    EXPECT_FALSE(monitor.RemoveMetric("missing"));

    EXPECT_EQ(monitor.MetricCount(), 1u);
    EXPECT_TRUE(monitor.HasMetric("existing"));
    EXPECT_DOUBLE_EQ(monitor.FindMetric("existing")->value, 3.0);
}

TEST(HealthMonitorTests, ClearRemovesAllMetricsWhilePreservingRules)
{
    HealthMonitor monitor;
    ASSERT_TRUE(monitor.SetGauge("cpu.usage", 50.0));
    ASSERT_TRUE(monitor.IncrementCounter("packets.in", 10.0));
    ASSERT_TRUE(monitor.RecordTiming("tick.ms", 3.5));
    ASSERT_TRUE(monitor.RegisterRule(MakeRule(
        "cpu-cap",
        "cpu.usage",
        HealthRuleType::GaugeGreaterThan,
        80.0)));

    monitor.Clear();

    EXPECT_EQ(monitor.MetricCount(), 0u);
    EXPECT_FALSE(monitor.HasMetric("cpu.usage"));
    EXPECT_FALSE(monitor.FindMetric("packets.in").has_value());
    EXPECT_TRUE(monitor.Snapshot().Metrics().empty());
    EXPECT_EQ(monitor.SnapshotRules().size(), 1u);

    // Metrics can be re-registered cleanly after Clear().
    EXPECT_TRUE(monitor.RegisterMetric("cpu.usage",
                                       HealthMetricType::Counter,
                                       1.0));
    EXPECT_EQ(monitor.FindMetric("cpu.usage")->type, HealthMetricType::Counter);
}

TEST(HealthMonitorTests, SnapshotOwnsDataAndIsIndependentOfSubsequentMutations)
{
    HealthMonitor monitor;
    ASSERT_TRUE(monitor.SetGauge("a.gauge", 10.0));
    ASSERT_TRUE(monitor.IncrementCounter("b.counter", 2.0));

    const HealthSnapshot firstSnapshot = monitor.Snapshot();
    ASSERT_EQ(firstSnapshot.Metrics().size(), 2u);

    // Mutate monitor heavily after capturing firstSnapshot.
    ASSERT_TRUE(monitor.SetGauge("a.gauge", 999.0));
    ASSERT_TRUE(monitor.IncrementCounter("b.counter", 50.0));
    ASSERT_TRUE(monitor.RecordTiming("c.timing", 12.0));
    ASSERT_TRUE(monitor.RemoveMetric("a.gauge"));

    // firstSnapshot remains unchanged.
    ASSERT_EQ(firstSnapshot.Metrics().size(), 2u);
    const auto snapGauge = firstSnapshot.FindMetric("a.gauge");
    ASSERT_TRUE(snapGauge.has_value());
    EXPECT_EQ(snapGauge->type, HealthMetricType::Gauge);
    EXPECT_DOUBLE_EQ(snapGauge->value, 10.0);

    const auto snapCounter = firstSnapshot.FindMetric("b.counter");
    ASSERT_TRUE(snapCounter.has_value());
    EXPECT_DOUBLE_EQ(snapCounter->value, 2.0);
    EXPECT_FALSE(firstSnapshot.FindMetric("c.timing").has_value());

    monitor.Clear();
    ASSERT_EQ(firstSnapshot.Metrics().size(), 2u);

    // Direct HealthSnapshot construction also owns its vector copy.
    std::vector<HealthMetric> source;
    source.push_back(HealthMetric{"x.metric", HealthMetricType::Gauge, 5.0, {}});
    const HealthSnapshot directSnapshot(source);
    source[0].value = 500.0;
    source.push_back(HealthMetric{"y.metric", HealthMetricType::Gauge, 6.0, {}});

    ASSERT_EQ(directSnapshot.Metrics().size(), 1u);
    EXPECT_DOUBLE_EQ(directSnapshot.FindMetric("x.metric")->value, 5.0);
    EXPECT_FALSE(directSnapshot.FindMetric("y.metric").has_value());
}

TEST(HealthMonitorTests, SnapshotOrderingAndDeduplicationAreDeterministic)
{
    HealthMonitor monitor;
    ASSERT_TRUE(monitor.SetGauge("zeta", 1.0));
    ASSERT_TRUE(monitor.SetGauge("alpha", 2.0));
    ASSERT_TRUE(monitor.SetGauge("middle", 3.0));

    const auto snapshot = monitor.Snapshot();
    ASSERT_EQ(snapshot.Metrics().size(), 3u);
    EXPECT_EQ(snapshot.Metrics()[0].name, "alpha");
    EXPECT_EQ(snapshot.Metrics()[1].name, "middle");
    EXPECT_EQ(snapshot.Metrics()[2].name, "zeta");
    EXPECT_TRUE(snapshot.FindMetric("alpha").has_value());
    EXPECT_TRUE(snapshot.FindMetric("middle").has_value());
    EXPECT_TRUE(snapshot.FindMetric("zeta").has_value());
    EXPECT_FALSE(snapshot.FindMetric("beta").has_value());

    // Direct construction with duplicates deduplicates deterministically.
    std::vector<HealthMetric> raw;
    raw.push_back(HealthMetric{"dup", HealthMetricType::Gauge, 1.0, {}});
    raw.push_back(HealthMetric{"other", HealthMetricType::Counter, 4.0, {}});
    raw.push_back(HealthMetric{"dup", HealthMetricType::Gauge, 9.0, {}});

    const HealthSnapshot deduplicated(std::move(raw));
    ASSERT_EQ(deduplicated.Metrics().size(), 2u);
    EXPECT_EQ(deduplicated.Metrics()[0].name, "dup");
    EXPECT_DOUBLE_EQ(deduplicated.Metrics()[0].value, 9.0);
    EXPECT_EQ(deduplicated.Metrics()[1].name, "other");
}

TEST(HealthMonitorTests, InvalidInputsAndBoundaryConditionsAreRejected)
{
    HealthMonitor monitor;
    const double quietNan = std::numeric_limits<double>::quiet_NaN();
    const double posInf = std::numeric_limits<double>::infinity();
    const double negInf = -std::numeric_limits<double>::infinity();

    // Invalid names.
    EXPECT_FALSE(monitor.RegisterMetric("", HealthMetricType::Gauge, 1.0));
    EXPECT_FALSE(monitor.RegisterMetric("   ", HealthMetricType::Gauge, 1.0));
    EXPECT_FALSE(monitor.RegisterMetric(" leading", HealthMetricType::Gauge, 1.0));
    EXPECT_FALSE(monitor.RegisterMetric("trailing ", HealthMetricType::Gauge, 1.0));
    EXPECT_FALSE(monitor.RegisterMetric("line\nbreak", HealthMetricType::Gauge, 1.0));
    EXPECT_FALSE(monitor.SetGauge("", 1.0));
    EXPECT_FALSE(monitor.IncrementCounter(" ", 1.0));
    EXPECT_FALSE(monitor.RecordTiming("tab\tkey", 1.0));
    EXPECT_FALSE(monitor.RemoveMetric(""));
    EXPECT_FALSE(monitor.HasMetric(" "));
    EXPECT_FALSE(monitor.FindMetric("\n").has_value());

    // Non-finite values.
    EXPECT_FALSE(monitor.RegisterMetric("nan.gauge", HealthMetricType::Gauge, quietNan));
    EXPECT_FALSE(monitor.SetGauge("inf.gauge", posInf));
    EXPECT_FALSE(monitor.SetGauge("neginf.gauge", negInf));
    EXPECT_FALSE(monitor.IncrementCounter("nan.counter", quietNan));
    EXPECT_FALSE(monitor.RecordTiming("inf.timing", posInf));

    // Negative values rejected for Counter and Timing, allowed for Gauge.
    EXPECT_FALSE(monitor.RegisterMetric("neg.counter", HealthMetricType::Counter, -1.0));
    EXPECT_FALSE(monitor.IncrementCounter("neg.counter", -0.5));
    EXPECT_FALSE(monitor.RegisterMetric("neg.timing", HealthMetricType::Timing, -0.01));
    EXPECT_FALSE(monitor.RecordTiming("neg.timing", -0.01));
    EXPECT_TRUE(monitor.RegisterMetric("neg.gauge", HealthMetricType::Gauge, -42.0));
    EXPECT_DOUBLE_EQ(monitor.FindMetric("neg.gauge")->value, -42.0);

    // Negative zero normalizes to +0.0 without rejecting.
    EXPECT_TRUE(monitor.SetGauge("zero.gauge", -0.0));
    EXPECT_FALSE(std::signbit(monitor.FindMetric("zero.gauge")->value));

    // Counter overflow to infinity does not corrupt stored value.
    constexpr double kMaxDouble = std::numeric_limits<double>::max();
    EXPECT_TRUE(monitor.RegisterMetric("overflow.counter",
                                       HealthMetricType::Counter,
                                       kMaxDouble));
    EXPECT_FALSE(monitor.IncrementCounter("overflow.counter", kMaxDouble));
    EXPECT_DOUBLE_EQ(monitor.FindMetric("overflow.counter")->value, kMaxDouble);

    // Invalid rule registration does not overwrite valid rules.
    EXPECT_TRUE(monitor.RegisterRule(MakeRule(
        "valid-rule",
        "neg.gauge",
        HealthRuleType::GaugeLessThan,
        -100.0)));
    EXPECT_FALSE(monitor.RegisterRule(MakeRule(
        "",
        "neg.gauge",
        HealthRuleType::GaugeLessThan,
        0.0)));
    EXPECT_FALSE(monitor.RegisterRule(MakeRule(
        "valid-rule",
        "",
        HealthRuleType::GaugeLessThan,
        0.0)));
    EXPECT_FALSE(monitor.RegisterRule(MakeRule(
        "valid-rule",
        "neg.gauge",
        HealthRuleType::GaugeLessThan,
        quietNan)));
    EXPECT_FALSE(monitor.RegisterRule(MakeRule(
        "inf-rule",
        "neg.gauge",
        HealthRuleType::GaugeGreaterThan,
        posInf)));

    const auto rules = monitor.SnapshotRules();
    ASSERT_EQ(rules.size(), 1u);
    EXPECT_EQ(rules[0].ruleName, "valid-rule");
    EXPECT_DOUBLE_EQ(rules[0].threshold, -100.0);

    // Manually constructed snapshot containing NaN is handled safely by EvaluateRules.
    HealthSnapshot nanSnapshot({HealthMetric{"neg.gauge",
                                             HealthMetricType::Gauge,
                                             quietNan,
                                             {}}});
    const auto evalResults = monitor.EvaluateRules(nanSnapshot);
    ASSERT_EQ(evalResults.size(), 1u);
    EXPECT_FALSE(evalResults[0].evaluated);
    EXPECT_FALSE(evalResults[0].passed);
    EXPECT_EQ(evalResults[0].message, "Metric value is not finite.");
}

TEST(HealthMonitorTests, ConcurrentReadersAndWritersMaintainSnapshotInvariants)
{
    HealthMonitor monitor;
    ASSERT_TRUE(monitor.RegisterMetric("concurrent.counter",
                                       HealthMetricType::Counter,
                                       0.0));
    ASSERT_TRUE(monitor.RegisterMetric("concurrent.gauge",
                                       HealthMetricType::Gauge,
                                       0.0));
    ASSERT_TRUE(monitor.RegisterMetric("concurrent.timing",
                                       HealthMetricType::Timing,
                                       0.0));
    ASSERT_TRUE(monitor.RegisterRule(MakeRule(
        "counter-rule",
        "concurrent.counter",
        HealthRuleType::CounterGreaterThan,
        1000000.0)));
    ASSERT_TRUE(monitor.RegisterRule(MakeRule(
        "gauge-rule",
        "concurrent.gauge",
        HealthRuleType::GaugeGreaterThan,
        1000000.0)));

    constexpr int kWriterThreads = 4;
    constexpr int kReaderThreads = 4;
    constexpr int kIterations = 400;

    std::atomic<bool> start{false};
    std::atomic<bool> invariantFailed{false};
    std::vector<std::thread> threads;
    threads.reserve(kWriterThreads + kReaderThreads);

    for (int writerIdx = 0; writerIdx < kWriterThreads; ++writerIdx)
    {
        threads.emplace_back([&, writerIdx]() {
            while (!start.load(std::memory_order_acquire))
            {
                std::this_thread::yield();
            }

            const std::string transientName =
                "transient." + std::to_string(writerIdx);

            for (int iter = 0; iter < kIterations; ++iter)
            {
                (void)monitor.IncrementCounter("concurrent.counter", 1.0);
                (void)monitor.SetGauge("concurrent.gauge",
                                       static_cast<double>(iter));
                (void)monitor.RecordTiming("concurrent.timing",
                                           static_cast<double>(iter % 20));

                if ((iter % 4) == 0)
                {
                    (void)monitor.RegisterMetric(transientName,
                                                 HealthMetricType::Gauge,
                                                 static_cast<double>(iter));
                }
                else if ((iter % 4) == 2)
                {
                    (void)monitor.RemoveMetric(transientName);
                }
            }
        });
    }

    for (int readerIdx = 0; readerIdx < kReaderThreads; ++readerIdx)
    {
        threads.emplace_back([&]() {
            while (!start.load(std::memory_order_acquire))
            {
                std::this_thread::yield();
            }

            for (int iter = 0; iter < kIterations; ++iter)
            {
                const auto snapshot = monitor.Snapshot();
                const auto& metrics = snapshot.Metrics();

                if (!std::is_sorted(metrics.begin(),
                                    metrics.end(),
                                    [](const HealthMetric& lhs,
                                       const HealthMetric& rhs) {
                                        return lhs.name < rhs.name;
                                    }))
                {
                    invariantFailed.store(true, std::memory_order_relaxed);
                }

                for (std::size_t i = 0; i < metrics.size(); ++i)
                {
                    if (metrics[i].name.empty() ||
                        !std::isfinite(metrics[i].value))
                    {
                        invariantFailed.store(true, std::memory_order_relaxed);
                    }
                    if (i > 0 && metrics[i - 1].name == metrics[i].name)
                    {
                        invariantFailed.store(true, std::memory_order_relaxed);
                    }
                }

                const auto foundCounter =
                    snapshot.FindMetric("concurrent.counter");
                if (!foundCounter.has_value() ||
                    foundCounter->type != HealthMetricType::Counter ||
                    foundCounter->value < 0.0)
                {
                    invariantFailed.store(true, std::memory_order_relaxed);
                }

                (void)monitor.HasMetric("concurrent.gauge");
                (void)monitor.FindMetric("concurrent.timing");
                (void)monitor.MetricCount();

                const auto results = monitor.EvaluateRules(snapshot);
                if (results.size() != 2u)
                {
                    invariantFailed.store(true, std::memory_order_relaxed);
                }
            }
        });
    }

    start.store(true, std::memory_order_release);
    for (auto& thread : threads)
    {
        thread.join();
    }

    EXPECT_FALSE(invariantFailed.load(std::memory_order_relaxed));

    const auto finalCounter = monitor.FindMetric("concurrent.counter");
    ASSERT_TRUE(finalCounter.has_value());
    EXPECT_DOUBLE_EQ(
        finalCounter->value,
        static_cast<double>(kWriterThreads * kIterations));
}
