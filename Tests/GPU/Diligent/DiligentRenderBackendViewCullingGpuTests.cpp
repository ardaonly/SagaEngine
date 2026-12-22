// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendViewCullingGpuTests.cpp
/// @brief The camera's passes draw only what the camera can see: draws
///        outside its view are left out without changing the frame, a
///        caster outside it still shades what is in it, and a skinned draw
///        is kept wherever its bind pose stands.

#include "DiligentGpuTestFixture.h"

#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;

namespace
{

/// Standing 3 m above a ground in the XY plane, looking along +Y and down,
/// so the ground runs from 2 m ahead out past 45 m, about 4.6 m to each
/// side at 6 m ahead.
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

[[nodiscard]] float LuminanceAt(const Camera& camera,
                                const RenderFrameCapture& capture,
                                Math::Vec3 world)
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

[[nodiscard]] bool SamePixels(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
}

} // namespace

// ─── The view test (pure math) ──────────────────────────────────────

TEST(DiligentViewCulling, BoundsTouchTheViewUntilWhollyOutside)
{
    const auto camera = MakeGroundCamera();
    const EngineRender::MeshAabb unit{{0.0f, 0.0f, 0.0f}, {0.5f, 0.5f, 0.5f}};
    const auto at = [](float x, float y, float z) {
        return Math::Mat4::FromTranslation({x, y, z});
    };

    EXPECT_TRUE(BoundsTouchView(unit, at(0.0f, 10.0f, 0.5f), camera.viewProj, true));
    // Behind the camera, far to the side and past the far plane.
    EXPECT_FALSE(BoundsTouchView(unit, at(0.0f, -10.0f, 0.5f), camera.viewProj, true));
    EXPECT_FALSE(BoundsTouchView(unit, at(-60.0f, 10.0f, 0.5f), camera.viewProj, true));
    EXPECT_FALSE(BoundsTouchView(unit, at(0.0f, 300.0f, 0.5f), camera.viewProj, true));
    // Without the depth planes only the sides count.
    EXPECT_TRUE(BoundsTouchView(unit, at(0.0f, 300.0f, 0.5f), camera.viewProj, false));

    // A bar whose end only just crosses the left edge stays; moved a little
    // further it goes, unless the margin reaches it.
    const EngineRender::MeshAabb bar{{0.0f, 0.0f, 0.0f}, {0.5f, 0.0f, 0.0f}};
    const auto clipX = [&](float x) {
        const auto clip = camera.viewProj.TransformPointHomogeneous({x, 10.0f, 0.0f});
        return clip[0] / clip[3];
    };
    float edge = 0.0f;
    for (float x = 0.0f; x > -30.0f; x -= 0.001f)
    {
        if (clipX(x) < -1.0f)
        {
            edge = x;
            break;
        }
    }
    ASSERT_LT(edge, 0.0f);
    EXPECT_TRUE(BoundsTouchView(bar, at(edge - 0.45f, 10.0f, 0.0f), camera.viewProj, true));
    EXPECT_FALSE(BoundsTouchView(bar, at(edge - 0.55f, 10.0f, 0.0f), camera.viewProj, true));
    EXPECT_TRUE(BoundsTouchView(bar, at(edge - 0.55f, 10.0f, 0.0f), camera.viewProj, true, 0.05f));
}

// ─── Draws ──────────────────────────────────────────────────────────

class DiligentViewCullingGPU : public DiligentGPU
{
protected:
    EngineRender::World::MeshId ground = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MeshId cube = EngineRender::World::MeshId::kInvalid;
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
            SagaTests::Render::BuildQuadMeshAsset(1.0f, 0.0f, "CullGround"));
        cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset("CullBox"));
        groundMat = CreateSolidMaterial(560u,
                                        {220u, 220u, 220u, 255u},
                                        &groundTex,
                                        EngineRender::OpaqueShadingModel::LitDiffuse);
        boxMat = CreateSolidMaterial(
            561u, {200u, 40u, 40u, 255u}, &boxTex, EngineRender::OpaqueShadingModel::LitDiffuse);
        auto quality = SagaEngine::Render::Quality::MakeRenderQualitySettings(
            SagaEngine::Render::Quality::RenderQualityPreset::High);
        quality.shadows.maxDistance = 45.0f;
        // One frame stands alone, so two frames can be compared byte for
        // byte.
        quality.antiAliasing.mode = SagaEngine::Render::Quality::AntiAliasingMode::Smaa;
        m_Backend.SetQualitySettings(quality);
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
            m_Backend.DestroyMesh(cube);
        }
        DiligentGPU::TearDown();
    }

    /// The ground under a sun from the left and above: shadows fall
    /// towards +X, a block of height h casting one h metres long.
    [[nodiscard]] RenderView MakeView(bool toneMapped) const
    {
        RenderView view{};
        view.lighting.directionalEnabled = true;
        view.lighting.shadowsEnabled = true;
        view.lighting.directional.direction = {0.7f, 0.0f, -0.7f};
        view.lighting.directional.intensity = 1.0f;
        view.lighting.ambient.intensity = 0.2f;
        if (toneMapped)
            view.environment.post.toneMapper = ToneMapper::Aces;

        DrawItem receiver{};
        receiver.mesh = ground;
        receiver.material = groundMat;
        receiver.model = Math::Mat4::FromTranslation({0.0f, 40.0f, 0.0f}) *
                         Math::Mat4::FromScale({40.0f, 45.0f, 1.0f});
        view.drawItems.push_back(receiver);
        return view;
    }

    /// A block standing on the ground with its base centred at (x, y).
    void AddBlock(RenderView& view, float x, float y, Math::Vec3 size) const
    {
        DrawItem block{};
        block.mesh = cube;
        block.material = boxMat;
        block.model = Math::Mat4::FromTranslation({x, y, size.z * 0.5f}) *
                      Math::Mat4::FromScale(size);
        view.drawItems.push_back(block);
    }
};

TEST_F(DiligentViewCullingGPU, DrawsOutOfViewLeaveTheFrameAsItWas)
{
    const auto camera = MakeGroundCamera();
    for (const bool toneMapped : {false, true})
    {
        SCOPED_TRACE(toneMapped);
        auto view = MakeView(toneMapped);
        AddBlock(view, 1.0f, 10.0f, {1.0f, 1.0f, 1.0f});
        view.cameraCut = true;
        const auto before = RenderAndCapture(camera, view);
        const auto beforeDiag = m_Backend.LastFrameDiagnostics();
        EXPECT_EQ(beforeDiag.viewCulledDrawItems, 0u);

        // Behind the camera, well beside the view and past its far plane.
        AddBlock(view, 0.0f, -10.0f, {1.0f, 1.0f, 1.0f});
        AddBlock(view, -60.0f, 10.0f, {1.0f, 1.0f, 1.0f});
        AddBlock(view, 0.0f, 300.0f, {1.0f, 1.0f, 1.0f});
        const auto after = RenderAndCapture(camera, view);
        const auto afterDiag = m_Backend.LastFrameDiagnostics();
        EXPECT_EQ(afterDiag.viewCulledDrawItems, 3u);
        EXPECT_EQ(afterDiag.mainPassDrawCalls, beforeDiag.mainPassDrawCalls);
        EXPECT_EQ(afterDiag.depthPrepassDrawCalls, beforeDiag.depthPrepassDrawCalls);
        EXPECT_TRUE(SamePixels(before, after));
    }
}

TEST_F(DiligentViewCullingGPU, ACasterOutOfViewStillShadesTheGroundInView)
{
    const auto camera = MakeGroundCamera();
    auto view = MakeView(false);
    const auto lit = RenderAndCapture(camera, view);

    // A tower 16 m tall, 12 m to the left: out of view, its shadow reaches
    // x = 4 across the ground ahead.
    AddBlock(view, -12.0f, 8.0f, {0.4f, 4.0f, 16.0f});
    const auto shaded = RenderAndCapture(camera, view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.viewCulledDrawItems, 1u);
    EXPECT_GT(diag.shadowPassDrawCalls, 0u);

    const float open = LuminanceAt(camera, lit, {0.0f, 8.0f, 0.0f});
    const float shadowed = LuminanceAt(camera, shaded, {0.0f, 8.0f, 0.0f});
    EXPECT_GT(open, 100.0f);
    EXPECT_LT(shadowed, open * 0.6f);
    // Past the end of its shadow the ground keeps its light.
    EXPECT_NEAR(LuminanceAt(camera, shaded, {6.0f, 8.0f, 0.0f}),
                LuminanceAt(camera, lit, {6.0f, 8.0f, 0.0f}),
                3.0f);
}

TEST_F(DiligentViewCullingGPU, ASkinnedDrawIsKeptWhereverItsBindPoseStands)
{
    // The bind pose sits under the camera, out of view; its bone carries it
    // 8 m ahead, into view.
    auto asset = SagaTests::Render::BuildQuadMeshAsset(1.0f, 0.0f, "CullSkinnedQuad");
    for (auto& vertex : asset.lods[0].vertices)
        vertex.boneWeights[0] = 1.0f;
    const auto skinned = m_Backend.CreateMesh(asset);
    ASSERT_NE(skinned, EngineRender::World::MeshId::kInvalid);

    const auto camera = MakeGroundCamera();
    auto view = MakeView(false);
    const auto bare = RenderAndCapture(camera, view);

    const auto bone = Math::Mat4::FromTranslation({0.0f, 8.0f, 0.05f});
    std::array<float, 16> palette{};
    std::copy(bone.Data(), bone.Data() + 16, palette.begin());
    DrawItem item{};
    item.mesh = skinned;
    item.material = boxMat;
    item.boneMatrices = palette.data();
    item.boneCount = 1u;
    view.drawItems.push_back(item);
    const auto drawn = RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().viewCulledDrawItems, 0u);

    const auto clip = camera.viewProj.TransformPointHomogeneous({0.0f, 8.0f, 0.05f});
    const auto px = static_cast<std::uint32_t>((clip[0] / clip[3] * 0.5f + 0.5f) * drawn.width);
    const auto py = static_cast<std::uint32_t>((0.5f - clip[1] / clip[3] * 0.5f) * drawn.height);
    EXPECT_TRUE(SagaTests::Render::IsDominantRed(SagaTests::Render::PixelAt(drawn, px, py)));
    EXPECT_FALSE(SagaTests::Render::IsDominantRed(SagaTests::Render::PixelAt(bare, px, py)));
    m_Backend.DestroyMesh(skinned);
}
