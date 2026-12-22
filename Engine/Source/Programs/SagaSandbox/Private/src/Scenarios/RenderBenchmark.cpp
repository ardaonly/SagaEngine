// SPDX-License-Identifier: MPL-2.0
#include "RenderBenchmark.h"

#include <SagaEngine/Math/Quat.h>
#include <SagaEngine/Render/Materials/Material.h>
#include <SagaEngine/Render/Materials/MeshAsset.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numeric>

namespace SagaSandbox::RenderBench
{
namespace
{
namespace Render = SagaEngine::Render;
namespace Quality = SagaEngine::Render::Quality;
using SagaEngine::Math::Mat4;
using SagaEngine::Math::Quat;
using SagaEngine::Math::Vec3;

constexpr float kPi = 3.14159265358979f;

/// A value from 0 to 1 that looks random for each index and salt.
[[nodiscard]] float Hash(std::uint32_t index, std::uint32_t salt) noexcept
{
    std::uint32_t x = index * 0x9E3779B1u + salt * 0x85EBCA77u;
    x ^= x >> 15;
    x *= 0x2C1B3C6Du;
    x ^= x >> 12;
    x *= 0x297A2D39u;
    x ^= x >> 15;
    return static_cast<float>(x & 0xFFFFFFu) / static_cast<float>(0xFFFFFFu);
}

[[nodiscard]] Render::MeshVertex Vertex(Vec3 position, Vec3 normal, Vec3 tangent, float u, float v)
{
    Render::MeshVertex vertex{};
    vertex.position = {position.x, position.y, position.z};
    vertex.normal = {normal.x, normal.y, normal.z};
    vertex.tangent = {tangent.x, tangent.y, tangent.z};
    vertex.handedness = 1.0f;
    vertex.uv0 = {u, v};
    return vertex;
}

void Finish(Render::MeshAsset& asset, Vec3 halfExtents)
{
    auto& lod = asset.lods[0];
    asset.lodCount = 1;
    asset.rootBounds.halfExtents = {halfExtents.x, halfExtents.y, halfExtents.z};
    lod.vertexCountHint = static_cast<std::uint32_t>(lod.vertices.size());
    lod.indexCountHint = static_cast<std::uint32_t>(lod.indices.size());
    lod.approxGpuBytes = lod.vertices.size() * sizeof(Render::MeshVertex) +
                         lod.indices.size() * sizeof(std::uint32_t);
}

/// A unit box, one quad per side so each side keeps its own normal.
[[nodiscard]] Render::MeshAsset Box()
{
    Render::MeshAsset asset{};
    asset.meshId = 901;
    asset.debugName = "RenderBenchmarkBox";
    auto& lod = asset.lods[0];
    const std::array<std::array<Vec3, 3>, 6> sides{{
        {{{1, 0, 0}, {0, 0, -1}, {0, 1, 0}}},
        {{{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}}},
        {{{0, 1, 0}, {1, 0, 0}, {0, 0, -1}}},
        {{{0, -1, 0}, {1, 0, 0}, {0, 0, 1}}},
        {{{0, 0, 1}, {1, 0, 0}, {0, 1, 0}}},
        {{{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}}},
    }};
    for (const auto& side : sides)
    {
        const Vec3 n = side[0];
        const Vec3 t = side[1];
        const Vec3 b = side[2];
        const auto base = static_cast<std::uint32_t>(lod.vertices.size());
        const auto corner = [&](float s, float r) {
            return Vec3{(n.x + t.x * s + b.x * r) * 0.5f,
                        (n.y + t.y * s + b.y * r) * 0.5f,
                        (n.z + t.z * s + b.z * r) * 0.5f};
        };
        lod.vertices.push_back(Vertex(corner(-1, -1), n, t, 0, 1));
        lod.vertices.push_back(Vertex(corner(1, -1), n, t, 1, 1));
        lod.vertices.push_back(Vertex(corner(1, 1), n, t, 1, 0));
        lod.vertices.push_back(Vertex(corner(-1, 1), n, t, 0, 0));
        for (const std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
            lod.indices.push_back(base + i);
    }
    Finish(asset, {0.5f, 0.5f, 0.5f});
    return asset;
}

/// One level of a sphere of radius 0.5, `around` segments round and `down`
/// from pole to pole.
void SphereLevel(Render::MeshLod& lod, std::uint32_t around, std::uint32_t down)
{
    for (std::uint32_t y = 0; y <= down; ++y)
    {
        const float v = static_cast<float>(y) / down;
        const float theta = v * kPi;
        for (std::uint32_t x = 0; x <= around; ++x)
        {
            const float u = static_cast<float>(x) / around;
            const float phi = u * 2.0f * kPi;
            const Vec3 n{std::sin(theta) * std::cos(phi),
                         std::cos(theta),
                         std::sin(theta) * std::sin(phi)};
            const Vec3 t{-std::sin(phi), 0.0f, std::cos(phi)};
            lod.vertices.push_back(Vertex({n.x * 0.5f, n.y * 0.5f, n.z * 0.5f}, n, t, u, v));
        }
    }
    for (std::uint32_t y = 0; y < down; ++y)
    {
        for (std::uint32_t x = 0; x < around; ++x)
        {
            const std::uint32_t a = y * (around + 1) + x;
            const std::uint32_t b = a + around + 1;
            for (const std::uint32_t i : {a, a + 1, b, a + 1, b + 1, b})
                lod.indices.push_back(i);
        }
    }
    lod.vertexCountHint = static_cast<std::uint32_t>(lod.vertices.size());
    lod.indexCountHint = static_cast<std::uint32_t>(lod.indices.size());
    lod.approxGpuBytes = lod.vertices.size() * sizeof(Render::MeshVertex) +
                         lod.indices.size() * sizeof(std::uint32_t);
}

/// A sphere of radius 0.5: 24 segments round and 16 from pole to pole up
/// close, 12 by 8 from 15 m and 8 by 6 from 35 m.
[[nodiscard]] Render::MeshAsset Sphere()
{
    Render::MeshAsset asset{};
    asset.meshId = 902;
    asset.debugName = "RenderBenchmarkSphere";
    asset.rootBounds.halfExtents = {0.5f, 0.5f, 0.5f};
    SphereLevel(asset.lods[0], 24, 16);
    SphereLevel(asset.lods[1], 12, 8);
    asset.lods[1].screenDistanceThreshold = 15.0f;
    SphereLevel(asset.lods[2], 8, 6);
    asset.lods[2].screenDistanceThreshold = 35.0f;
    asset.lodCount = 3;
    return asset;
}

/// The ground: one quad facing up, `half` metres to each side.
[[nodiscard]] Render::MeshAsset Ground(float half)
{
    Render::MeshAsset asset{};
    asset.meshId = 903;
    asset.debugName = "RenderBenchmarkGround";
    auto& lod = asset.lods[0];
    const Vec3 up{0, 1, 0};
    const Vec3 t{1, 0, 0};
    lod.vertices = {Vertex({-half, 0, half}, up, t, 0, 1),
                    Vertex({half, 0, half}, up, t, 1, 1),
                    Vertex({half, 0, -half}, up, t, 1, 0),
                    Vertex({-half, 0, -half}, up, t, 0, 0)};
    lod.indices = {0, 1, 2, 0, 2, 3};
    Finish(asset, {half, 0.0f, half});
    return asset;
}

[[nodiscard]] const char* PresetName(Quality::RenderQualityPreset preset) noexcept
{
    switch (preset)
    {
    case Quality::RenderQualityPreset::Low:
        return "Low";
    case Quality::RenderQualityPreset::Medium:
        return "Medium";
    case Quality::RenderQualityPreset::High:
        return "High";
    case Quality::RenderQualityPreset::Ultra:
        return "Ultra";
    }
    return "Unknown";
}

} // namespace

std::vector<Stage> DefaultStages()
{
    using Quality::RenderQualityPreset;
    return {{1000u, RenderQualityPreset::High},
            {4000u, RenderQualityPreset::High},
            {16000u, RenderQualityPreset::High},
            {4000u, RenderQualityPreset::Low},
            {4000u, RenderQualityPreset::Medium},
            {4000u, RenderQualityPreset::Ultra}};
}

Stats Summarize(std::vector<double> samples)
{
    Stats stats{};
    if (samples.empty())
        return stats;
    std::sort(samples.begin(), samples.end());
    const auto rank = [&](double percent) {
        const auto index = static_cast<std::size_t>(
            std::ceil(percent / 100.0 * static_cast<double>(samples.size())));
        return samples[std::clamp<std::size_t>(index, 1u, samples.size()) - 1u];
    };
    stats.frames = static_cast<std::uint32_t>(samples.size());
    stats.averageMs = std::accumulate(samples.begin(), samples.end(), 0.0) /
                      static_cast<double>(samples.size());
    stats.medianMs = rank(50.0);
    stats.p95Ms = rank(95.0);
    stats.p99Ms = rank(99.0);
    stats.worstMs = samples.back();
    return stats;
}

float HalfExtent(std::uint32_t count) noexcept
{
    const auto side = static_cast<std::uint32_t>(std::ceil(std::sqrt(static_cast<double>(count))));
    return 0.5f * kSpacing * static_cast<float>(std::max(side, 1u));
}

std::vector<ObjectPlacement> Layout(std::uint32_t count)
{
    std::vector<ObjectPlacement> layout;
    layout.reserve(count);
    const auto side = static_cast<std::uint32_t>(std::ceil(std::sqrt(static_cast<double>(count))));
    const float half = HalfExtent(count);
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const float x = -half + kSpacing * (static_cast<float>(i % side) + 0.5f);
        const float z = -half + kSpacing * (static_cast<float>(i / side) + 0.5f);
        ObjectPlacement placement{};
        placement.mesh = i % 3u == 0u ? 1u : 0u;
        placement.material = i % kMaterials;
        const float size = 0.8f + 1.2f * Hash(i, 1u);
        const float height = placement.mesh == 1u ? size : size * (1.0f + 2.0f * Hash(i, 2u));
        const float turn = 2.0f * kPi * Hash(i, 3u);
        placement.model = Mat4::FromTranslation({x + 0.6f * (Hash(i, 4u) - 0.5f),
                                                 0.5f * height,
                                                 z + 0.6f * (Hash(i, 5u) - 0.5f)}) *
                          Mat4::FromQuat(Quat::FromAxisAngle({0, 1, 0}, turn)) *
                          Mat4::FromScale({size, height, size});
        layout.push_back(placement);
    }
    return layout;
}

Render::Scene::Camera CameraAt(std::uint32_t count, std::uint32_t frame, float aspect)
{
    const float half = HalfExtent(count);
    const float angle = 2.0f * kPi * static_cast<float>(frame % kTurnFrames) /
                        static_cast<float>(kTurnFrames);
    const float radius = 0.6f * half + 10.0f;
    Render::Scene::Camera camera{};
    camera.position = {radius * std::cos(angle), 12.0f, radius * std::sin(angle)};
    // Looking across the grid, a little down, so near and far objects show.
    const Vec3 target{-0.3f * radius * std::cos(angle), 2.0f, -0.3f * radius * std::sin(angle)};
    camera.view = Mat4::LookAtRH(camera.position, target, {0, 1, 0});
    camera.projection = Mat4::PerspectiveRH_ZO(1.0472f, std::max(aspect, 0.1f), 0.1f, 1000.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

void Light(Render::Scene::RenderView& view, std::uint32_t count)
{
    auto& lighting = view.lighting;
    lighting.directionalEnabled = true;
    lighting.shadowsEnabled = true;
    lighting.directional.direction = Vec3{-0.4f, -0.7f, -0.3f}.Normalized();
    lighting.directional.color = {1.0f, 0.95f, 0.88f};
    lighting.directional.intensity = 2.5f;
    lighting.localLights.clear();
    const float half = HalfExtent(count);
    for (std::uint32_t i = 0; i < kLocalLights; ++i)
    {
        Render::Scene::LocalLightData light{};
        light.type = i % 4u == 0u ? Render::Scene::LocalLightType::Spot
                                  : Render::Scene::LocalLightType::Point;
        light.position = {half * (2.0f * Hash(i, 11u) - 1.0f),
                          3.0f + 3.0f * Hash(i, 12u),
                          half * (2.0f * Hash(i, 13u) - 1.0f)};
        light.direction = {0.0f, -1.0f, 0.0f};
        light.color = {0.6f + 0.4f * Hash(i, 14u),
                       0.6f + 0.4f * Hash(i, 15u),
                       0.6f + 0.4f * Hash(i, 16u)};
        light.intensity = 4.0f;
        light.range = 12.0f;
        light.castsShadows = i < 8u;
        lighting.localLights.push_back(light);
    }
}

std::string Report(const RunInfo& info, const std::vector<StageResult>& results)
{
    std::string out;
    char line[256];
    std::snprintf(line,
                  sizeof(line),
                  "Saga render benchmark\nadapter: %s, %ux%u, vsync %s\n"
                  "frames per stage: %u after %u to warm up\n\n",
                  info.adapter.c_str(),
                  info.width,
                  info.height,
                  info.vsync ? "on (frame times stop at the display's rate)" : "off",
                  BenchmarkRun::kMeasuredFrames,
                  BenchmarkRun::kWarmupFrames);
    out += line;
    out += "objects  preset  draws   cpu avg  median     p95     p99   worst   gpu ms\n";
    for (const auto& result : results)
    {
        char gpu[32];
        if (result.gpuTimed)
            std::snprintf(gpu, sizeof(gpu), "%8.2f", result.gpuFrameMs);
        else
            std::snprintf(gpu, sizeof(gpu), "%8s", "-");
        std::snprintf(line,
                      sizeof(line),
                      "%7u  %-6s %6u  %8.2f %7.2f %7.2f %7.2f %7.2f %s\n",
                      result.stage.objects,
                      PresetName(result.stage.preset),
                      result.drawItems,
                      result.cpu.averageMs,
                      result.cpu.medianMs,
                      result.cpu.p95Ms,
                      result.cpu.p99Ms,
                      result.cpu.worstMs,
                      gpu);
        out += line;
    }
    for (const auto& result : results)
    {
        if (!result.gpuTimed || result.gpuPasses.empty())
            continue;
        std::snprintf(line,
                      sizeof(line),
                      "\nGPU passes, %u objects at %s (ms per frame):\n",
                      result.stage.objects,
                      PresetName(result.stage.preset));
        out += line;
        for (const auto& [name, ms] : result.gpuPasses)
        {
            std::snprintf(line, sizeof(line), "  %-28s %7.3f\n", name.c_str(), ms);
            out += line;
        }
    }
    return out;
}

bool BenchmarkRun::Start(Render::Backend::IRenderBackend& backend, std::vector<Stage> stages)
{
    Stop();
    m_error.clear();
    m_results.clear();
    m_stages = std::move(stages);
    m_backend = &backend;

    std::uint32_t most = 1;
    for (const auto& stage : m_stages)
        most = std::max(most, stage.objects);
    m_meshes = {backend.CreateMesh(Box()),
                backend.CreateMesh(Sphere()),
                backend.CreateMesh(Ground(HalfExtent(most) + 60.0f))};
    const std::array<std::uint8_t, 4> white{255, 255, 255, 255};
    m_white = backend.CreateTexture(1, 1, white.data());

    // Eight surfaces: painted, plastic, metal, rough stone, and one with a
    // clear coat; the ninth is the ground.
    for (std::uint32_t i = 0; i <= kMaterials; ++i)
    {
        Render::MaterialRuntime material{};
        material.materialId = 9100u + i;
        material.renderQueue = Render::MaterialRenderQueue::Opaque;
        material.cullMode = Render::MaterialCullMode::Back;
        material.shadingModel = Render::OpaqueShadingModel::LitPBR;
        material.writesDepth = true;
        material.textures[static_cast<std::size_t>(Render::MaterialTextureSlot::Albedo)] = m_white;
        if (i == kMaterials)
        {
            material.baseColor = {0.45f, 0.47f, 0.42f, 1.0f};
            material.roughness = 0.9f;
        }
        else
        {
            material.baseColor = {0.25f + 0.7f * Hash(i, 21u),
                                  0.25f + 0.7f * Hash(i, 22u),
                                  0.25f + 0.7f * Hash(i, 23u),
                                  1.0f};
            material.metallic = i % 4u == 1u ? 1.0f : 0.0f;
            material.roughness = 0.2f + 0.7f * Hash(i, 24u);
            material.clearCoat = i == 6u ? 1.0f : 0.0f;
        }
        m_materials[i] = backend.CreateMaterial(material);
    }

    bool ok = m_white != Render::TextureHandle::kInvalid;
    for (const auto mesh : m_meshes)
        ok = ok && mesh != Render::World::MeshId::kInvalid;
    for (const auto material : m_materials)
        ok = ok && material != Render::World::MaterialId::kInvalid;
    if (!ok || m_stages.empty())
    {
        m_error = m_stages.empty() ? "No stages to run." : "The backend could not make the scene.";
        Stop();
        return false;
    }
    m_stage = 0;
    BeginStage();
    return true;
}

void BenchmarkRun::Stop()
{
    if (m_backend)
    {
        for (const auto material : m_materials)
        {
            if (material != Render::World::MaterialId::kInvalid)
                m_backend->DestroyMaterial(material);
        }
        for (const auto mesh : m_meshes)
        {
            if (mesh != Render::World::MeshId::kInvalid)
                m_backend->DestroyMesh(mesh);
        }
        if (m_white != Render::TextureHandle::kInvalid)
            m_backend->DestroyTexture(m_white);
        m_backend->SetQualitySettings(
            Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::High));
    }
    m_meshes.fill(Render::World::MeshId::kInvalid);
    m_materials.fill(Render::World::MaterialId::kInvalid);
    m_white = Render::TextureHandle::kInvalid;
    m_backend = nullptr;
    m_stages.clear();
    m_layout.clear();
    m_stage = 0;
}

float BenchmarkRun::Progress() const noexcept
{
    if (m_stages.empty())
        return 0.0f;
    const float perStage = static_cast<float>(kWarmupFrames + kMeasuredFrames);
    const float done = static_cast<float>(m_stage) +
                       (Running() ? static_cast<float>(m_frame) / perStage : 0.0f);
    return std::min(done / static_cast<float>(m_stages.size()), 1.0f);
}

void BenchmarkRun::BeginStage()
{
    const auto& stage = m_stages[m_stage];
    m_layout = Layout(stage.objects);
    m_frame = 0;
    m_samples.clear();
    m_samples.reserve(kMeasuredFrames);
    m_gpuLastFrameMs = -1.0;
    m_gpuLastFrames = 0;
    m_gpuWeight = 0.0;
    m_gpuFrameSum = 0.0;
    m_gpuPassSums.clear();
    m_backend->SetQualitySettings(Quality::MakeRenderQualitySettings(stage.preset));
}

void BenchmarkRun::ReadGpu()
{
    // The backend averages its timings over about half a second; each new
    // average counts by the frames in it.
    const auto report = m_backend->GpuPassTimings();
    if (!report.supported || report.sampledFrames == 0u)
        return;
    if (report.frameMilliseconds == m_gpuLastFrameMs && report.sampledFrames == m_gpuLastFrames)
        return;
    m_gpuLastFrameMs = report.frameMilliseconds;
    m_gpuLastFrames = report.sampledFrames;
    const double weight = static_cast<double>(report.sampledFrames);
    m_gpuWeight += weight;
    m_gpuFrameSum += weight * report.frameMilliseconds;
    for (const auto& scope : report.scopes)
    {
        auto found = std::find_if(m_gpuPassSums.begin(),
                                  m_gpuPassSums.end(),
                                  [&](const auto& pass) { return pass.first == scope.name; });
        if (found == m_gpuPassSums.end())
            m_gpuPassSums.emplace_back(scope.name, weight * scope.milliseconds);
        else
            found->second += weight * scope.milliseconds;
    }
}

void BenchmarkRun::EndStage()
{
    StageResult result{};
    result.stage = m_stages[m_stage];
    result.drawItems = static_cast<std::uint32_t>(m_layout.size()) + 1u;
    result.cpu = Summarize(m_samples);
    result.gpuTimed = m_gpuWeight > 0.0;
    if (result.gpuTimed)
    {
        result.gpuFrameMs = m_gpuFrameSum / m_gpuWeight;
        for (const auto& [name, sum] : m_gpuPassSums)
            result.gpuPasses.emplace_back(name, sum / m_gpuWeight);
    }
    m_results.push_back(std::move(result));
    ++m_stage;
    if (m_stage < m_stages.size())
        BeginStage();
    else
        m_backend->SetQualitySettings(
            Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::High));
}

void BenchmarkRun::Frame(double seconds)
{
    if (!Running())
        return;
    // The first frame of a stage follows the last of the one before, so it
    // is part of the warm up like the rest.
    if (m_frame >= kWarmupFrames)
    {
        m_samples.push_back(seconds * 1000.0);
        ReadGpu();
    }
    ++m_frame;
    if (m_frame >= kWarmupFrames + kMeasuredFrames)
        EndStage();
}

void BenchmarkRun::Prepare(Render::Scene::Camera& camera,
                           Render::Scene::RenderView& view,
                           float aspect) const
{
    if (!Running())
        return;
    const auto objects = m_stages[m_stage].objects;
    camera = CameraAt(objects, m_frame, aspect);
    Light(view, objects);
    view.drawItems.clear();
    view.drawItems.reserve(m_layout.size() + 1u);
    Render::Scene::DrawItem ground{};
    ground.mesh = m_meshes[2];
    ground.material = m_materials[kMaterials];
    view.drawItems.push_back(ground);
    for (const auto& placement : m_layout)
    {
        Render::Scene::DrawItem item{};
        item.mesh = m_meshes[placement.mesh];
        item.material = m_materials[placement.material];
        item.model = placement.model;
        view.drawItems.push_back(item);
    }
}

} // namespace SagaSandbox::RenderBench
