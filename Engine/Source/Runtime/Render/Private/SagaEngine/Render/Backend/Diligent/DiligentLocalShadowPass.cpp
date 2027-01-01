// SPDX-License-Identifier: MPL-2.0
/// @file DiligentLocalShadowPass.cpp
/// @brief Shadows of the local lights: a depth layer for each spot light
///        that casts them and six for each such point light, one a side,
///        drawn with the directional shadow pass's casters and pipelines.
///        The lights' texture tells the draws which layers a light owns.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace SagaEngine::Render::Backend
{

namespace
{

using ::SagaEngine::Math::Mat4;
using ::SagaEngine::Math::Vec3;

static_assert(kSceneMaxLocalShadowLayers == Quality::kMaxLocalShadowLayers);
static_assert(kSceneMaxLocalShadowLayers <= 64u, "the shadow pass keeps a 64-bit mask of views");

constexpr std::uint32_t kPointSides = 6u;
/// Widest spot cone a single layer follows, as half its angle.
constexpr float kMaxSpotHalfAngle = 1.3962634f; // 80 degrees
/// Texels of margin around each layer's square, so the filter's taps near
/// the edge of a point light's side still land on what was drawn.
constexpr float kEdgeTexels = 2.0f;
constexpr float kNearPlane = 0.05f;

[[nodiscard]] GpuFloat4 NoShadow() noexcept
{
    return {-1.0f, 0.0f, 0.0f, 0.0f};
}

/// Whether the sphere at `center` with `radius` reaches into the view of
/// `viewProj`: false only when it lies wholly beyond one of its planes.
[[nodiscard]] bool SphereInView(const Mat4& viewProj, const Vec3& center, float radius) noexcept
{
    // Column-major: row r of the matrix is m[r], m[4 + r], m[8 + r], m[12 + r].
    const float* m = viewProj.Data();
    const auto row = [m](int r) {
        return std::array<float, 4>{m[r], m[4 + r], m[8 + r], m[12 + r]};
    };
    const auto r0 = row(0);
    const auto r1 = row(1);
    const auto r2 = row(2);
    const auto r3 = row(3);
    const std::array<std::array<float, 4>, 6> planes{{
        {r3[0] + r0[0], r3[1] + r0[1], r3[2] + r0[2], r3[3] + r0[3]},
        {r3[0] - r0[0], r3[1] - r0[1], r3[2] - r0[2], r3[3] - r0[3]},
        {r3[0] + r1[0], r3[1] + r1[1], r3[2] + r1[2], r3[3] + r1[3]},
        {r3[0] - r1[0], r3[1] - r1[1], r3[2] - r1[2], r3[3] - r1[3]},
        r2,
        {r3[0] - r2[0], r3[1] - r2[1], r3[2] - r2[2], r3[3] - r2[3]},
    }};
    for (const auto& plane : planes)
    {
        const float length = std::sqrt(plane[0] * plane[0] + plane[1] * plane[1] +
                                       plane[2] * plane[2]);
        if (!(length > 0.0f))
            continue;
        const float distance = plane[0] * center.x + plane[1] * center.y + plane[2] * center.z +
                               plane[3];
        if (distance < -radius * length)
            return false;
    }
    return true;
}

/// An up vector that is not along `direction`.
[[nodiscard]] Vec3 UpFor(const Vec3& direction) noexcept
{
    return std::abs(direction.y) < 0.99f ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{0.0f, 0.0f, 1.0f};
}

[[nodiscard]] Mat4 LightViewProj(const Vec3& position,
                                 const Vec3& direction,
                                 float tanHalf,
                                 float range) noexcept
{
    const float nearPlane = std::min(kNearPlane, range * 0.25f);
    const auto view = Mat4::LookAtRH(position, position + direction, UpFor(direction));
    const auto projection = Mat4::PerspectiveRH_ZO(
        2.0f * std::atan(tanHalf), 1.0f, nearPlane, range);
    return projection * view;
}

/// The sides of a point light, in the order the shaders pick them by the
/// largest axis of the direction away from the light.
constexpr std::array<Vec3, kPointSides> kSides{{
    {1.0f, 0.0f, 0.0f},
    {-1.0f, 0.0f, 0.0f},
    {0.0f, 1.0f, 0.0f},
    {0.0f, -1.0f, 0.0f},
    {0.0f, 0.0f, 1.0f},
    {0.0f, 0.0f, -1.0f},
}};

[[nodiscard]] bool EnsureLocalShadowMap(DiligentBackendState& impl,
                                        std::uint32_t size,
                                        std::uint32_t layers)
{
    auto& map = impl.localShadows;
    if (map.texture.IsValid() && map.size == size && map.layers == layers)
        return true;
    if (!impl.graphics)
        return false;
    if (map.texture.IsValid())
    {
        impl.graphics->DestroyTexture(map.texture);
        map.texture = {};
        map.size = 0;
        map.layers = 0;
    }

    Gfx::TextureDesc desc;
    desc.debugName = "LocalShadowMap";
    desc.width = size;
    desc.height = size;
    desc.arrayLayers = static_cast<std::uint16_t>(layers);
    desc.dimension = Gfx::TextureDimension::Texture2DArray;
    desc.format = Gfx::ResourceFormat::Depth32Float;
    desc.usage = Gfx::TextureUsageFlags::DepthStencil | Gfx::TextureUsageFlags::Sampled;
    map.texture = impl.graphics->CreateTexture(desc);
    if (!map.texture.IsValid())
    {
        LOG_CAT_ERROR(Render, "Render: failed to create the local shadow map");
        return false;
    }
    map.size = size;
    map.layers = layers;
    ++impl.currentFrameDiagnostics.localShadowMapCreations;
    return true;
}

/// The share of a layer's side a light draws: all of it while its reach
/// covers the view's height or more, half while it covers half, a quarter
/// below that. A light the camera is inside of, or an orthographic view,
/// keeps it all.
[[nodiscard]] float LayerScale(const Mat4& projection, float distance, float range) noexcept
{
    const float* p = projection.Data();
    // p[5] is the cotangent of half the view's height, p[11] -1 for a
    // perspective projection and 0 for an orthographic one.
    if (p[11] == 0.0f || distance <= range)
        return 1.0f;
    const float cover = std::abs(p[5]) * range / distance;
    return cover >= 1.0f ? 1.0f : cover >= 0.5f ? 0.5f : 0.25f;
}

void ForgetLocalShadows(LocalLightResources& lights) noexcept
{
    std::fill(lights.shadows.begin(), lights.shadows.end(), NoShadow());
    lights.shadowLayers = 0;
}

} // namespace

void PrepareLocalShadows(DiligentBackendState& impl,
                         const Scene::RenderLightingData& lighting,
                         const Quality::LocalShadowQuality& quality,
                         const Mat4& cameraViewProj,
                         const Vec3& cameraPosition,
                         const Mat4& cameraProjection)
{
    auto& lights = impl.localLights;
    ForgetLocalShadows(lights);
    auto& map = impl.localShadows;
    // Only the first view of a frame owns the map.
    if (!lights.ready || lights.count == 0u || !quality.enabled ||
        !(lighting.shadowsEnabled || lighting.localShadowsEnabled) || map.drawnThisFrame)
        return;

    struct Candidate
    {
        std::uint32_t slot = 0;
        float distanceSq = 0.0f;
    };
    std::vector<Candidate> candidates;
    for (std::uint32_t slot = 0; slot < lights.count; ++slot)
    {
        const auto& light = lighting.localLights[lights.sources[slot]];
        if (light.castsShadows && SphereInView(cameraViewProj, light.position, light.range))
            candidates.push_back({slot, (light.position - cameraPosition).LengthSq()});
    }
    if (candidates.empty())
        return;
    std::stable_sort(candidates.begin(),
                     candidates.end(),
                     [](const Candidate& a, const Candidate& b) {
                         return a.distanceSq < b.distanceSq;
                     });

    const std::uint32_t budget = std::min(quality.layers, kSceneMaxLocalShadowLayers);
    if (!EnsureLocalShadowMap(impl, quality.resolution, budget))
        return;
    map.drawnThisFrame = true;

    auto& diag = impl.currentFrameDiagnostics;
    const float size = static_cast<float>(map.size);

    // The nearest lights that fit take layers, as many as each needs.
    struct Winner
    {
        std::uint32_t slot = 0;
        std::uint32_t sides = 1;
        std::uint32_t owner = 0; ///< One past the light's place in the view.
        std::uint32_t first = kSceneMaxLocalShadowLayers;
    };
    std::vector<Winner> winners;
    std::uint32_t needed = 0;
    for (const auto& candidate : candidates)
    {
        const auto source = lights.sources[candidate.slot];
        const bool spot = lighting.localLights[source].type == Scene::LocalLightType::Spot;
        const std::uint32_t sides = spot ? 1u : kPointSides;
        if (needed + sides > budget)
        {
            ++diag.localShadowLightsDropped;
            continue;
        }
        winners.push_back({candidate.slot, sides, static_cast<std::uint32_t>(source) + 1u});
        needed += sides;
    }

    // Each keeps the layers it had last frame where it still can, so a layer
    // drawn just as before is kept; the others take the first free run.
    std::uint64_t taken = 0u;
    const auto isFree = [&taken](std::uint32_t first, std::uint32_t sides) {
        const std::uint64_t run = ((std::uint64_t{1} << sides) - 1u) << first;
        return (taken & run) == 0u;
    };
    const auto take = [&taken](Winner& winner, std::uint32_t first) {
        winner.first = first;
        taken |= ((std::uint64_t{1} << winner.sides) - 1u) << first;
    };
    for (auto& winner : winners)
    {
        for (std::uint32_t first = 0; first + winner.sides <= budget; ++first)
        {
            const bool owned = std::all_of(map.owner.begin() + first,
                                           map.owner.begin() + first + winner.sides,
                                           [&](std::uint32_t owner) {
                                               return owner == winner.owner;
                                           }) &&
                               map.ownerSides[first] == winner.sides;
            if (owned)
            {
                if (isFree(first, winner.sides))
                    take(winner, first);
                break;
            }
        }
    }
    bool placed = true;
    for (auto& winner : winners)
    {
        if (winner.first != kSceneMaxLocalShadowLayers)
            continue;
        std::uint32_t first = 0;
        while (first + winner.sides <= budget && !isFree(first, winner.sides))
            ++first;
        if (first + winner.sides > budget)
        {
            placed = false;
            break;
        }
        take(winner, first);
    }
    // Too broken up to fit: the layers are given out afresh, in order.
    if (!placed)
    {
        taken = 0u;
        std::uint32_t first = 0;
        for (auto& winner : winners)
        {
            take(winner, first);
            first += winner.sides;
        }
    }

    std::uint32_t end = 0;
    for (const auto& winner : winners)
    {
        const auto& light = lighting.localLights[lights.sources[winner.slot]];
        const bool spot = winner.sides == 1u;
        const Vec3 position = light.position;
        const float range = light.range;
        const std::uint32_t used = winner.first;
        const float scale = quality.scaleWithDistance
                                ? LayerScale(cameraProjection,
                                             (position - cameraPosition).Length(),
                                             range)
                                : 1.0f;
        // The margin is in the texels the light draws.
        const float drawn = size * scale;
        const float margin = 1.0f + 2.0f * kEdgeTexels / drawn;
        float tanHalf = margin;
        if (spot)
        {
            const auto& packedDirection = lights.packed[3u * winner.slot + 2u];
            const Vec3 direction{packedDirection.x, packedDirection.y, packedDirection.z};
            const float halfAngle = std::min(std::acos(std::clamp(light.outerConeCos, -1.0f, 1.0f)),
                                             kMaxSpotHalfAngle);
            tanHalf = std::tan(halfAngle) * margin;
            map.viewProj[used] = LightViewProj(position, direction, tanHalf, range);
        }
        else
        {
            for (std::uint32_t side = 0; side < kPointSides; ++side)
                map.viewProj[used + side] = LightViewProj(position, kSides[side], tanHalf, range);
        }
        // The scene reads the layer through the same view squeezed into its
        // top left corner: x' = s x + (s - 1) w and y' = s y + (1 - s) w.
        Mat4 corner = Mat4::Identity();
        float* c = corner.Data();
        c[0] = scale;
        c[5] = scale;
        c[12] = scale - 1.0f;
        c[13] = 1.0f - scale;
        for (std::uint32_t layer = used; layer < used + winner.sides; ++layer)
        {
            map.scale[layer] = scale;
            const auto read = corner * map.viewProj[layer];
            const float* m = read.Data();
            for (std::uint32_t column = 0; column < 4u; ++column)
                lights.shadowMatrices[4u * layer + column] = {
                    m[4u * column], m[4u * column + 1u], m[4u * column + 2u], m[4u * column + 3u]};
            map.owner[layer] = winner.owner;
            map.ownerSides[layer] = winner.sides;
        }
        lights.shadows[winner.slot] = {static_cast<float>(used),
                                       static_cast<float>(winner.sides),
                                       2.0f * tanHalf / drawn,
                                       1.0f / size};
        end = std::max(end, used + winner.sides);
        ++diag.localShadowLightsDrawn;
        if (scale < 1.0f)
            diag.localShadowLayersScaled += winner.sides;
    }
    map.layersThisFrame = taken;
    lights.shadowLayers = end;
}

void RenderLocalShadowGraph(DiligentBackendState& impl, const DrawList& list)
{
    SAGA_PROFILE_BLOCK("Render::LocalShadows");
    auto& lights = impl.localLights;
    auto& map = impl.localShadows;
    if (lights.shadowLayers == 0u)
        return;

    std::vector<ShadowView> views;
    for (std::uint32_t layer = 0; layer < lights.shadowLayers; ++layer)
    {
        if ((map.layersThisFrame >> layer) & 1u)
            views.push_back({map.viewProj[layer], layer, map.scale[layer]});
    }
    auto& diag = impl.currentFrameDiagnostics;
    const bool reuse = impl.quality.applied.localShadows.reuse;
    if (!reuse)
        map.cache = {};
    if (!DrawShadowViews(impl,
                         list,
                         map.texture,
                         map.size,
                         views,
                         true,
                         "LocalShadows",
                         diag.localShadowDrawCalls,
                         reuse ? &map.cache : nullptr,
                         &diag.localShadowLayersReused))
    {
        LOG_CAT_ERROR(Render, "Submit: local shadow graph was not submitted");
        diag.localShadowLightsDrawn = 0;
        ForgetLocalShadows(lights);
        return;
    }
    ++diag.localShadowPassExecuted;
    diag.localShadowLayersDrawn += static_cast<std::uint32_t>(views.size());
}

Gfx::TextureHandle LocalShadowInput(const DiligentBackendState& impl) noexcept
{
    return impl.localShadows.texture;
}

void DestroyLocalShadowMap(DiligentBackendState& impl) noexcept
{
    if (impl.graphics && impl.localShadows.texture.IsValid())
        impl.graphics->DestroyTexture(impl.localShadows.texture);
    impl.localShadows = {};
}

} // namespace SagaEngine::Render::Backend
