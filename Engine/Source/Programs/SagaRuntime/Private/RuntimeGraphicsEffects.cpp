// SPDX-License-Identifier: MPL-2.0
#include "RuntimeGraphicsEffects.h"

#include <SagaEngine/Math/Mat4.h>
#include <SagaEngine/Math/Transform.h>
#include <SagaEngine/Render/Materials/Material.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace SagaRuntimeApp
{
namespace
{
namespace Scripting = SagaEngine::Scripting;
namespace Scene = SagaEngine::Render::Scene;
using Vec3 = RuntimeGraphicsEffects::Vec3;
using Operation = Scripting::ScriptGraphicsOperation;
using Emission = Scripting::ScriptEmitterSetting;
using Mark = Scripting::ScriptDecalSetting;

constexpr float kLongest = 3600.0f;
/// A first frame can be a slow one; an effect still shows from its start.
constexpr float kFirstStep = 1.0f / 30.0f;
constexpr float kToRadians = std::numbers::pi_v<float> / 180.0f;

/// One named number of a request, kept within what the renderer takes.
template <typename Name>
[[nodiscard]] float Get(const std::span<const float> values, const Name name, const float low, const float high)
{
    return std::clamp(values[static_cast<std::size_t>(name)], low, high);
}
template <typename Name>
[[nodiscard]] Vec3 GetVector(const std::span<const float> values, const Name name)
{
    const auto at = static_cast<std::size_t>(name);
    return {values[at], values[at + 1], values[at + 2]};
}
template <typename Name>
void GetColor(const std::span<const float> values, const Name name, float (&color)[4])
{
    const auto at = static_cast<std::size_t>(name);
    for (std::size_t channel = 0; channel < 3; ++channel)
        color[channel] = std::clamp(values[at + channel], 0.0f, 10000.0f);
    color[3] = std::clamp(values[at + 3], 0.0f, 1.0f);
}

/// No new particles from now on; the ones alive fly on.
void StopBirths(Scene::ParticleEmitterData& data) noexcept
{
    if (!(data.duration > 0.0f) || data.duration > data.time) data.duration = data.time;
}

/// How far down from its middle a turned box reaches.
[[nodiscard]] float Below(const RuntimeGraphicsPlace::Box& box) noexcept
{
    return std::abs(box.rotation.Rotate({box.half.x, 0.0f, 0.0f}).y) +
           std::abs(box.rotation.Rotate({0.0f, box.half.y, 0.0f}).y) +
           std::abs(box.rotation.Rotate({0.0f, 0.0f, box.half.z}).y);
}
} // namespace

float RuntimeGraphicsEffects::Decal::Shown() const noexcept
{
    return left < 0.0f || !(fade > 0.0f) ? opacity : opacity * std::min(left / fade, 1.0f);
}

bool RuntimeGraphicsEffects::Emit(const Request& request, std::array<float, 4>& result)
{
    const auto values = request.values;
    if (values.size() != Scripting::kScriptEmitterSettings) return false;
    Emitter emitter;
    auto& data = emitter.data;
    data.coneAngle = Get(values, Emission::Spread, 0.0f, 180.0f) * kToRadians;
    data.rate = Get(values, Emission::Rate, 0.01f, 1.0e6f);
    data.lifetime = Get(values, Emission::Lifetime, 0.01f, 600.0f);
    data.variance = Get(values, Emission::Variance, 0.0f, 1.0f);
    data.duration = Get(values, Emission::Duration, 0.0f, kLongest);
    data.maxParticles = static_cast<std::uint32_t>(Get(values, Emission::MaxParticles, 1.0f, 16384.0f));
    data.speed = Get(values, Emission::Speed, 0.0f, 10000.0f);
    data.drag = Get(values, Emission::Drag, 0.0f, 100.0f);
    data.acceleration = GetVector(values, Emission::Acceleration);
    data.startSize = Get(values, Emission::StartSize, 0.0f, 1000.0f);
    data.endSize = Get(values, Emission::EndSize, 0.0f, 1000.0f);
    GetColor(values, Emission::StartColor, data.startColor);
    GetColor(values, Emission::EndColor, data.endColor);
    data.blend = values[static_cast<std::size_t>(Emission::Additive)] != 0.0f
        ? Scene::ParticleBlend::Additive : Scene::ParticleBlend::Alpha;
    data.lit = values[static_cast<std::size_t>(Emission::Lit)] != 0.0f;
    emitter.direction = GetVector(values, Emission::Direction).NormalizedOrZero(1.0e-6f);
    if (emitter.direction.LengthSq() == 0.0f) emitter.direction = {0.0f, 1.0f, 0.0f};
    emitter.offset = {request.numbers[0], request.numbers[1], request.numbers[2]};
    emitter.entity = request.entity;
    emitter.stays = request.numbers[3] != 0.0f;
    emitter.picture = Entity{static_cast<std::uint64_t>(request.volume)};
    // Until the object is seen, and for one that is gone by then.
    data.position = emitter.offset + Vec3{request.position.x, request.position.y, request.position.z};
    data.direction = emitter.direction;
    data.id = static_cast<std::uint64_t>(next_);
    data.seed = static_cast<std::uint32_t>(next_);
    if (emitters_.size() >= kMaxEmitters) emitters_.erase(emitters_.begin());
    emitters_.push_back(emitter);
    result[0] = static_cast<float>(next_++);
    return true;
}

bool RuntimeGraphicsEffects::Place(const Request& request, std::array<float, 4>& result)
{
    const auto values = request.values;
    if (values.size() != Scripting::kScriptDecalSettings) return false;
    Decal decal;
    decal.under = request.numbers[3] != 0.0f;
    decal.normal = GetVector(values, Mark::Normal).NormalizedOrZero(1.0e-6f);
    if (decal.normal.LengthSq() == 0.0f || (decal.under && !request.entity.IsValid())) return false;
    // A picture on a wall stands upright; on the floor its top points
    // forward, where a new object looks.
    const Vec3 top = std::abs(decal.normal.y) > 0.99f ? Vec3{0.0f, 0.0f, -1.0f} : Vec3{0.0f, 1.0f, 0.0f};
    const Vec3 side = top.Cross(decal.normal).Normalized();
    const Vec3 upright = decal.normal.Cross(side);
    const float turn = values[static_cast<std::size_t>(Mark::Turn)] * kToRadians;
    decal.right = side * std::cos(turn) + upright * std::sin(turn);
    decal.up = upright * std::cos(turn) - side * std::sin(turn);
    decal.size = {Get(values, Mark::Width, 0.001f, 1000.0f), Get(values, Mark::Height, 0.001f, 1000.0f),
        Get(values, Mark::Depth, 0.001f, 1000.0f)};
    GetColor(values, Mark::Color, decal.data.color);
    decal.opacity = decal.data.color[3];
    decal.data.roughness = Get(values, Mark::Roughness, -1.0f, 1.0f);
    decal.data.metallic = Get(values, Mark::Metallic, -1.0f, 1.0f);
    const float seconds = Get(values, Mark::Seconds, 0.0f, 1.0e6f);
    decal.left = seconds > 0.0f ? seconds : -1.0f;
    decal.fade = std::min(Get(values, Mark::FadeSeconds, 0.0f, kLongest), seconds);
    decal.entity = request.entity;
    decal.picture = Entity{static_cast<std::uint64_t>(request.volume)};
    decal.position = decal.under ? Vec3{request.position.x, request.position.y, request.position.z}
                                 : Vec3{request.numbers[0], request.numbers[1], request.numbers[2]};
    decal.id = next_;
    if (decals_.size() >= kMaxDecals) decals_.erase(decals_.begin());
    decals_.push_back(decal);
    result[0] = static_cast<float>(next_++);
    return true;
}

bool RuntimeGraphicsEffects::Command(const Request& request, std::array<float, 4>& result)
{
    // A call that names neither a number nor an object would mean them all.
    const auto meant = [&](const auto id, const Entity entity)
    { return request.volume > 0 ? static_cast<std::int64_t>(id) == request.volume : entity.value == request.entity.value; };
    switch (request.operation)
    {
    case Operation::Emit: return Emit(request, result);
    case Operation::PlaceDecal: return Place(request, result);
    case Operation::StopEmitting:
    {
        if (request.volume <= 0 && !request.entity.IsValid()) return false;
        std::erase_if(emitters_, [&](Emitter& emitter)
        {
            if (!meant(emitter.data.id, emitter.entity)) return false;
            result[0] = 1.0f;
            StopBirths(emitter.data);
            return request.numbers[0] != 0.0f || !(emitter.data.time > 0.0f);
        });
        return true;
    }
    case Operation::RemoveDecal:
    {
        const float seconds = std::clamp(request.numbers[0], 0.0f, kLongest);
        std::erase_if(decals_, [&](Decal& decal)
        {
            if (request.volume > 0 && decal.id != request.volume) return false;
            result[0] = 1.0f;
            if (!(seconds > 0.0f)) return true;
            if (decal.left >= 0.0f && decal.left <= seconds) return false;
            decal.opacity = decal.Shown();
            decal.left = decal.fade = seconds;
            return false;
        });
        return true;
    }
    default: return false;
    }
}

void RuntimeGraphicsEffects::Reset() noexcept
{
    emitters_.clear();
    decals_.clear();
}

void RuntimeGraphicsEffects::Draw(Scene::RenderView& view, const float seconds, const Locate& locate,
                                  const Picture& picture)
{
    const float step = std::max(seconds, 0.0f);
    std::erase_if(emitters_, [&](Emitter& emitter)
    {
        auto& data = emitter.data;
        bool active = true;
        if (emitter.entity.IsValid())
        {
            if (const auto place = locate(emitter.entity))
            {
                data.position = place->position + place->box.rotation.Rotate(emitter.offset);
                data.direction = place->box.rotation.Rotate(emitter.direction);
                active = emitter.stays || place->active;
                if (emitter.stays) emitter.entity = {};
            }
            else
            {
                if (!emitter.stays)
                {
                    if (!(data.time > 0.0f)) return true;
                    StopBirths(data);
                }
                emitter.entity = {};
            }
        }
        data.time += data.time > 0.0f ? step : std::min(step, kFirstStep);
        if (data.duration > 0.0f && data.time > data.duration + data.lifetime * (1.0f + data.variance)) return true;
        if (!active) return false;
        data.texture = emitter.picture.IsValid() ? picture(emitter.picture)
                                                 : SagaEngine::Render::TextureHandle::kInvalid;
        view.particleEmitters.push_back(data);
        return false;
    });
    std::erase_if(decals_, [&](Decal& decal)
    {
        auto position = decal.position;
        auto right = decal.right, up = decal.up, normal = decal.normal;
        bool active = true;
        if (decal.entity.IsValid())
        {
            const auto place = locate(decal.entity);
            if (decal.under)
            {
                // From just above its feet, so the object itself stays clean.
                constexpr float kAbove = 0.1f;
                auto box = place ? place->box : RuntimeGraphicsPlace::Box{decal.position, {}, {0.5f, 0.5f, 0.5f}};
                decal.position = box.center;
                decal.position.y -= Below(box) - kAbove + 0.5f * decal.size.z;
                decal.entity = {};
                position = decal.position;
            }
            else if (!place) return true;
            else
            {
                const auto& rotation = place->box.rotation;
                if (!decal.attached)
                {
                    const auto back = rotation.Conjugate();
                    decal.position = back.Rotate(decal.position - place->position);
                    decal.right = back.Rotate(decal.right);
                    decal.up = back.Rotate(decal.up);
                    decal.normal = back.Rotate(decal.normal);
                    decal.attached = true;
                }
                position = place->position + rotation.Rotate(decal.position);
                right = rotation.Rotate(decal.right);
                up = rotation.Rotate(decal.up);
                normal = rotation.Rotate(decal.normal);
                active = place->active;
            }
        }
        if (decal.left >= 0.0f)
        {
            decal.left -= step;
            if (!(decal.left > 0.0f)) return true;
        }
        if (!active) return false;
        SagaEngine::Math::AffineTransform box;
        box.position = position;
        box.xAxis = right * decal.size.x;
        box.yAxis = up * decal.size.y;
        box.zAxis = normal * decal.size.z;
        decal.data.transform = SagaEngine::Math::Mat4::FromAffine(box);
        decal.data.color[3] = decal.Shown();
        decal.data.texture = decal.picture.IsValid() ? picture(decal.picture)
                                                     : SagaEngine::Render::TextureHandle::kInvalid;
        view.decals.push_back(decal.data);
        return false;
    });
}
} // namespace SagaRuntimeApp
