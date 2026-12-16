// SPDX-License-Identifier: MPL-2.0
/// @file GpuTimingAccumulator.cpp
/// @brief Averages finished GPU frames into a timing report.

#include "SagaEngine/Graphics/Frame/GpuTimingAccumulator.h"

#include <algorithm>

namespace SagaEngine::Graphics::Private
{

double GpuTicksToMilliseconds(std::uint64_t beginTicks,
                              std::uint64_t endTicks,
                              std::uint64_t ticksPerSecond) noexcept
{
    if (ticksPerSecond == 0u || endTicks < beginTicks)
    {
        return 0.0;
    }
    return static_cast<double>(endTicks - beginTicks) * 1000.0 /
           static_cast<double>(ticksPerSecond);
}

GpuTimingAccumulator::GpuTimingAccumulator(Clock::duration window) : m_window(window) {}

std::uint32_t GpuTimingAccumulator::InternName(std::string_view name)
{
    const auto found = std::find(m_names.begin(), m_names.end(), name);
    if (found != m_names.end())
    {
        return static_cast<std::uint32_t>(found - m_names.begin());
    }
    m_names.emplace_back(name);
    m_scopeTotals.push_back(0.0);
    m_scopeSeen.push_back(false);
    return static_cast<std::uint32_t>(m_names.size() - 1u);
}

std::string_view GpuTimingAccumulator::Name(std::uint32_t id) const noexcept
{
    return id < m_names.size() ? std::string_view(m_names[id]) : std::string_view{};
}

void GpuTimingAccumulator::SetSupported(bool supported) noexcept
{
    m_report.supported = supported;
}

void GpuTimingAccumulator::AddFrame(const GpuTimedFrame& frame, Clock::time_point now)
{
    if (!m_report.supported || frame.ticksPerSecond == 0u)
    {
        return;
    }
    if (!m_windowOpen)
    {
        m_windowOpen = true;
        m_windowStart = now;
    }

    m_frameTotal += GpuTicksToMilliseconds(frame.beginTicks, frame.endTicks, frame.ticksPerSecond);
    for (const auto& scope : frame.scopes)
    {
        if (scope.nameId >= m_names.size())
        {
            continue;
        }
        m_scopeTotals[scope.nameId] += GpuTicksToMilliseconds(scope.beginTicks,
                                                              scope.endTicks,
                                                              frame.ticksPerSecond);
        m_scopeSeen[scope.nameId] = true;
    }
    ++m_frames;

    if (m_report.sampledFrames == 0u || now - m_windowStart >= m_window)
    {
        Publish();
        m_windowStart = now;
    }
}

void GpuTimingAccumulator::Publish()
{
    if (m_frames == 0u)
    {
        return;
    }
    const auto frames = static_cast<double>(m_frames);
    m_report.sampledFrames = m_frames;
    m_report.frameMilliseconds = m_frameTotal / frames;
    m_report.scopes.clear();
    for (std::size_t id = 0; id < m_names.size(); ++id)
    {
        if (m_scopeSeen[id])
        {
            m_report.scopes.push_back({m_names[id], m_scopeTotals[id] / frames});
        }
    }

    std::fill(m_scopeTotals.begin(), m_scopeTotals.end(), 0.0);
    std::fill(m_scopeSeen.begin(), m_scopeSeen.end(), false);
    m_frameTotal = 0.0;
    m_frames = 0;
}

void GpuTimingAccumulator::Reset() noexcept
{
    std::fill(m_scopeTotals.begin(), m_scopeTotals.end(), 0.0);
    std::fill(m_scopeSeen.begin(), m_scopeSeen.end(), false);
    m_frameTotal = 0.0;
    m_frames = 0;
    m_windowOpen = false;
    const bool supported = m_report.supported;
    m_report = {};
    m_report.supported = supported;
}

const GraphicsGpuTimingReport& GpuTimingAccumulator::Report() const noexcept
{
    return m_report;
}

} // namespace SagaEngine::Graphics::Private
