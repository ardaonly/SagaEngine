// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeGraphicsEffects.h
/// @brief The particles and decals the Graphics package (com.saga.graphics)
///        puts into a scene, kept until they end and handed to each frame.

#pragma once

#include <SagaEngine/Math/Quat.h>
#include <SagaEngine/Math/Vec3.h>
#include <SagaEngine/Render/Scene/RenderView.h>
#include <SagaEngine/Scripting/CSharpScriptHost.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace SagaRuntimeApp
{
/// Where an object is in the world.
struct RuntimeGraphicsPlace
{
    /// The box an object fills, turned with it.
    struct Box
    {
        SagaEngine::Math::Vec3 center{};
        SagaEngine::Math::Quat rotation = SagaEngine::Math::Quat::Identity();
        SagaEngine::Math::Vec3 half{0.5f, 0.5f, 0.5f};
    };
    Box box;
    /// False while it is switched off, which turns off what belongs to it.
    bool active = true;
    /// Its own position, which need not be the middle of its box.
    SagaEngine::Math::Vec3 position{};
};

/// Each effect has a number. One that belongs to an object follows it and
/// hides while the object is switched off. When the object is gone its decals
/// go too, and its particles live on while no new ones are born.
class RuntimeGraphicsEffects final
{
public:
    using Vec3 = SagaEngine::Math::Vec3;
    using Entity = SagaEngine::Scripting::ScriptEntityHandle;
    using Request = SagaEngine::Scripting::ScriptGraphicsRequest;
    using Locate = std::function<std::optional<RuntimeGraphicsPlace>(Entity)>;
    /// The picture an object shows; kInvalid for none.
    using Picture = std::function<SagaEngine::Render::TextureHandle(Entity)>;

    /// The most of each at once. One more takes the place of the oldest.
    static constexpr std::size_t kMaxEmitters = 256;
    static constexpr std::size_t kMaxDecals = 1024;

    bool Command(const Request& request, std::array<float, 4>& result);
    void Reset() noexcept;
    [[nodiscard]] bool InUse() const noexcept { return !emitters_.empty() || !decals_.empty(); }
    /// Moves everything on by `seconds` and adds what is left to the view.
    /// A decal without a picture has no texture.
    void Draw(SagaEngine::Render::Scene::RenderView& view, float seconds, const Locate& locate,
              const Picture& picture);

private:
    struct Emitter
    {
        SagaEngine::Render::Scene::ParticleEmitterData data;
        Entity entity{};
        Vec3 offset{};    ///< From the object, turned with it; the place itself without one.
        Vec3 direction{};
        Entity picture{};
        bool stays = false; ///< Starts at the object and does not follow it.
    };
    struct Decal
    {
        std::int32_t id = 0;
        SagaEngine::Render::Scene::DecalData data;
        Entity entity{};
        /// In the world, or as seen from the object once `attached`.
        Vec3 position{}, right{}, up{}, normal{};
        Vec3 size{};
        Entity picture{};
        bool under = false;    ///< Goes below the object and does not follow it.
        bool attached = false;
        float opacity = 1.0f;
        float left = 0.0f;     ///< Seconds; negative for ever.
        float fade = 0.0f;
        [[nodiscard]] float Shown() const noexcept;
    };
    bool Emit(const Request& request, std::array<float, 4>& result);
    bool Place(const Request& request, std::array<float, 4>& result);

    std::vector<Emitter> emitters_; ///< Oldest first, as the decals.
    std::vector<Decal> decals_;
    std::int32_t next_ = 1;
};
} // namespace SagaRuntimeApp
