// SPDX-License-Identifier: MPL-2.0
/// @file ProfileZones.cpp
/// @brief Where SAGA_PROFILE_* zones go: Tracy when built with it, else Profiler.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"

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

#endif // TRACY_ENABLE

} // namespace SagaEngine::Core
