// SPDX-License-Identifier: MPL-2.0
/// @file HealthSnapshot.cpp
/// @brief Implements immutable runtime health metric snapshots.

#include <SagaEngine/Diagnostics/Health/HealthSnapshot.hpp>

#include <algorithm>
#include <cstddef>
#include <utility>

namespace SagaEngine::Diagnostics
{

HealthSnapshot::HealthSnapshot()
    : capturedAt_(std::chrono::system_clock::now())
{
}

HealthSnapshot::HealthSnapshot(std::vector<HealthMetric> metrics)
    : HealthSnapshot(std::move(metrics), std::chrono::system_clock::now())
{
}

HealthSnapshot::HealthSnapshot(std::vector<HealthMetric> metrics,
                               std::chrono::system_clock::time_point capturedAt)
    : capturedAt_(capturedAt)
    , metrics_(std::move(metrics))
{
    std::stable_sort(metrics_.begin(),
                     metrics_.end(),
                     [](const HealthMetric& lhs, const HealthMetric& rhs) {
                         return lhs.name < rhs.name;
                     });

    if (!metrics_.empty())
    {
        std::size_t writeIndex = 0;
        for (std::size_t readIndex = 1; readIndex < metrics_.size(); ++readIndex)
        {
            if (metrics_[writeIndex].name == metrics_[readIndex].name)
            {
                // Preserve the last entry when constructed with duplicate metric names.
                metrics_[writeIndex] = std::move(metrics_[readIndex]);
            }
            else
            {
                ++writeIndex;
                if (writeIndex != readIndex)
                {
                    metrics_[writeIndex] = std::move(metrics_[readIndex]);
                }
            }
        }
        metrics_.resize(writeIndex + 1);
    }
}

const std::vector<HealthMetric>& HealthSnapshot::Metrics() const noexcept
{
    return metrics_;
}

std::optional<HealthMetric> HealthSnapshot::FindMetric(std::string_view name) const
{
    const auto it = std::lower_bound(
        metrics_.begin(),
        metrics_.end(),
        name,
        [](const HealthMetric& metric, std::string_view target) {
            return metric.name < target;
        });
    if (it != metrics_.end() && it->name == name)
    {
        return *it;
    }
    return std::nullopt;
}

std::chrono::system_clock::time_point HealthSnapshot::CapturedAt() const noexcept
{
    return capturedAt_;
}

} // namespace SagaEngine::Diagnostics
