// SPDX-License-Identifier: MPL-2.0
/// @file HealthMonitor.cpp
/// @brief Implements thread-safe runtime health metric storage.

#include <SagaEngine/Diagnostics/Health/HealthMonitor.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <mutex>
#include <utility>

namespace SagaEngine::Diagnostics
{
namespace
{

[[nodiscard]] bool IsValidKey(std::string_view key) noexcept
{
    if (key.empty())
    {
        return false;
    }

    const auto front = static_cast<unsigned char>(key.front());
    const auto back = static_cast<unsigned char>(key.back());
    if (std::isspace(front) != 0 || std::isspace(back) != 0)
    {
        return false;
    }

    for (const char ch : key)
    {
        if (std::iscntrl(static_cast<unsigned char>(ch)) != 0)
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool IsValidMetricValue(HealthMetricType type, double value) noexcept
{
    if (!std::isfinite(value))
    {
        return false;
    }

    switch (type)
    {
        case HealthMetricType::Gauge:
            return true;
        case HealthMetricType::Counter:
        case HealthMetricType::Timing:
            return value >= 0.0;
    }
    return false;
}

[[nodiscard]] double NormalizeZero(double value) noexcept
{
    return value == 0.0 ? 0.0 : value;
}

[[nodiscard]] HealthMetric MakeMetric(
    std::string name,
    HealthMetricType type,
    double value,
    std::chrono::system_clock::time_point updatedAt)
{
    HealthMetric metric;
    metric.name = std::move(name);
    metric.type = type;
    metric.value = NormalizeZero(value);
    metric.updatedAt = updatedAt;
    return metric;
}

[[nodiscard]] HealthMetricType ExpectedMetricType(HealthRuleType type) noexcept
{
    switch (type)
    {
        case HealthRuleType::GaugeGreaterThan:
        case HealthRuleType::GaugeLessThan:
            return HealthMetricType::Gauge;
        case HealthRuleType::CounterGreaterThan:
            return HealthMetricType::Counter;
        case HealthRuleType::TimingGreaterThan:
            return HealthMetricType::Timing;
    }
    return HealthMetricType::Gauge;
}

[[nodiscard]] bool RulePasses(const HealthRule& rule, double value) noexcept
{
    switch (rule.type)
    {
        case HealthRuleType::GaugeGreaterThan:
        case HealthRuleType::CounterGreaterThan:
        case HealthRuleType::TimingGreaterThan:
            return value <= rule.threshold;
        case HealthRuleType::GaugeLessThan:
            return value >= rule.threshold;
    }
    return false;
}

[[nodiscard]] const char* FailureMessage(HealthRuleType type) noexcept
{
    switch (type)
    {
        case HealthRuleType::GaugeGreaterThan:
        case HealthRuleType::CounterGreaterThan:
        case HealthRuleType::TimingGreaterThan:
            return "Threshold exceeded.";
        case HealthRuleType::GaugeLessThan:
            return "Threshold undercut.";
    }
    return "Rule failed.";
}

[[nodiscard]] HealthRuleResult MakeBaseResult(const HealthRule& rule)
{
    HealthRuleResult result;
    result.ruleName = rule.ruleName;
    result.metricName = rule.metricName;
    result.type = rule.type;
    result.severity = rule.severity;
    result.threshold = rule.threshold;
    return result;
}

} // namespace

bool HealthMonitor::RegisterMetric(std::string name,
                                   HealthMetricType type,
                                   double initialValue)
{
    if (!IsValidKey(name) || !IsValidMetricValue(type, initialValue))
    {
        return false;
    }

    std::unique_lock lock(mutex_);
    if (metrics_.find(std::string_view(name)) != metrics_.end())
    {
        return false;
    }

    const auto now = std::chrono::system_clock::now();
    auto metric = MakeMetric(name, type, initialValue, now);
    metrics_.emplace(std::move(name), std::move(metric));
    return true;
}

bool HealthMonitor::SetGauge(std::string name, double value)
{
    return SetMetric(std::move(name), HealthMetricType::Gauge, value);
}

bool HealthMonitor::IncrementCounter(std::string name, double amount)
{
    if (!IsValidKey(name) || !IsValidMetricValue(HealthMetricType::Counter, amount))
    {
        return false;
    }

    std::unique_lock lock(mutex_);
    const auto now = std::chrono::system_clock::now();
    const auto it = metrics_.find(std::string_view(name));
    if (it == metrics_.end())
    {
        auto metric = MakeMetric(name, HealthMetricType::Counter, amount, now);
        metrics_.emplace(std::move(name), std::move(metric));
        return true;
    }

    if (it->second.type != HealthMetricType::Counter)
    {
        return false;
    }

    const double nextValue = it->second.value + amount;
    if (!std::isfinite(nextValue))
    {
        return false;
    }

    it->second.value = NormalizeZero(nextValue);
    it->second.updatedAt = now;
    return true;
}

bool HealthMonitor::RecordTiming(std::string name, double milliseconds)
{
    return SetMetric(std::move(name), HealthMetricType::Timing, milliseconds);
}

bool HealthMonitor::RemoveMetric(std::string_view name)
{
    if (!IsValidKey(name))
    {
        return false;
    }

    std::unique_lock lock(mutex_);
    const auto it = metrics_.find(name);
    if (it == metrics_.end())
    {
        return false;
    }

    metrics_.erase(it);
    return true;
}

bool HealthMonitor::RegisterRule(HealthRule rule)
{
    if (!IsValidKey(rule.ruleName) || !IsValidKey(rule.metricName) ||
        !std::isfinite(rule.threshold))
    {
        return false;
    }

    std::unique_lock lock(mutex_);
    const auto key = rule.ruleName;
    rules_[key] = std::move(rule);
    return true;
}

void HealthMonitor::ClearRules()
{
    std::unique_lock lock(mutex_);
    rules_.clear();
}

HealthSnapshot HealthMonitor::Snapshot() const
{
    std::shared_lock lock(mutex_);
    const auto capturedAt = std::chrono::system_clock::now();
    std::vector<HealthMetric> metrics;
    metrics.reserve(metrics_.size());
    for (const auto& [_, metric] : metrics_)
    {
        metrics.push_back(metric);
    }
    return HealthSnapshot(std::move(metrics), capturedAt);
}

std::vector<HealthRule> HealthMonitor::SnapshotRules() const
{
    std::shared_lock lock(mutex_);
    std::vector<HealthRule> rules;
    rules.reserve(rules_.size());
    for (const auto& [_, rule] : rules_)
    {
        rules.push_back(rule);
    }
    std::sort(rules.begin(),
              rules.end(),
              [](const HealthRule& lhs, const HealthRule& rhs) {
                  if (lhs.ruleName != rhs.ruleName)
                  {
                      return lhs.ruleName < rhs.ruleName;
                  }
                  return lhs.metricName < rhs.metricName;
              });
    return rules;
}

std::vector<HealthRuleResult> HealthMonitor::EvaluateRules(
    const HealthSnapshot& snapshot) const
{
    const auto rules = SnapshotRules();
    std::vector<HealthRuleResult> results;
    results.reserve(rules.size());

    for (const auto& rule : rules)
    {
        auto result = MakeBaseResult(rule);
        const auto metric = snapshot.FindMetric(rule.metricName);
        if (!metric.has_value())
        {
            result.message = "Metric not present.";
            results.push_back(std::move(result));
            continue;
        }

        if (metric->type != ExpectedMetricType(rule.type))
        {
            result.message = "Metric type mismatch.";
            results.push_back(std::move(result));
            continue;
        }

        if (!std::isfinite(metric->value) || !std::isfinite(rule.threshold))
        {
            result.message = "Metric value is not finite.";
            results.push_back(std::move(result));
            continue;
        }

        result.evaluated = true;
        result.observedValue = metric->value;
        result.passed = RulePasses(rule, metric->value);
        result.message = result.passed ? "Rule passed." : FailureMessage(rule.type);
        results.push_back(std::move(result));
    }

    return results;
}

bool HealthMonitor::HasMetric(std::string_view name) const
{
    if (!IsValidKey(name))
    {
        return false;
    }

    std::shared_lock lock(mutex_);
    return metrics_.find(name) != metrics_.end();
}

std::optional<HealthMetric> HealthMonitor::FindMetric(std::string_view name) const
{
    if (!IsValidKey(name))
    {
        return std::nullopt;
    }

    std::shared_lock lock(mutex_);
    const auto it = metrics_.find(name);
    if (it == metrics_.end())
    {
        return std::nullopt;
    }
    return it->second;
}

std::size_t HealthMonitor::MetricCount() const
{
    std::shared_lock lock(mutex_);
    return metrics_.size();
}

void HealthMonitor::Clear()
{
    std::unique_lock lock(mutex_);
    metrics_.clear();
}

bool HealthMonitor::SetMetric(std::string name, HealthMetricType type, double value)
{
    if (!IsValidKey(name) || !IsValidMetricValue(type, value))
    {
        return false;
    }

    std::unique_lock lock(mutex_);
    const auto now = std::chrono::system_clock::now();
    const auto it = metrics_.find(std::string_view(name));
    if (it == metrics_.end())
    {
        auto metric = MakeMetric(name, type, value, now);
        metrics_.emplace(std::move(name), std::move(metric));
        return true;
    }

    if (it->second.type != type)
    {
        return false;
    }

    it->second.value = NormalizeZero(value);
    it->second.updatedAt = now;
    return true;
}

} // namespace SagaEngine::Diagnostics
