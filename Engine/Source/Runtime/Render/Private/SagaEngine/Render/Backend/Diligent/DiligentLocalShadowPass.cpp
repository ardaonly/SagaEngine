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
                         const Vec3& cameraPosition)
{
    auto& lights = impl.localLights;
    ForgetLocalShadows(lights);
    auto& map = impl.localShadows;
    // Only the first view of a frame owns the map.
    if (!lights.ready || lights.count == 0u || !quality.enabled || !lighting.shadowsEnabled ||
        map.drawnThisFrame)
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
    const float margin = 1.0f + 2.0f * kEdgeTexels / size;
    std::uint32_t used = 0;
    for (const auto& candidate : candidates)
    {
        const auto& light = lighting.localLights[lights.sources[candidate.slot]];
        const bool spot = light.type == Scene::LocalLightType::Spot;
        const std::uint32_t sides = spot ? 1u : kPointSides;
        if (used + sides > budget)
        {
            ++diag.localShadowLightsDropped;
            continue;
        }
        const Vec3 position = light.position;
        const float range = light.range;
        float tanHalf = margin;
        if (spot)
        {
            const auto& packedDirection = lights.packed[3u * candidate.slot + 2u];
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
        for (std::uint32_t layer = used; layer < used + sides; ++layer)
        {
            const float* m = map.viewProj[layer].Data();
            for (std::uint32_t column = 0; column < 4u; ++column)
                lights.shadowMatrices[4u * layer + column] = {
                    m[4u * column], m[4u * column + 1u], m[4u * column + 2u], m[4u * column + 3u]};
        }
        lights.shadows[candidate.slot] = {static_cast<float>(used),
                                          static_cast<float>(sides),
                                          2.0f * tanHalf / size,
                                          1.0f / size};
        used += sides;
        ++diag.localShadowLightsDrawn;
    }
    lights.shadowLayers = used;
}

void RenderLocalShadowGraph(DiligentBackendState& impl, const DrawList& list)
{
    SAGA_PROFILE_BLOCK("Render::LocalShadows");
    auto& lights = impl.localLights;
    const auto& map = impl.localShadows;
    if (lights.shadowLayers == 0u)
        return;

    std::vector<ShadowView> views(lights.shadowLayers);
    for (std::uint32_t layer = 0; layer < lights.shadowLayers; ++layer)
        views[layer] = {map.viewProj[layer], layer};
    auto& diag = impl.currentFrameDiagnostics;
    if (!DrawShadowViews(impl,
                         list,
                         map.texture,
                         map.size,
                         views,
                         true,
                         "LocalShadows",
                         diag.localShadowDrawCalls))
    {
        LOG_CAT_ERROR(Render, "Submit: local shadow graph was not submitted");
        diag.localShadowLightsDrawn = 0;
        ForgetLocalShadows(lights);
        return;
    }
    ++diag.localShadowPassExecuted;
    diag.localShadowLayersDrawn += lights.shadowLayers;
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
