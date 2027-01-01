// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeGraphicsAreas.h
/// @brief The places the Graphics package (com.saga.graphics) gives their own
///        reflections and indirect light, and when those are drawn again.

#pragma once

#include "RuntimeGraphicsEffects.h"

#include <array>
#include <cstdint>
#include <vector>

namespace SagaRuntimeApp
{
/// The renderer draws one place of each kind at a time. That is the smallest
/// one the camera is in; outside them all it stays with the one it has, or
/// takes the nearest. A place is drawn again when it changes, when asked to,
/// and a moment after the light in the scene changed, so that light that
/// never stands still does not cost a drawing on every frame.
class RuntimeGraphicsAreas final
{
public:
    using Vec3 = SagaEngine::Math::Vec3;
    using Entity = SagaEngine::Scripting::ScriptEntityHandle;
    using Request = SagaEngine::Scripting::ScriptGraphicsRequest;
    using Locate = RuntimeGraphicsEffects::Locate;

    bool Command(const Request& request, std::array<float, 4>& result);
    void Reset() noexcept;
    [[nodiscard]] bool InUse() const noexcept { return !sides_[0].areas.empty() || !sides_[1].areas.empty(); }
    /// Sets the view's probe and irradiance volume. The view has its light
    /// and its look by then. True when something is drawn again, which needs
    /// RenderView::probeDrawItems on this frame.
    [[nodiscard]] bool Light(SagaEngine::Render::Scene::RenderView& view, const Vec3& camera, float seconds,
                             const Locate& locate);

private:
    struct Area
    {
        std::int32_t id = 0;
        Entity entity{};
        float blend = 0.0f;
        /// The box it fills, along the world's axes.
        Vec3 low{}, high{};
        bool active = false;
    };
    /// Reflections, then indirect light; matches ScriptLightArea.
    struct Side
    {
        std::vector<Area> areas;
        std::int32_t shown = 0; ///< The area drawn last, and what it was then.
        Vec3 low{}, high{};
        std::vector<float> light;
        float waited = 0.0f;
        std::uint32_t revision = 0;
    };
    [[nodiscard]] static const Area* Choose(const Side& side, const Vec3& camera) noexcept;
    /// The area to show, and whether it is drawn again.
    [[nodiscard]] const Area* Advance(Side& side, float soonest, const Vec3& camera, float seconds,
                                      const std::vector<float>& light, const Locate& locate, bool& again);

    std::array<Side, 2> sides_;
    float every_ = 0.0f;
    bool asked_ = false;
    std::int32_t next_ = 1;
};
} // namespace SagaRuntimeApp
