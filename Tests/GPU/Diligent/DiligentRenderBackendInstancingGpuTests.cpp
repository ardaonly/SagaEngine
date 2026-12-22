// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendInstancingGpuTests.cpp
/// @brief Draws of the same level of the same mesh share one draw call: the
///        camera's passes take the ones next to each other with the same
///        material and tint, the shadow maps take every caster of a mesh,
///        and the frame stays exactly as it was drawn one call at a time.

#include "DiligentGpuTestFixture.h"

#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"

#include <array>
#include <cstdint>
#include <vector>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;
namespace Quality = SagaEngine::Render::Quality;

namespace
{

/// Standing 4 m above a ground in the XY plane, looking along +Y and down.
[[nodiscard]] Camera MakeGroundCamera()
{
    Camera camera{};
    camera.position = {0.0f, -2.0f, 4.0f};
    camera.view = Math::Mat4::LookAtRH(camera.position, {0.0f, 9.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
    camera.projection = Math::Mat4::PerspectiveRH_ZO(1.0472f, 4.0f / 3.0f, 0.1f, 200.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

[[nodiscard]] bool SamePixels(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    return a.width == b.width && a.height == b.height && !a.pixels.empty() && a.pixels == b.pixels;
}

[[nodiscard]] DrawItem MakeItem(const Math::Vec3& at)
{
    DrawItem item{};
    item.model = Math::Mat4::FromTranslation(at);
    return item;
}

} // namespace

// ─── Which draws go together (no GPU) ───────────────────────────────

TEST(DiligentInstancing, ABatchTakesTheSameMeshMaterialAndTintNextToEachOther)
{
    MeshGPU box{};
    box.lodCount = 2u;
    MeshGPU ball{};
    ball.lodCount = 1u;
    MaterialGPU red{};
    MaterialGPU blue{};

    std::vector<DrawItem> items;
    for (int i = 0; i < 8; ++i)
        items.push_back(MakeItem({static_cast<float>(i), 0.0f, 0.0f}));
    items[5].tint[1] = 0.5f;

    std::vector<DrawRecord> records(items.size());
    for (std::size_t i = 0; i < records.size(); ++i)
    {
        records[i].item = &items[i];
        records[i].mesh = &box;
        records[i].material = &red;
    }
    // 0 1 2 | 3 (ball) | 4 (blue) | 5 (tint) | 6 (coarser level) | 7
    records[3].mesh = &ball;
    records[4].material = &blue;
    records[6].lod = 1u;

    EXPECT_EQ(SceneBatchLength(records, 0u, true), 3u);
    EXPECT_EQ(SceneBatchLength(records, 1u, true), 2u);
    for (std::size_t i = 3; i < records.size(); ++i)
        EXPECT_EQ(SceneBatchLength(records, i, true), 1u) << i;
    EXPECT_EQ(SceneBatchLength(records, 0u, false), 1u);

    // A skinned draw goes alone, and nothing joins it.
    records[1].skinned = true;
    EXPECT_EQ(SceneBatchLength(records, 0u, true), 1u);
    EXPECT_EQ(SceneBatchLength(records, 1u, true), 1u);
    EXPECT_EQ(SceneBatchLength(records, 2u, true), 1u);
}

TEST(DiligentInstancing, ABatchTakesAtMostWhatOneCallHolds)
{
    MeshGPU box{};
    box.lodCount = 1u;
    MaterialGPU red{};
    std::vector<DrawItem> items(kSceneInstancesPerDraw * 2u + 3u);
    std::vector<DrawRecord> records(items.size());
    for (std::size_t i = 0; i < records.size(); ++i)
    {
        records[i].item = &items[i];
        records[i].mesh = &box;
        records[i].material = &red;
    }
    std::vector<std::size_t> lengths;
    for (std::size_t first = 0; first < records.size();)
    {
        lengths.push_back(SceneBatchLength(records, first, true));
        first += lengths.back();
    }
    EXPECT_EQ(lengths,
              (std::vector<std::size_t>{kSceneInstancesPerDraw, kSceneInstancesPerDraw, 3u}));
}

// ─── Draws ──────────────────────────────────────────────────────────

class DiligentInstancingGPU : public DiligentGPU
{
protected:
    EngineRender::World::MeshId ground = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MeshId cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId groundMat = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId redMat = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId blueMat = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle groundTex = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle redTex = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle blueTex = EngineRender::TextureHandle::kInvalid;

    void SetUp() override
    {
        DiligentGPU::SetUp();
        if (!m_HasGPU)
            return;
        ground = m_Backend.CreateMesh(
            SagaTests::Render::BuildQuadMeshAsset(1.0f, 0.0f, "InstancingGround"));
        cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset("InstancingBox"));
        groundMat = CreateSolidMaterial(580u,
                                        {220u, 220u, 220u, 255u},
                                        &groundTex,
                                        EngineRender::OpaqueShadingModel::LitDiffuse);
        redMat = CreateSolidMaterial(
            581u, {200u, 40u, 40u, 255u}, &redTex, EngineRender::OpaqueShadingModel::LitDiffuse);
        blueMat = CreateSolidMaterial(
            582u, {40u, 60u, 200u, 255u}, &blueTex, EngineRender::OpaqueShadingModel::LitDiffuse);
    }

    void TearDown() override
    {
        if (m_HasGPU)
        {
            for (const auto material : {groundMat, redMat, blueMat})
                m_Backend.DestroyMaterial(material);
            for (const auto texture : {groundTex, redTex, blueTex})
                m_Backend.DestroyTexture(texture);
            m_Backend.DestroyMesh(ground);
            m_Backend.DestroyMesh(cube);
        }
        DiligentGPU::TearDown();
    }

    void UseQuality(bool instancing, Quality::AntiAliasingMode antiAliasing)
    {
        auto quality = Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::High);
        quality.shadows.maxDistance = 45.0f;
        quality.antiAliasing.mode = antiAliasing;
        quality.geometry.instancing = instancing;
        m_Backend.SetQualitySettings(quality);
    }

    /// The ground under a sun from the left and above, with a point light
    /// that casts shadows among the blocks. Tone mapped, so the depth
    /// prepass runs for ambient occlusion.
    [[nodiscard]] RenderView MakeView() const
    {
        RenderView view{};
        view.environment.post.toneMapper = ToneMapper::Aces;
        view.lighting.directionalEnabled = true;
        view.lighting.shadowsEnabled = true;
        view.lighting.directional.direction = {0.6f, 0.3f, -0.74f};
        view.lighting.directional.intensity = 1.0f;
        view.lighting.ambient.intensity = 0.2f;
        LocalLightData light{};
        light.position = {0.5f, 9.0f, 2.5f};
        light.range = 9.0f;
        light.intensity = 6.0f;
        light.castsShadows = true;
        view.lighting.localLights.push_back(light);

        DrawItem receiver{};
        receiver.mesh = ground;
        receiver.material = groundMat;
        receiver.model = Math::Mat4::FromTranslation({0.0f, 30.0f, 0.0f}) *
                         Math::Mat4::FromScale({40.0f, 40.0f, 1.0f});
        view.drawItems.push_back(receiver);
        return view;
    }

    /// A block standing on the ground with its base centred at (x, y).
    void AddBlock(RenderView& view,
                  float x,
                  float y,
                  EngineRender::World::MaterialId material,
                  std::uint64_t entity = 0u) const
    {
        DrawItem block{};
        block.entity = static_cast<EngineRender::World::RenderEntityId>(entity);
        block.mesh = cube;
        block.material = material;
        block.model = Math::Mat4::FromTranslation({x, y, 0.4f}) *
                      Math::Mat4::FromScale({0.8f, 0.8f, 0.8f});
        view.drawItems.push_back(block);
    }

    /// A grid of `across` by `deep` blocks ahead of the camera.
    void AddGrid(RenderView& view,
                 int across,
                 int deep,
                 EngineRender::World::MaterialId material,
                 std::uint64_t firstEntity = 0u,
                 float shift = 0.0f) const
    {
        for (int row = 0; row < deep; ++row)
        {
            for (int column = 0; column < across; ++column)
            {
                const auto entity = firstEntity
                                        ? firstEntity +
                                              static_cast<std::uint64_t>(row * across + column)
                                        : 0u;
                AddBlock(view,
                         -3.0f +
                             6.0f * static_cast<float>(column) /
                                 static_cast<float>(across > 1 ? across - 1 : 1) +
                             shift,
                         5.0f + 1.6f * static_cast<float>(row),
                         material,
                         entity);
            }
        }
    }

    struct Frame
    {
        RenderFrameCapture capture;
        RenderFrameDiagnostics diag;
    };

    [[nodiscard]] Frame Draw(const Camera& camera, RenderView view, bool cut = true)
    {
        view.cameraCut = cut;
        Frame frame;
        frame.capture = RenderAndCapture(camera, view);
        frame.diag = m_Backend.LastFrameDiagnostics();
        return frame;
    }
};

TEST_F(DiligentInstancingGPU, AGridOfOneBlockIsDrawnInOneCallAndLooksTheSame)
{
    const auto camera = MakeGroundCamera();
    auto view = MakeView();
    AddGrid(view, 4, 3, redMat);

    UseQuality(false, Quality::AntiAliasingMode::Smaa);
    const auto single = Draw(camera, view);
    UseQuality(true, Quality::AntiAliasingMode::Smaa);
    const auto batched = Draw(camera, view);

    EXPECT_EQ(single.diag.instancedDrawCalls, 0u);
    EXPECT_EQ(single.diag.mainPassDrawCalls, 13u);
    EXPECT_EQ(single.diag.depthPrepassDrawCalls, 13u);
    // The ground and one call for the twelve blocks, in every pass.
    EXPECT_EQ(batched.diag.mainPassDrawCalls, 2u);
    EXPECT_EQ(batched.diag.depthPrepassDrawCalls, 2u);
    EXPECT_EQ(batched.diag.submittedDrawItems, 13u);
    EXPECT_EQ(batched.diag.mainPassDrawsByLod[0], 13u);
    EXPECT_GT(single.diag.shadowPassDrawCalls, batched.diag.shadowPassDrawCalls);
    EXPECT_GT(single.diag.localShadowDrawCalls, 0u);
    EXPECT_GT(single.diag.localShadowDrawCalls, batched.diag.localShadowDrawCalls);
    EXPECT_GE(batched.diag.instancedDrawCalls, 2u);
    EXPECT_GE(batched.diag.instancedDrawItems, 24u);
    EXPECT_TRUE(SamePixels(single.capture, batched.capture));
}

TEST_F(DiligentInstancingGPU, MoreBlocksThanOneCallHoldsTakeSeveralCalls)
{
    const auto camera = MakeGroundCamera();
    auto view = MakeView();
    AddGrid(view, 10, 10, redMat);

    UseQuality(false, Quality::AntiAliasingMode::Smaa);
    const auto single = Draw(camera, view);
    UseQuality(true, Quality::AntiAliasingMode::Smaa);
    const auto batched = Draw(camera, view);

    const auto drawn = single.diag.mainPassDrawCalls - 1u;
    ASSERT_GT(drawn, kSceneInstancesPerDraw);
    const auto calls = (drawn + kSceneInstancesPerDraw - 1u) / kSceneInstancesPerDraw;
    EXPECT_EQ(batched.diag.mainPassDrawCalls, 1u + calls);
    EXPECT_TRUE(SamePixels(single.capture, batched.capture));
}

TEST_F(DiligentInstancingGPU, TheCameraKeepsTheOrderButTheShadowsDoNot)
{
    // Red and blue blocks taking turns: the camera's passes draw them one by
    // one in that order, the shadow maps draw all of them in two calls.
    const auto camera = MakeGroundCamera();
    auto view = MakeView();
    for (int i = 0; i < 8; ++i)
        AddBlock(view, -3.5f + static_cast<float>(i), 6.0f, i % 2 ? blueMat : redMat);
    // A tint of its own keeps a block out of its neighbours' batch.
    AddBlock(view, -2.0f, 9.0f, redMat);
    AddBlock(view, 0.0f, 9.0f, redMat);
    view.drawItems.back().tint[2] = 0.3f;

    UseQuality(false, Quality::AntiAliasingMode::Smaa);
    const auto single = Draw(camera, view);
    UseQuality(true, Quality::AntiAliasingMode::Smaa);
    const auto batched = Draw(camera, view);

    EXPECT_EQ(batched.diag.mainPassDrawCalls, single.diag.mainPassDrawCalls);
    EXPECT_EQ(batched.diag.depthPrepassDrawCalls, single.diag.depthPrepassDrawCalls);
    EXPECT_LT(batched.diag.shadowPassDrawCalls, single.diag.shadowPassDrawCalls);
    EXPECT_TRUE(SamePixels(single.capture, batched.capture));
}

TEST_F(DiligentInstancingGPU, MovingBlocksBlendTheSameUnderTemporalAntiAliasing)
{
    // Each block's motion comes from where its own entity was the frame
    // before, batched or not.
    const auto camera = MakeGroundCamera();
    std::array<RenderFrameCapture, 2> moved;
    std::array<RenderFrameDiagnostics, 2> diag;
    for (const bool instancing : {false, true})
    {
        SCOPED_TRACE(instancing);
        UseQuality(instancing, Quality::AntiAliasingMode::Taa);
        const std::uint64_t firstEntity = instancing ? 200u : 100u;
        auto still = MakeView();
        AddGrid(still, 4, 3, redMat, firstEntity);
        (void)Draw(camera, still, true);
        auto next = MakeView();
        AddGrid(next, 4, 3, redMat, firstEntity, 0.25f);
        const auto frame = Draw(camera, next, false);
        moved[instancing ? 1u : 0u] = frame.capture;
        diag[instancing ? 1u : 0u] = frame.diag;
    }
    EXPECT_EQ(diag[0].mainPassDrawCalls, 13u);
    EXPECT_EQ(diag[1].mainPassDrawCalls, 2u);
    EXPECT_TRUE(SamePixels(moved[0], moved[1]));
}

TEST_F(DiligentInstancingGPU, CutOutBlocksKeepTheirHolesInEveryPass)
{
    // Alpha-tested blocks drop the same texels batched as one by one: in the
    // depth prepass, in the opaque pass and in both shadow maps.
    const auto pixels = SagaTests::Render::CheckerTexturePixels({40u, 200u, 90u, 255u},
                                                                {0u, 0u, 0u, 0u});
    const auto texture = m_Backend.CreateTexture(2u, 2u, pixels.data());
    auto runtime = SagaTests::Render::MakeMaterial(583u,
                                                   texture,
                                                   EngineRender::MaterialCullMode::None,
                                                   EngineRender::OpaqueShadingModel::LitDiffuse);
    runtime.renderQueue = EngineRender::MaterialRenderQueue::AlphaTest;
    const auto cutOut = m_Backend.CreateMaterial(runtime);

    const auto camera = MakeGroundCamera();
    auto view = MakeView();
    AddGrid(view, 4, 3, cutOut);
    // Half the blocks' alpha falls under the cutoff through their tint,
    // which reaches the shadow maps' batches too.
    for (std::size_t i = 1; i < view.drawItems.size(); i += 2)
        view.drawItems[i].tint[3] = 0.4f;
    UseQuality(false, Quality::AntiAliasingMode::Smaa);
    const auto single = Draw(camera, view);
    UseQuality(true, Quality::AntiAliasingMode::Smaa);
    const auto batched = Draw(camera, view);

    EXPECT_EQ(single.diag.depthPrepassDrawCalls, 13u);
    EXPECT_LT(batched.diag.shadowPassDrawCalls, single.diag.shadowPassDrawCalls);
    EXPECT_LT(batched.diag.localShadowDrawCalls, single.diag.localShadowDrawCalls);
    EXPECT_TRUE(SamePixels(single.capture, batched.capture));

    m_Backend.DestroyMaterial(cutOut);
    m_Backend.DestroyTexture(texture);
}
