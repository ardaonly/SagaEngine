// SPDX-License-Identifier: MPL-2.0
/// @file ProfilerMacros.h
/// @brief The engine's one set of scoped profiling macros.
///
/// Every profiled scope goes through these macros. Where the samples land
/// is a build choice made in one place (ProfileZones.cpp):
///   - built with Tracy (SAGA_ENABLE_TRACY): zones go to the Tracy profiler
///     only, and are recorded only while a Tracy viewer is connected;
///   - otherwise: samples go to Profiler, which the Sandbox panel reads.
///
/// The macros compile to nothing when SAGA_PROFILING_ENABLED is 0, which is
/// the default for builds with NDEBUG unless SAGA_ENABLE_PROFILING or
/// SAGA_ENABLE_TRACY is on. No profiler vendor header is included here.
///
/// Usage:
///     void Tick(float dt) {
///         SAGA_PROFILE_FUNCTION();            // named after the function
///         {
///             SAGA_PROFILE_BLOCK("Physics");  // named sub-scope
///             StepPhysics(dt);
///         }
///         for (auto& system : systems) {
///             // Name known only at run time; it must outlive the scope.
///             SAGA_PROFILE_DYNAMIC_BLOCK(system->Name());
///             system->Update(dt);
///         }
///     }
///
///     void EndFrame() { Present(); SAGA_PROFILE_FRAME_MARK(); }

#pragma once

#include "SagaEngine/Core/Profiling/Profiler.h"

#include <cstdint>

// ─── Build-time gate ─────────────────────────────────────────────────────────

#ifndef SAGA_PROFILING_ENABLED
    #if !defined(NDEBUG) || defined(SAGA_FORCE_PROFILING)
        #define SAGA_PROFILING_ENABLED 1
    #else
        #define SAGA_PROFILING_ENABLED 0
    #endif
#endif

namespace SagaEngine::Core
{

/// Where a profiled scope lives. Each macro use owns one static instance,
/// so its address names the call site for the whole run. The field order
/// is the source-location record Tracy expects, which lets the Tracy
/// backend use it in place.
struct ProfileSite
{
    const char* name;
    const char* function;
    const char* file;
    std::uint32_t line;
    std::uint32_t color;
};

/// An open zone, returned by BeginProfileZone and handed back to
/// EndProfileZone. Its fields belong to the backend.
struct ProfileZone
{
    std::uint32_t id = 0;
    std::int32_t active = 0;
    std::uint64_t connection = 0;
    const char* sampleName = nullptr;
};

/// True when zones go to Tracy instead of Profiler.
[[nodiscard]] bool ProfileZonesUseTracy() noexcept;

namespace Detail
{

[[nodiscard]] ProfileZone BeginProfileZone(const ProfileSite& site,
                                           const char* dynamicName) noexcept;
void EndProfileZone(const ProfileZone& zone) noexcept;
void MarkProfileFrame() noexcept;

/// Closes its zone on every exit path. Use the macros, not this class, so
/// the build-time gate can strip it.
class ScopedProfileGuard final
{
public:
    explicit ScopedProfileGuard(const ProfileSite& site, const char* dynamicName = nullptr) noexcept
        : m_Zone(BeginProfileZone(site, dynamicName))
    {}

    ~ScopedProfileGuard() noexcept { EndProfileZone(m_Zone); }

    ScopedProfileGuard(const ScopedProfileGuard&)            = delete;
    ScopedProfileGuard& operator=(const ScopedProfileGuard&) = delete;

private:
    ProfileZone m_Zone;
};

} // namespace Detail
} // namespace SagaEngine::Core

// ─── Token-paste helpers ─────────────────────────────────────────────────────

#define SAGA_PROFILE_CONCAT_INNER(a, b) a##b
#define SAGA_PROFILE_CONCAT(a, b) SAGA_PROFILE_CONCAT_INNER(a, b)
#define SAGA_PROFILE_UNIQUE(prefix) SAGA_PROFILE_CONCAT(prefix, __LINE__)

#define SAGA_PROFILE_SITE_INTERNAL(label)                                                   \
    static constexpr ::SagaEngine::Core::ProfileSite SAGA_PROFILE_UNIQUE(_sagaProfileSite_) \
    {                                                                                       \
        label, __FUNCTION__, __FILE__, static_cast<std::uint32_t>(__LINE__), 0u             \
    }

// ─── Public macros ───────────────────────────────────────────────────────────

#if SAGA_PROFILING_ENABLED

/// Profile the enclosing scope under a string-literal name.
#define SAGA_PROFILE_BLOCK(name)                                                            \
    SAGA_PROFILE_SITE_INTERNAL(name);                                                       \
    ::SagaEngine::Core::Detail::ScopedProfileGuard SAGA_PROFILE_UNIQUE(_sagaProfileGuard_)( \
        SAGA_PROFILE_UNIQUE(_sagaProfileSite_))

/// Profile the enclosing function under the compiler's function name.
#define SAGA_PROFILE_FUNCTION() SAGA_PROFILE_BLOCK(__FUNCTION__)

/// Profile the enclosing scope under a name known only at run time. The
/// string must stay alive until the scope ends.
#define SAGA_PROFILE_DYNAMIC_BLOCK(name)                                \
    SAGA_PROFILE_SITE_INTERNAL(__FUNCTION__);                           \
    ::SagaEngine::Core::Detail::ScopedProfileGuard SAGA_PROFILE_UNIQUE( \
        _sagaProfileGuard_)(SAGA_PROFILE_UNIQUE(_sagaProfileSite_), (name))

/// Mark the end of a frame, once per presented frame.
#define SAGA_PROFILE_FRAME_MARK() ::SagaEngine::Core::Detail::MarkProfileFrame()

#else // profiling disabled

#define SAGA_PROFILE_BLOCK(name)         ((void)0)
#define SAGA_PROFILE_FUNCTION()          ((void)0)
#define SAGA_PROFILE_DYNAMIC_BLOCK(name) ((void)sizeof(name))
#define SAGA_PROFILE_FRAME_MARK()        ((void)0)

#endif // SAGA_PROFILING_ENABLED
