// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeGraphics.h
/// @brief What the Graphics package (com.saga.graphics) asks for: how the
///        scene looks, worked out once a frame, and the player's settings.

#pragma once

#include "RuntimeGraphicsAreas.h"
#include "RuntimeWebcam.h"
#include "RuntimeWindows.h"
#include "RuntimeGraphicsEffects.h"
#include "RuntimeGraphicsSettings.h"

#include <SagaEngine/Math/Quat.h>
#include <SagaEngine/Math/Vec3.h>
#include <SagaEngine/Render/Scene/RenderView.h>
#include <SagaEngine/Scripting/CSharpScriptHost.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace SagaRuntimeApp
{
/// Blends looks over the scene's own, in this order: the game's profile, the
/// volumes the camera is in or near, and the focus. Each setting carries how
/// much of it is asked for, so what nobody asked for stays the scene's own
/// and a change that is interrupted goes on from where it was.
class RuntimeGraphics final : public SagaEngine::Scripting::ISagaScriptGraphicsPort
{
public:
    using Vec3 = SagaEngine::Math::Vec3;
    using Entity = SagaEngine::Scripting::ScriptEntityHandle;
    using Operation = SagaEngine::Scripting::ScriptGraphicsOperation;
    static constexpr std::size_t kSettings = SagaEngine::Scripting::kScriptLookSettings;
    using Values = std::array<float, kSettings>;

    using Place = RuntimeGraphicsPlace;
    using Box = Place::Box;
    /// Where an object is; nothing once it is gone.
    using Locate = RuntimeGraphicsEffects::Locate;

    bool Command(const SagaEngine::Scripting::ScriptGraphicsRequest& request,
                 std::array<float, 4>& result) override;

    /// Forgets the look, every surface, effect and area: a new scene starts from its own.
    /// The player's settings stay.
    void Reset();
    [[nodiscard]] RuntimeWindows& Windows() noexcept { return windows_; }
    [[nodiscard]] RuntimeWebcam& Webcam() noexcept { return webcam_; }

    /// Whether anything asks for a look; the scene draws as it is until then.
    [[nodiscard]] bool LookInUse() const noexcept;
    /// Moves every change on by `seconds` and lays the result over `look`.
    void ApplyLook(SagaEngine::Render::Scene::RenderEnvironmentData& look, const Vec3& camera,
                   const Vec3& forward, float seconds, const Locate& locate);

    /// Whether any object's surface or lamp differs from the scene's.
    [[nodiscard]] bool SurfacesInUse() const noexcept { return !surfaces_.empty(); }
    /// Moves the changes of surfaces on by `seconds` and forgets objects
    /// that `exists` no longer knows. Call it before the draws are made.
    void AdvanceSurfaces(float seconds, const std::function<bool(Entity)>& exists);
    /// How the object's surface differs from its material's; null for not at
    /// all. Valid until the next change, AdvanceSurfaces or Reset.
    [[nodiscard]] const SagaEngine::Render::Scene::SurfaceOverride* Surface(Entity entity) const noexcept;
    /// Whether a script let the object's lamp cast shadows.
    [[nodiscard]] bool LampCastsShadows(Entity entity) const noexcept;

    /// The particles and decals in the scene.
    [[nodiscard]] RuntimeGraphicsEffects& Effects() noexcept { return effects_; }

    /// The places with reflections and indirect light of their own.
    [[nodiscard]] RuntimeGraphicsAreas& Areas() noexcept { return areas_; }

    /// What the player uses now, told by whoever draws the game.
    void ShowSettings(const RuntimeGraphicsSettings& settings, RuntimeQualityPreset recommended) noexcept;
    /// The settings a script asked for since the last call.
    [[nodiscard]] std::optional<RuntimeGraphicsSettings> TakeSettings() noexcept;

private:
    RuntimeWebcam webcam_;
    RuntimeWindows windows_;

    /// Settings with how much of each is asked for; `value` is already
    /// multiplied by `weight`, so two looks mix by adding.
    struct Look
    {
        Values value{};
        Values weight{};
        void Over(const Look& other, float amount) noexcept;
    };
    struct Change
    {
        float from = 0.0f, fromWeight = 0.0f;
        float to = 0.0f, toWeight = 0.0f;
        float passed = 0.0f, seconds = 0.0f;
        /// The value and how much of it counts, `step` seconds later.
        struct Now { float value, weight; };
        Now Advance(float step) noexcept;
        /// Goes on to another value from where it is now.
        void Begin(float value, float weight, float duration) noexcept;
    };
    /// Red, green and blue emission, then a ScriptSurfacePart each.
    static constexpr std::size_t kSurfaceValues = 7;
    struct ObjectSurface
    {
        std::array<Change, kSurfaceValues> changes{};
        SagaEngine::Render::Scene::SurfaceOverride shown;
        bool lampShadows = false;
    };
    struct Volume
    {
        std::int32_t id = 0;
        Entity entity{};
        Look look;
        float blend = 0.0f;
        float priority = 0.0f;
        float weight = 1.0f;
    };
    struct Focus
    {
        Entity entity{};
        float distance = 0.0f;  ///< Of the target, last seen.
        float from = 0.0f;      ///< Where the focus was when this began.
        float current = 0.0f;
        float passed = 0.0f, seconds = 0.0f;
        Change amount;          ///< How far the lens opened, as an f-stop.
        bool leaving = false;
    };
    [[nodiscard]] static std::optional<Look> Read(std::span<const float> values, std::span<const float> weights);
    void Begin(const Look& look, float seconds, bool replace) noexcept;
    bool Setting(int setting, float value) noexcept;
    bool ChangeSurface(const SagaEngine::Scripting::ScriptGraphicsRequest& request);
    [[nodiscard]] static float Share(const Volume& volume, const Box& box, const Vec3& camera) noexcept;
    void AdvanceFocus(Look& look, const Vec3& camera, const Vec3& forward, float seconds, const Locate& locate);

    std::array<Change, kSettings> game_{};
    bool gameInUse_ = false;
    std::vector<Volume> volumes_; ///< Lowest priority first.
    std::int32_t nextVolume_ = 1;
    std::optional<Focus> focus_;
    std::unordered_map<std::uint64_t, ObjectSurface> surfaces_;
    RuntimeGraphicsEffects effects_;
    RuntimeGraphicsAreas areas_;

    RuntimeGraphicsSettings settings_;
    RuntimeQualityPreset recommended_ = RuntimeQualityPreset::High;
    bool settingsChanged_ = false;
};
} // namespace SagaRuntimeApp
