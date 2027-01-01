// SPDX-License-Identifier: MPL-2.0
#include "RuntimeGraphicsAreas.h"

#include <algorithm>
#include <cmath>

namespace SagaRuntimeApp
{
namespace
{
namespace Scene = SagaEngine::Render::Scene;
using Vec3 = RuntimeGraphicsAreas::Vec3;
using Operation = SagaEngine::Scripting::ScriptGraphicsOperation;

/// Seconds between drawings while the light keeps changing. The reflections
/// are drawn in one frame, the indirect light a little on each.
constexpr float kReflectionsSoonest = 1.0f;
constexpr float kIndirectSoonest = 0.5f;
/// Meters a box moves before it counts as moved.
constexpr float kMoved = 0.01f;

void Add(std::vector<float>& values, const Vec3& value) { values.insert(values.end(), {value.x, value.y, value.z}); }

/// Everything that lights a place.
[[nodiscard]] std::vector<float> LightOf(const Scene::RenderView& view)
{
    std::vector<float> values;
    values.reserve(24 + view.lighting.localLights.size() * 15);
    const auto& sky = view.environment.sky;
    for (const auto& color : {sky.zenithColor, sky.horizonColor, sky.groundColor}) Add(values, color);
    const auto& fog = view.environment.fog;
    if (fog.enabled)
    {
        Add(values, fog.color);
        values.push_back(fog.maxOpacity);
    }
    if (view.lighting.directionalEnabled)
    {
        const auto& sun = view.lighting.directional;
        Add(values, sun.direction);
        Add(values, sun.color);
        values.insert(values.end(), {sun.intensity, view.lighting.shadowsEnabled ? 1.0f : 0.0f});
    }
    for (const auto& lamp : view.lighting.localLights)
    {
        Add(values, lamp.position);
        Add(values, lamp.direction);
        Add(values, lamp.color);
        values.insert(values.end(), {static_cast<float>(lamp.type), lamp.intensity, lamp.range, lamp.innerConeCos,
            lamp.outerConeCos, lamp.castsShadows ? 1.0f : 0.0f});
    }
    return values;
}

/// How far a turned box reaches along the world's axes.
[[nodiscard]] Vec3 Reach(const RuntimeGraphicsPlace::Box& box) noexcept
{
    const Vec3 x = box.rotation.Rotate({box.half.x, 0.0f, 0.0f});
    const Vec3 y = box.rotation.Rotate({0.0f, box.half.y, 0.0f});
    const Vec3 z = box.rotation.Rotate({0.0f, 0.0f, box.half.z});
    const auto along = [](const float a, const float b, const float c)
    { return std::max(std::abs(a) + std::abs(b) + std::abs(c), 0.05f); };
    return {along(x.x, y.x, z.x), along(x.y, y.y, z.y), along(x.z, y.z, z.z)};
}

[[nodiscard]] bool Near(const Vec3& a, const Vec3& b) noexcept
{
    return std::abs(a.x - b.x) <= kMoved && std::abs(a.y - b.y) <= kMoved && std::abs(a.z - b.z) <= kMoved;
}
} // namespace

bool RuntimeGraphicsAreas::Command(const Request& request, std::array<float, 4>& result)
{
    const auto& numbers = request.numbers;
    switch (request.operation)
    {
    case Operation::AddLightArea:
    {
        if (!request.entity.IsValid() || (numbers[0] != 0.0f && numbers[0] != 1.0f) || numbers[1] < 0.0f) return false;
        auto& areas = sides_[numbers[0] == 0.0f ? 0 : 1].areas;
        // One of each for an object; asking again changes it.
        std::erase_if(areas, [&](const Area& area) { return area.entity.value == request.entity.value; });
        areas.push_back({next_, request.entity, numbers[1], {}, {}, false});
        result[0] = static_cast<float>(next_++);
        return true;
    }
    case Operation::RemoveLightArea:
        if (request.volume <= 0 && !request.entity.IsValid()) return false;
        for (auto& side : sides_)
            if (std::erase_if(side.areas, [&](const Area& area)
                { return request.volume > 0 ? area.id == request.volume : area.entity.value == request.entity.value; }) > 0)
                result[0] = 1.0f;
        return true;
    case Operation::RefreshLight: asked_ = true; return true;
    case Operation::RefreshLightEvery:
        every_ = numbers[0] > 0.0f ? std::max(numbers[0], 0.1f) : 0.0f;
        return true;
    default: return false;
    }
}

void RuntimeGraphicsAreas::Reset() noexcept
{
    for (auto& side : sides_)
    {
        side.areas.clear();
        side.shown = 0;
        // The revision goes on, so nothing of the last scene is taken for new.
    }
    every_ = 0.0f;
    asked_ = false;
}

const RuntimeGraphicsAreas::Area* RuntimeGraphicsAreas::Choose(const Side& side, const Vec3& camera) noexcept
{
    const Area* inside = nullptr;
    const Area* nearest = nullptr;
    float smallest = 0.0f, closest = 0.0f;
    for (const auto& area : side.areas)
    {
        if (!area.active) continue;
        const Vec3 size = area.high - area.low;
        const Vec3 away{std::max({area.low.x - camera.x, camera.x - area.high.x, 0.0f}),
            std::max({area.low.y - camera.y, camera.y - area.high.y, 0.0f}),
            std::max({area.low.z - camera.z, camera.z - area.high.z, 0.0f})};
        const float volume = size.x * size.y * size.z;
        const float distance = area.id == side.shown ? -1.0f : away.LengthSq();
        if (away.LengthSq() == 0.0f && (!inside || volume < smallest))
        {
            inside = &area;
            smallest = volume;
        }
        if (!nearest || distance < closest)
        {
            nearest = &area;
            closest = distance;
        }
    }
    return inside ? inside : nearest;
}

const RuntimeGraphicsAreas::Area* RuntimeGraphicsAreas::Advance(Side& side, const float soonest, const Vec3& camera,
    const float seconds, const std::vector<float>& light, const Locate& locate, bool& again)
{
    std::erase_if(side.areas, [&](Area& area)
    {
        const auto place = locate(area.entity);
        if (!place) return true;
        const Vec3 reach = Reach(place->box);
        area.low = place->box.center - reach;
        area.high = place->box.center + reach;
        area.active = place->active;
        return false;
    });
    const auto* area = Choose(side, camera);
    side.waited += std::max(seconds, 0.0f);
    if (!area)
    {
        side.shown = 0;
        return nullptr;
    }
    const bool changed = !Near(area->low, side.low) || !Near(area->high, side.high) || light != side.light;
    if (area->id != side.shown || asked_ || (changed && side.waited >= soonest) ||
        (every_ > 0.0f && side.waited >= every_))
    {
        side.shown = area->id;
        side.low = area->low;
        side.high = area->high;
        side.light = light;
        side.waited = 0.0f;
        ++side.revision;
        again = true;
    }
    return area;
}

bool RuntimeGraphicsAreas::Light(Scene::RenderView& view, const Vec3& camera, const float seconds, const Locate& locate)
{
    const auto light = LightOf(view);
    bool again = false;
    const auto fill = [](auto& data, const Side& side, const Area& area)
    {
        data.enabled = true;
        data.followsLight = false;
        data.boxMin = side.low;
        data.boxMax = side.high;
        data.blendDistance = area.blend;
        data.revision = side.revision;
    };
    if (const auto* area = Advance(sides_[0], kReflectionsSoonest, camera, seconds, light, locate, again))
    {
        auto& probe = view.environment.probe;
        fill(probe, sides_[0], *area);
        probe.position = (probe.boxMin + probe.boxMax) * 0.5f;
    }
    if (const auto* area = Advance(sides_[1], kIndirectSoonest, camera, seconds, light, locate, again))
        fill(view.environment.irradiance, sides_[1], *area);
    asked_ = false;
    return again;
}
} // namespace SagaRuntimeApp
