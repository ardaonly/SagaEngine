// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendLodGpuTests.cpp
/// @brief Levels of detail: which level a draw gets for its distance, size,
///        zoom and quality, the meshes that keep fewer levels, and shadows
///        cast by the level that is seen.

#include "DiligentGpuTestFixture.h"

#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"
#include "SagaEngine/Render/Materials/MeshLodGenerator.h"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;
namespace Quality = SagaEngine::Render::Quality;

namespace
{

/// A mesh with levels starting at 0, 10, 20 and 40 m.
[[nodiscard]] MeshGPU FourLevels()
{
    MeshGPU mesh{};
    mesh.lodCount = 4;
    const float distances[] = {0.0f, 10.0f, 20.0f, 40.0f};
    for (int level = 0; level < 4; ++level)
        mesh.lods[level].distance = distances[level];
    return mesh;
}

/// Standing 3 m above a ground in the XY plane, looking along +Y and down.
[[nodiscard]] Camera MakeGroundCamera()
{
    Camera camera{};
    camera.position = {0.0f, 0.0f, 3.0f};
    camera.view = Math::Mat4::LookAtRH(camera.position, {0.0f, 6.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
    camera.projection = Math::Mat4::PerspectiveRH_ZO(1.0472f, 4.0f / 3.0f, 0.1f, 200.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

/// A welded sphere of radius 0.5 with smooth normals: `around` segments
/// round and `down` from pole to pole.
[[nodiscard]] EngineRender::MeshAsset Sphere(std::uint32_t around, std::uint32_t down)
{
    constexpr float kPi = 3.14159265f;
    EngineRender::MeshAsset asset{};
    asset.debugName = "LodSphere";
    asset.lodCount = 1;
    auto& lod = asset.lods[0];
    const auto vertex = [](float x, float y, float z) {
        EngineRender::MeshVertex v{};
        v.position = {0.5f * x, 0.5f * y, 0.5f * z};
        v.normal = {x, y, z};
        v.tangent = {1.0f, 0.0f, 0.0f};
        v.handedness = 1.0f;
        return v;
    };
    lod.vertices.push_back(vertex(0.0f, 0.0f, 1.0f));
    for (std::uint32_t ring = 1; ring < down; ++ring)
    {
        const float theta = kPi * static_cast<float>(ring) / static_cast<float>(down);
        for (std::uint32_t step = 0; step < around; ++step)
        {
            const float phi = 2.0f * kPi * static_cast<float>(step) / static_cast<float>(around);
            lod.vertices.push_back(vertex(
                std::sin(theta) * std::cos(phi), std::sin(theta) * std::sin(phi), std::cos(theta)));
        }
    }
    lod.vertices.push_back(vertex(0.0f, 0.0f, -1.0f));
    const auto bottom = static_cast<std::uint32_t>(lod.vertices.size() - 1u);
    const auto at = [around](std::uint32_t ring, std::uint32_t step) {
        return 1u + (ring - 1u) * around + step % around;
    };
    for (std::uint32_t step = 0; step < around; ++step)
    {
        lod.indices.insert(lod.indices.end(), {0u, at(1, step), at(1, step + 1)});
        lod.indices.insert(lod.indices.end(), {bottom, at(down - 1, step + 1), at(down - 1, step)});
    }
    for (std::uint32_t ring = 1; ring + 1 < down; ++ring)
        for (std::uint32_t step = 0; step < around; ++step)
        {
            const auto a = at(ring, step);
            const auto b = at(ring, step + 1);
            const auto c = at(ring + 1, step);
            const auto d = at(ring + 1, step + 1);
            lod.indices.insert(lod.indices.end(), {a, c, d, a, d, b});
        }
    return asset;
}

/// The cube helper's mesh with a second level that is the box's lower half
/// and a third that is a single triangle, from `distance` and twice it.
[[nodiscard]] EngineRender::MeshAsset BoxWithLevels(float distance)
{
    auto asset = SagaTests::Render::BuildIndexedCubeMeshAsset("LodBox");
    auto half = asset.lods[0];
    for (auto& vertex : half.vertices)
        vertex.position.z = vertex.position.z > 0.0f ? 0.0f : vertex.position.z;
    half.screenDistanceThreshold = distance;
    auto triangle = asset.lods[0];
    triangle.indices.resize(3);
    triangle.screenDistanceThreshold = distance * 2.0f;
    asset.lods[1] = half;
    asset.lods[2] = triangle;
    asset.lodCount = 3;
    return asset;
}

} // namespace

// ─── Picking a level (pure math) ────────────────────────────────────

TEST(DiligentMeshLod, PicksTheCoarsestLevelWhoseDistanceIsReached)
{
    const auto mesh = FourLevels();
    const auto projection = MakeGroundCamera().projection;
    const auto identity = Math::Mat4::Identity();
    EXPECT_EQ(SelectMeshLod(mesh, identity, projection, 0.0f, 1.0f, 0u), 0u);
    EXPECT_EQ(SelectMeshLod(mesh, identity, projection, 9.9f, 1.0f, 0u), 0u);
    EXPECT_EQ(SelectMeshLod(mesh, identity, projection, 10.0f, 1.0f, 0u), 1u);
    EXPECT_EQ(SelectMeshLod(mesh, identity, projection, 25.0f, 1.0f, 0u), 2u);
    EXPECT_EQ(SelectMeshLod(mesh, identity, projection, 1000.0f, 1.0f, 0u), 3u);

    // The quality's scale and a model twice the size keep detail twice as
    // far; a level the caller asks for is the least it gets.
    EXPECT_EQ(SelectMeshLod(mesh, identity, projection, 15.0f, 2.0f, 0u), 0u);
    EXPECT_EQ(
        SelectMeshLod(mesh, Math::Mat4::FromScale({1.0f, 2.0f, 1.0f}), projection, 15.0f, 1.0f, 0u),
        0u);
    EXPECT_EQ(SelectMeshLod(mesh, identity, projection, 0.0f, 1.0f, 2u), 2u);
    EXPECT_EQ(SelectMeshLod(mesh, identity, projection, 0.0f, 1.0f, 9u), 3u);

    // A view zoomed in to 30 degrees sees a far draw as if it were closer.
    const auto zoomed = Math::Mat4::PerspectiveRH_ZO(0.5236f, 4.0f / 3.0f, 0.1f, 200.0f);
    EXPECT_EQ(SelectMeshLod(mesh, identity, zoomed, 15.0f, 1.0f, 0u), 0u);
    EXPECT_EQ(SelectMeshLod(mesh, identity, zoomed, 40.0f, 1.0f, 0u), 1u);

    // An orthographic view has no distance to judge by, and a mesh with one
    // level has nothing to pick.
    const auto ortho = Math::Mat4::OrthoRH_ZO(-10.0f, 10.0f, -10.0f, 10.0f, 0.1f, 100.0f);
    EXPECT_EQ(SelectMeshLod(mesh, identity, ortho, 1000.0f, 1.0f, 0u), 0u);
    MeshGPU single{};
    single.lodCount = 1;
    EXPECT_EQ(SelectMeshLod(single, identity, projection, 1000.0f, 1.0f, 3u), 0u);
}

// ─── Draws ──────────────────────────────────────────────────────────

class DiligentLodGPU : public DiligentGPU
{
protected:
    EngineRender::World::MeshId ground = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId groundMat = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId boxMat = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle groundTex = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle boxTex = EngineRender::TextureHandle::kInvalid;

    void SetUp() override
    {
        DiligentGPU::SetUp();
        if (!m_HasGPU)
            return;
        ground = m_Backend.CreateMesh(
            SagaTests::Render::BuildQuadMeshAsset(1.0f, 0.0f, "LodGround"));
        groundMat = CreateSolidMaterial(570u,
                                        {220u, 220u, 220u, 255u},
                                        &groundTex,
                                        EngineRender::OpaqueShadingModel::LitDiffuse);
        boxMat = CreateSolidMaterial(
            571u, {200u, 40u, 40u, 255u}, &boxTex, EngineRender::OpaqueShadingModel::LitDiffuse);
        UseQuality(Quality::RenderQualityPreset::High, 1.0f);
    }

    void TearDown() override
    {
        if (m_HasGPU)
        {
            m_Backend.DestroyMaterial(groundMat);
            m_Backend.DestroyMaterial(boxMat);
            m_Backend.DestroyTexture(groundTex);
            m_Backend.DestroyTexture(boxTex);
            m_Backend.DestroyMesh(ground);
        }
        DiligentGPU::TearDown();
    }

    void UseQuality(Quality::RenderQualityPreset preset, float lodScale)
    {
        auto quality = Quality::MakeRenderQualitySettings(preset);
        quality.shadows.maxDistance = 45.0f;
        quality.geometry.lodDistanceScale = lodScale;
        m_Backend.SetQualitySettings(quality);
    }

    /// The ground under a sun from the left and above: a block of height h
    /// casts a shadow h metres long towards +X.
    [[nodiscard]] RenderView MakeView() const
    {
        RenderView view{};
        auto& light = view.lighting;
        light.directionalEnabled = light.shadowsEnabled = true;
        light.directional.direction = {0.7f, 0.0f, -0.7f};
        light.directional.intensity = 1.0f;
        light.ambient.intensity = 0.2f;
        DrawItem receiver{};
        receiver.mesh = ground;
        receiver.material = groundMat;
        // 80 m wide and 90 m deep, from 5 m behind the camera.
        receiver.model = Math::Mat4::FromTranslation({0.0f, 40.0f, 0.0f}) *
                         Math::Mat4::FromScale({40.0f, 45.0f, 1.0f});
        view.drawItems.push_back(receiver);
        return view;
    }

    [[nodiscard]] float LuminanceAt(const Camera& camera,
                                    const RenderFrameCapture& capture,
                                    Math::Vec3 world) const
    {
        const auto clip = camera.viewProj.TransformPointHomogeneous(world);
        const float u = (clip[0] / clip[3] * 0.5f + 0.5f) * static_cast<float>(capture.width);
        const float v = (0.5f - clip[1] / clip[3] * 0.5f) * static_cast<float>(capture.height);
        const auto x = static_cast<std::uint32_t>(
            std::clamp(u, 0.0f, static_cast<float>(capture.width - 1u)));
        const auto y = static_cast<std::uint32_t>(
            std::clamp(v, 0.0f, static_cast<float>(capture.height - 1u)));
        return SagaTests::Render::Luminance(SagaTests::Render::PixelAt(capture, x, y));
    }
};

TEST_F(DiligentLodGPU, ADrawFurtherOutUsesItsCoarserLevels)
{
    const auto box = m_Backend.CreateMesh(BoxWithLevels(10.0f));
    ASSERT_NE(box, EngineRender::World::MeshId::kInvalid);
    const auto camera = MakeGroundCamera();
    const auto drawAt = [&](float y) {
        auto view = MakeView();
        DrawItem item{};
        item.mesh = box;
        item.material = boxMat;
        item.model = Math::Mat4::FromTranslation({0.0f, y, 0.5f});
        view.drawItems.push_back(item);
        (void)RenderAndCapture(camera, view);
        return m_Backend.LastFrameDiagnostics();
    };
    struct Case
    {
        float y;
        std::uint32_t level;
        std::uint32_t lastIndices;
    };
    for (const Case c : {Case{6.0f, 0u, 36u}, Case{15.0f, 1u, 36u}, Case{30.0f, 2u, 3u}})
    {
        SCOPED_TRACE(c.y);
        const auto diag = drawAt(c.y);
        // The ground is the first draw and always its only level.
        EXPECT_EQ(diag.mainPassDrawsByLod[0], c.level == 0u ? 2u : 1u);
        if (c.level > 0u)
            EXPECT_EQ(diag.mainPassDrawsByLod[c.level], 1u);
        EXPECT_EQ(diag.lastIndexedIndexCount, c.lastIndices);
    }

    // Low pulls the levels in, Ultra pushes them out.
    UseQuality(Quality::RenderQualityPreset::Low, 0.5f);
    EXPECT_EQ(drawAt(8.0f).mainPassDrawsByLod[1], 1u);
    UseQuality(Quality::RenderQualityPreset::Ultra, 1.5f);
    EXPECT_EQ(drawAt(12.0f).mainPassDrawsByLod[0], 2u);
    m_Backend.DestroyMesh(box);
}

TEST_F(DiligentLodGPU, LevelsThatDoNotStartFurtherOutAreDropped)
{
    // The second level starts where the first does, so the mesh keeps one.
    auto asset = BoxWithLevels(10.0f);
    asset.lods[1].screenDistanceThreshold = 0.0f;
    const auto box = m_Backend.CreateMesh(asset);
    ASSERT_NE(box, EngineRender::World::MeshId::kInvalid);
    auto view = MakeView();
    DrawItem item{};
    item.mesh = box;
    item.material = boxMat;
    item.model = Math::Mat4::FromTranslation({0.0f, 30.0f, 0.5f});
    view.drawItems.push_back(item);
    (void)RenderAndCapture(MakeGroundCamera(), view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.mainPassDrawsByLod[0], 2u);
    EXPECT_EQ(diag.lastIndexedIndexCount, 36u);
    m_Backend.DestroyMesh(box);
}

TEST_F(DiligentLodGPU, TheShadowIsCastByTheLevelThatIsSeen)
{
    // A post 4 m tall whose second level is 2 m tall, 20 m out: the near
    // part of the shadow belongs to both, the far part only to the tall one.
    // At four times the box's size, 20 m judges as 5 m: past the second
    // level's 3 m, short of the third's 6 m.
    const auto box = m_Backend.CreateMesh(BoxWithLevels(3.0f));
    ASSERT_NE(box, EngineRender::World::MeshId::kInvalid);
    const auto camera = MakeGroundCamera();
    auto view = MakeView();
    DrawItem post{};
    post.mesh = box;
    post.material = boxMat;
    post.model = Math::Mat4::FromTranslation({-2.0f, 20.0f, 2.0f}) *
                 Math::Mat4::FromScale({0.4f, 4.0f, 4.0f});
    view.drawItems.push_back(post);

    // With the levels pushed out of reach the tall post is drawn.
    UseQuality(Quality::RenderQualityPreset::High, 4.0f);
    const auto tall = RenderAndCapture(camera, view);
    ASSERT_EQ(m_Backend.LastFrameDiagnostics().mainPassDrawsByLod[0], 2u);
    UseQuality(Quality::RenderQualityPreset::High, 1.0f);
    const auto low = RenderAndCapture(camera, view);
    ASSERT_EQ(m_Backend.LastFrameDiagnostics().mainPassDrawsByLod[1], 1u);

    const Math::Vec3 open{4.0f, 20.0f, 0.0f};
    const Math::Vec3 near{-0.8f, 20.0f, 0.0f};
    const Math::Vec3 far{0.9f, 20.0f, 0.0f};
    const float lit = LuminanceAt(camera, tall, open);
    EXPECT_GT(lit, 100.0f);
    EXPECT_LT(LuminanceAt(camera, tall, near), lit * 0.6f);
    EXPECT_LT(LuminanceAt(camera, low, near), lit * 0.6f);
    EXPECT_LT(LuminanceAt(camera, tall, far), lit * 0.6f);
    EXPECT_GT(LuminanceAt(camera, low, far), lit * 0.85f);
    m_Backend.DestroyMesh(box);
}

TEST_F(DiligentLodGPU, AGeneratedLevelLooksTheSameWhereItStarts)
{
    // A smooth sphere with 4,000 triangles, given its levels by the
    // generator, drawn just past where its second level starts.
    auto asset = Sphere(64, 32);
    ASSERT_GE(EngineRender::GenerateMeshLods(asset), 2u);
    const float start = asset.lods[1].screenDistanceThreshold;
    const auto sphere = m_Backend.CreateMesh(asset);
    ASSERT_NE(sphere, EngineRender::World::MeshId::kInvalid);

    const auto camera = MakeGroundCamera();
    auto view = MakeView();
    DrawItem item{};
    item.mesh = sphere;
    item.material = boxMat;
    const float y = start * 1.05f;
    item.model = Math::Mat4::FromTranslation({0.0f, y, 0.5f});
    view.drawItems.push_back(item);

    UseQuality(Quality::RenderQualityPreset::High, 4.0f);
    const auto finest = RenderAndCapture(camera, view);
    ASSERT_EQ(m_Backend.LastFrameDiagnostics().mainPassDrawsByLod[0], 2u);
    UseQuality(Quality::RenderQualityPreset::High, 1.0f);
    const auto coarser = RenderAndCapture(camera, view);
    ASSERT_EQ(m_Backend.LastFrameDiagnostics().mainPassDrawsByLod[1], 1u);

    // The coarsest level drawn this close, in place of the second.
    auto forced = view;
    forced.drawItems.back().lod = static_cast<std::uint8_t>(asset.lodCount - 1u);
    const auto coarsest = RenderAndCapture(camera, forced);
    ASSERT_EQ(m_Backend.LastFrameDiagnostics().mainPassDrawsByLod[asset.lodCount - 1u], 1u);

    const auto changedPixels = [&](const RenderFrameCapture& other, std::uint32_t& covered) {
        std::uint32_t changed = 0;
        covered = 0;
        for (std::uint32_t py = 0; py < finest.height; ++py)
            for (std::uint32_t px = 0; px < finest.width; ++px)
            {
                const auto a = SagaTests::Render::PixelAt(finest, px, py);
                const auto b = SagaTests::Render::PixelAt(other, px, py);
                if (SagaTests::Render::IsDominantRed(a))
                    ++covered;
                if (std::abs(SagaTests::Render::Luminance(a) - SagaTests::Render::Luminance(b)) >
                    24.0f)
                    ++changed;
            }
        return changed;
    };
    // Where the level starts, the change covers about a pixel of a 1080
    // pixel view, so under one in a hundred of the sphere's pixels move
    // here; the coarsest level, drawn as close, moves many more.
    std::uint32_t covered = 0;
    const auto second = changedPixels(coarser, covered);
    ASSERT_GT(covered, 100u);
    EXPECT_LE(second, covered / 100u) << covered << " sphere pixels";
    EXPECT_GT(changedPixels(coarsest, covered), 4u * second + covered / 100u);
    m_Backend.DestroyMesh(sphere);
}
