// SPDX-License-Identifier: MPL-2.0
/// @file HealthMonitor.hpp
/// @brief Tracks runtime health counters, gauges, and timings.

#pragma once

#include <SagaEngine/Diagnostics/Health/HealthRuleResult.hpp>
#include <SagaEngine/Diagnostics/Health/HealthSnapshot.hpp>

#include <cstddef>
#include <functional>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace SagaEngine::Diagnostics
{

/// Thread-safe in-process metric registry for server health snapshots.
class HealthMonitor
{
public:
    HealthMonitor() = default;
    ~HealthMonitor() = default;

    HealthMonitor(const HealthMonitor&) = delete;
    HealthMonitor& operator=(const HealthMonitor&) = delete;
    HealthMonitor(HealthMonitor&&) = delete;
    HealthMonitor& operator=(HealthMonitor&&) = delete;

    /// Register a new metric; returns false if the name exists or input is invalid.
    [[nodiscard]] bool RegisterMetric(std::string name,
                                      HealthMetricType type,
                                      double initialValue = 0.0);

    /// Set the current value of a gauge metric (creates if missing).
    bool SetGauge(std::string name, double value);
    /// Increase a counter metric by the supplied amount (creates if missing).
    bool IncrementCounter(std::string name, double amount = 1.0);
    /// Record the latest duration for a timing metric (creates if missing).
    bool RecordTiming(std::string name, double milliseconds);

    /// Remove a single metric by name; returns false if missing or invalid.
    bool RemoveMetric(std::string_view name);

    /// Register or replace a deterministic health rule; returns false on invalid rule input.
    bool RegisterRule(HealthRule rule);
    /// Remove all registered health rules.
    void ClearRules();

    /// Return an immutable copy of all current metrics.
    [[nodiscard]] HealthSnapshot Snapshot() const;
    /// Return a deterministic copy of registered rules.
    [[nodiscard]] std::vector<HealthRule> SnapshotRules() const;
    /// Evaluate the registered rules against the supplied snapshot.
    [[nodiscard]] std::vector<HealthRuleResult> EvaluateRules(
        const HealthSnapshot& snapshot) const;
    /// Return true if a metric with the given name exists.
    [[nodiscard]] bool HasMetric(std::string_view name) const;
    /// Return a copy of a metric by name, or std::nullopt if missing.
    [[nodiscard]] std::optional<HealthMetric> FindMetric(std::string_view name) const;
    /// Return the number of currently registered metrics.
    [[nodiscard]] std::size_t MetricCount() const;
    /// Remove all registered metrics while preserving registered rules.
    void Clear();

private:
    struct TransparentStringHash
    {
        using is_transparent = void;

        [[nodiscard]] std::size_t operator()(std::string_view value) const noexcept
        {
            return std::hash<std::string_view>{}(value);
        }
    };

    using MetricMap = std::unordered_map<std::string,
                                         HealthMetric,
                                         TransparentStringHash,
                                         std::equal_to<>>;
    using RuleMap = std::unordered_map<std::string,
                                       HealthRule,
                                       TransparentStringHash,
                                       std::equal_to<>>;

    bool SetMetric(std::string name, HealthMetricType type, double value);

    mutable std::shared_mutex mutex_;
    MetricMap metrics_;
    RuleMap rules_;
};

} // namespace SagaEngine::Diagnostics
