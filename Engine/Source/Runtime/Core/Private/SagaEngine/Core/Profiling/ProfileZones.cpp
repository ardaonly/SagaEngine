// SPDX-License-Identifier: MPL-2.0
/// @file ProfileZones.cpp
/// @brief Where SAGA_PROFILE_* zones and GPU spans go: Tracy when built with
///        it, else Profiler (zones) and nowhere (GPU spans).

#include "SagaEngine/Core/Profiling/GpuProfileTimeline.h"
#include "SagaEngine/Core/Profiling/ProfilerMacros.h"

#include <atomic>
#include <cstddef>
#include <cstring>

#ifdef TRACY_ENABLE
#include <tracy/TracyC.h>
#endif

namespace SagaEngine::Core
{

#ifdef TRACY_ENABLE

// ProfileSite is handed to Tracy as its source-location record, so the two
// must stay the same shape.
static_assert(sizeof(ProfileSite) == sizeof(___tracy_source_location_data));
static_assert(offsetof(ProfileSite, name) == offsetof(___tracy_source_location_data, name));
static_assert(offsetof(ProfileSite, function) == offsetof(___tracy_source_location_data, function));
static_assert(offsetof(ProfileSite, file) == offsetof(___tracy_source_location_data, file));
static_assert(offsetof(ProfileSite, line) == offsetof(___tracy_source_location_data, line));
static_assert(offsetof(ProfileSite, color) == offsetof(___tracy_source_location_data, color));

bool ProfileZonesUseTracy() noexcept
{
    return true;
}

namespace Detail
{

ProfileZone BeginProfileZone(const ProfileSite& site, const char* dynamicName) noexcept
{
    // Tracy keeps the record's address for the whole run; the site is a
    // static, so that holds.
    const auto* location = reinterpret_cast<const ___tracy_source_location_data*>(&site);
    const TracyCZoneCtx context = ___tracy_emit_zone_begin(location, 1);
    if (dynamicName != nullptr && context.active != 0)
    {
        ___tracy_emit_zone_name(context, dynamicName, std::strlen(dynamicName));
    }

    ProfileZone zone;
    zone.id = context.id;
    zone.active = context.active;
#ifdef TRACY_ON_DEMAND
    zone.connection = context.connectionId;
#endif
    return zone;
}

void EndProfileZone(const ProfileZone& zone) noexcept
{
    TracyCZoneCtx context{};
    context.id = zone.id;
    context.active = zone.active;
#ifdef TRACY_ON_DEMAND
    context.connectionId = zone.connection;
#endif
    ___tracy_emit_zone_end(context);
}

void MarkProfileFrame() noexcept
{
    ___tracy_emit_frame_mark(nullptr);
}

} // namespace Detail

namespace
{

// Tracy numbers GPU contexts with one byte.
std::atomic<std::uint32_t> g_nextGpuContext{0};

} // namespace

void GpuProfileTimeline::Calibrate(std::string_view name,
                                   std::uint64_t gpuTicks,
                                   std::uint64_t ticksPerSecond) noexcept
{
    if (m_calibrated || ticksPerSecond == 0u)
        return;
    const auto context = g_nextGpuContext.fetch_add(1, std::memory_order_relaxed);
    if (context > 0xFFu)
        return;
    m_context = static_cast<std::uint8_t>(context);

    // Tracy pairs this GPU time with the CPU time of the call. With
    // TRACY_ON_DEMAND it replays both when a viewer connects.
    ___tracy_gpu_new_context_data data{};
    data.gpuTime = static_cast<int64_t>(gpuTicks);
    data.period = static_cast<float>(1.0e9 / static_cast<double>(ticksPerSecond));
    data.context = m_context;
    data.flags = 0;
    data.type = 7; // GpuContextType::Custom
    ___tracy_emit_gpu_new_context(data);
    if (!name.empty())
        ___tracy_emit_gpu_context_name(
            {m_context, name.data(), static_cast<uint16_t>(name.size())});
    m_calibrated = true;
}

void GpuProfileTimeline::Publish(std::span<const GpuProfileSpan> spans) noexcept
{
    if (!m_calibrated)
        return;
#ifdef TRACY_ON_DEMAND
    if (!___tracy_connected())
        return;
#endif
    // Each span is sent whole: its begin and end with both GPU times. The
    // query ids only pair a zone with its times inside this burst.
    for (const auto& span : spans)
    {
        if (span.endTicks < span.beginTicks)
            continue;
        static constexpr char kFile[] = "GPU";
        const uint64_t location = ___tracy_alloc_srcloc_name(0,
                                                             kFile,
                                                             sizeof(kFile) - 1,
                                                             kFile,
                                                             sizeof(kFile) - 1,
                                                             span.name.data(),
                                                             span.name.size(),
                                                             0);
        const uint16_t beginQuery = m_nextQuery++;
        const uint16_t endQuery = m_nextQuery++;
        ___tracy_emit_gpu_zone_begin_alloc({location, beginQuery, m_context});
        ___tracy_emit_gpu_time({static_cast<int64_t>(span.beginTicks), beginQuery, m_context});
        ___tracy_emit_gpu_zone_end({endQuery, m_context});
        ___tracy_emit_gpu_time({static_cast<int64_t>(span.endTicks), endQuery, m_context});
    }
}

#else // in-house Profiler

bool ProfileZonesUseTracy() noexcept
{
    return false;
}

namespace Detail
{

ProfileZone BeginProfileZone(const ProfileSite& site, const char* dynamicName) noexcept
{
    ProfileZone zone;
    zone.sampleName = dynamicName != nullptr ? dynamicName : site.name;
    Profiler::Instance().BeginSample(zone.sampleName);
    return zone;
}

void EndProfileZone(const ProfileZone& zone) noexcept
{
    Profiler::Instance().EndSample(zone.sampleName);
}

void MarkProfileFrame() noexcept
{
    // Profiler keeps no frame timeline; frames are a Tracy view.
}

} // namespace Detail

// The in-house Profiler has no GPU view; GPU time still reaches the editor
// through the graphics backend's own report.
void GpuProfileTimeline::Calibrate(std::string_view, std::uint64_t, std::uint64_t) noexcept {}

void GpuProfileTimeline::Publish(std::span<const GpuProfileSpan>) noexcept {}

#endif // TRACY_ENABLE

} // namespace SagaEngine::Core
