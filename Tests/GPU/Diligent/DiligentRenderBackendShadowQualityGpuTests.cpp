// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendShadowQualityGpuTests.cpp
/// @brief Directional shadow quality: texel-based bias, contact with the
///        caster, thin casters, filtered edges and clean flat receivers.

#include "DiligentGpuTestFixture.h"

#include "SagaEngine/Render/Backend/Diligent/DiligentShadowFrustum.h"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;

namespace
{

struct PixelPos
{
    std::uint32_t x = 0;
    std::uint32_t y = 0;
};

/// Screen pixel of a world point, using the camera's own matrices.
[[nodiscard]] PixelPos ProjectToPixel(const Camera& camera,
                                      const RenderFrameCapture& capture,
                                      Math::Vec3 world)
{
    const float* m = camera.viewProj.Data();
    const float cx = m[0] * world.x + m[4] * world.y + m[8] * world.z + m[12];
    const float cy = m[1] * world.x + m[5] * world.y + m[9] * world.z + m[13];
    const float cw = m[3] * world.x + m[7] * world.y + m[11] * world.z + m[15];
    const float u = (cx / cw * 0.5f + 0.5f) * static_cast<float>(capture.width);
    const float v = (0.5f - cy / cw * 0.5f) * static_cast<float>(capture.height);
    PixelPos p{};
    p.x = static_cast<std::uint32_t>(std::clamp(u, 0.0f, static_cast<float>(capture.width - 1u)));
    p.y = static_cast<std::uint32_t>(std::clamp(v, 0.0f, static_cast<float>(capture.height - 1u)));
    return p;
}

[[nodiscard]] float LuminanceAt(const RenderFrameCapture& capture, PixelPos p)
{
    return SagaTests::Render::Luminance(SagaTests::Render::PixelAt(capture, p.x, p.y));
}

} // namespace

// ─── Bias conversion (pure math) ────────────────────────────────────

TEST(DiligentShadowBias, TexelTuningKeepsItsWorldSizeAcrossBoxes)
{
    ShadowBiasTuning tuning{};
    tuning.depthBiasTexels = 1.0f;
    tuning.normalOffsetTexels = 1.5f;

    ShadowProjectionMetrics small{};
    small.texelWorldSize = 16.0f / 1024.0f;
    small.depthRange = 24.0f;

    ShadowProjectionMetrics large{};
    large.texelWorldSize = small.texelWorldSize;
    large.depthRange = 120.0f;

    const auto a = ComputeShadowBiasParams(small, tuning);
    const auto b = ComputeShadowBiasParams(large, tuning);
    // Same texel, deeper box: the depth bias shrinks in map units so it
    // stays one texel in metres.
    EXPECT_NEAR(a.depthBiasNdc * small.depthRange, small.texelWorldSize, 1.0e-6f);
    EXPECT_NEAR(b.depthBiasNdc * large.depthRange, small.texelWorldSize, 1.0e-6f);
    EXPECT_FLOAT_EQ(a.normalOffsetWorld, 1.5f * small.texelWorldSize);
    EXPECT_FLOAT_EQ(b.normalOffsetWorld, a.normalOffsetWorld);
}

TEST(DiligentShadowBias, DegenerateMetricsGiveNoBias)
{
    const ShadowBiasTuning tuning{};
    const auto none = ComputeShadowBiasParams(ShadowProjectionMetrics{}, tuning);
    EXPECT_EQ(none.depthBiasNdc, 0.0f);
    EXPECT_EQ(none.normalOffsetWorld, 0.0f);

    ShadowProjectionMetrics flat{};
    flat.texelWorldSize = 0.01f;
    flat.depthRange = 0.0f;
    const auto noDepth = ComputeShadowBiasParams(flat, tuning);
    EXPECT_EQ(noDepth.depthBiasNdc, 0.0f);
    EXPECT_GT(noDepth.normalOffsetWorld, 0.0f);

    ShadowBiasTuning negative{};
    negative.depthBiasTexels = -2.0f;
    negative.normalOffsetTexels = -2.0f;
    flat.depthRange = 10.0f;
    const auto clamped = ComputeShadowBiasParams(flat, negative);
    EXPECT_EQ(clamped.depthBiasNdc, 0.0f);
    EXPECT_EQ(clamped.normalOffsetWorld, 0.0f);
}

TEST(DiligentShadowBias, CameraFittedMetricsFollowTheFittedBox)
{
    CameraFittedShadowInput input{};
    input.lightDirection = {0.4f, -1.0f, 0.3f};
    input.cameraViewProj = SagaTests::Render::MakeCamera().viewProj;
    input.cameraPosition = {0.0f, 0.0f, 3.0f};
    input.maxDistance = 20.0f;
    input.casterPullback = 60.0f;
    input.resolution = 2048u;

    const auto fitted = BuildCameraFittedShadowViewProjection(input);
    ASSERT_TRUE(fitted.fitted);
    EXPECT_FLOAT_EQ(fitted.metrics.texelWorldSize, 2.0f * fitted.radius / 2048.0f);
    EXPECT_FLOAT_EQ(fitted.metrics.depthRange, 2.0f * fitted.radius + 60.0f);
}

// ─── Pixel behaviour ────────────────────────────────────────────────

class DiligentShadowQualityGPU : public DiligentGPU
{
protected:
    // Ground in the XY plane facing +Z (towards the camera), a cube resting
    // on it to the left of the view centre, light from the left and above
    // so the shadow falls to the right, towards the centre of the frame.
    static constexpr float kCubeHalf = 0.35f;
    static constexpr float kCubeCenterX = -0.8f;

    EngineRender::World::MeshId ground = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MeshId cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId groundMat = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId cubeMat = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle groundTex = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle cubeTex = EngineRender::TextureHandle::kInvalid;

    void CreateScene()
    {
        ground = m_Backend.CreateMesh(
            SagaTests::Render::BuildQuadMeshAsset(2.5f, 0.0f, "ShadowQualityGround"));
        cube = m_Backend.CreateMesh(
            SagaTests::Render::BuildIndexedCubeMeshAsset("ShadowQualityCube"));
        groundMat = CreateSolidMaterial(520u,
                                        {220u, 220u, 220u, 255u},
                                        &groundTex,
                                        EngineRender::OpaqueShadingModel::LitDiffuse);
        cubeMat = CreateSolidMaterial(
            521u, {180u, 180u, 180u, 255u}, &cubeTex, EngineRender::OpaqueShadingModel::LitDiffuse);
        ASSERT_NE(ground, EngineRender::World::MeshId::kInvalid);
        ASSERT_NE(cube, EngineRender::World::MeshId::kInvalid);
        ASSERT_NE(groundMat, EngineRender::World::MaterialId::kInvalid);
        ASSERT_NE(cubeMat, EngineRender::World::MaterialId::kInvalid);
    }

    void DestroyScene()
    {
        m_Backend.DestroyMaterial(groundMat);
        m_Backend.DestroyMaterial(cubeMat);
        m_Backend.DestroyTexture(groundTex);
        m_Backend.DestroyTexture(cubeTex);
        m_Backend.DestroyMesh(ground);
        m_Backend.DestroyMesh(cube);
    }

    void UseShadowQuality(float maxDistance,
                          std::uint32_t resolution,
                          std::uint32_t filterRadius = 1u,
                          std::uint32_t cascades = 3u)
    {
        auto quality = SagaEngine::Render::Quality::MakeRenderQualitySettings(
            SagaEngine::Render::Quality::RenderQualityPreset::High);
        quality.shadows.maxDistance = maxDistance;
        quality.shadows.resolution = resolution;
        quality.shadows.filterRadius = filterRadius;
        quality.shadows.cascades = cascades;
        m_Backend.SetQualitySettings(quality);
    }

    struct EdgeProfile
    {
        float contrast = 0.0f;
        float maxStep = 0.0f;
        std::uint32_t transitionPixels = 0;
    };

    /// Renders the cube scene and walks one pixel column across the side
    /// edge of its shadow (world y = +kCubeHalf).
    EdgeProfile MeasureShadowEdge()
    {
        const auto camera = SagaTests::Render::MakeCamera();
        const auto capture = RenderAndCapture(camera, MakeView(true));
        EXPECT_EQ(m_Backend.LastFrameDiagnostics().shadowCameraFitted, 1u);

        const float x = kCubeCenterX + kCubeHalf + 0.25f;
        const auto from = ProjectToPixel(camera, capture, {x, 0.0f, 0.0f});
        const auto to = ProjectToPixel(camera, capture, {x, 0.8f, 0.0f});
        EXPECT_GT(from.y, to.y);

        std::vector<float> column;
        for (std::uint32_t y = to.y; y <= from.y; ++y)
            column.push_back(LuminanceAt(capture, {from.x, y}));
        const auto [minIt, maxIt] = std::minmax_element(column.begin(), column.end());

        EdgeProfile edge{};
        edge.contrast = *maxIt - *minIt;
        for (std::size_t i = 1; i < column.size(); ++i)
            edge.maxStep = std::max(edge.maxStep, std::fabs(column[i] - column[i - 1]));
        for (const float l : column)
        {
            if (l > *minIt + 0.1f * edge.contrast && l < *maxIt - 0.1f * edge.contrast)
                ++edge.transitionPixels;
        }
        return edge;
    }

    [[nodiscard]] RenderView MakeView(bool withCube) const
    {
        RenderView view{};
        view.lighting.directionalEnabled = true;
        view.lighting.shadowsEnabled = true;
        view.lighting.directional.direction = {0.7f, 0.0f, -0.7f};
        view.lighting.directional.intensity = 1.0f;
        view.lighting.ambient.intensity = 0.2f;

        DrawItem receiver{};
        receiver.mesh = ground;
        receiver.material = groundMat;
        view.drawItems.push_back(receiver);
        if (withCube)
        {
            DrawItem caster{};
            caster.mesh = cube;
            caster.material = cubeMat;
            caster.model = Math::Mat4::FromTranslation({kCubeCenterX, 0.0f, kCubeHalf}) *
                           Math::Mat4::FromScale(
                               {2.0f * kCubeHalf, 2.0f * kCubeHalf, 2.0f * kCubeHalf});
            view.drawItems.push_back(caster);
        }
        return view;
    }
};

TEST_F(DiligentShadowQualityGPU, CameraFittedShadowTouchesTheCasterBase)
{
    CreateScene();
    auto view = MakeView(true);
    // The normal offset must not lift the shadow off a solid caster.
    UseShadowQuality(35.0f, 2048u);

    const auto camera = SagaTests::Render::MakeCamera();
    const auto capture = RenderAndCapture(camera, view);
    ASSERT_EQ(m_Backend.LastFrameDiagnostics().shadowCameraFitted, 1u);

    const float baseX = kCubeCenterX + kCubeHalf;
    const float lit = LuminanceAt(capture, ProjectToPixel(camera, capture, {0.9f, 0.0f, 0.0f}));
    const float nearBase = LuminanceAt(
        capture, ProjectToPixel(camera, capture, {baseX + 0.05f, 0.0f, 0.0f}));
    const float midShadow = LuminanceAt(
        capture, ProjectToPixel(camera, capture, {baseX + 0.3f, 0.0f, 0.0f}));

    EXPECT_GT(lit, 120.0f);
    EXPECT_LT(nearBase, lit * 0.6f) << "shadow detached from the cube base";
    EXPECT_LT(midShadow, lit * 0.6f);
    DestroyScene();
}

TEST_F(DiligentShadowQualityGPU, ThinCasterNearTheGroundStillCastsAShadow)
{
    CreateScene();
    auto view = MakeView(false);
    // A deep camera-fitted box: when the bias was a fixed share of the map
    // depth it grew to more than half a metre here and swallowed the
    // shadow of anything thinner than that, like this 4 cm plate.
    UseShadowQuality(35.0f, 2048u);
    DrawItem plate{};
    plate.mesh = cube;
    plate.material = cubeMat;
    plate.model = Math::Mat4::FromTranslation({kCubeCenterX, 0.0f, 0.3f}) *
                  Math::Mat4::FromScale({2.0f * kCubeHalf, 2.0f * kCubeHalf, 0.04f});
    view.drawItems.push_back(plate);

    const auto camera = SagaTests::Render::MakeCamera();
    const auto capture = RenderAndCapture(camera, view);
    ASSERT_EQ(m_Backend.LastFrameDiagnostics().shadowCameraFitted, 1u);

    // Light at 45 degrees moves the shadow 0.3 m to the right of the plate,
    // past the part of the ground the plate hides from the camera.
    const float lit = LuminanceAt(capture, ProjectToPixel(camera, capture, {0.6f, 0.0f, 0.0f}));
    const float inShadowA = LuminanceAt(
        capture, ProjectToPixel(camera, capture, {kCubeCenterX + 0.5f, 0.0f, 0.0f}));
    const float inShadowB = LuminanceAt(
        capture, ProjectToPixel(camera, capture, {kCubeCenterX + 0.6f, 0.0f, 0.0f}));

    EXPECT_GT(lit, 120.0f);
    EXPECT_LT(inShadowA, lit * 0.6f) << "thin caster lost its shadow";
    EXPECT_LT(inShadowB, lit * 0.6f) << "thin caster lost its shadow";
    DestroyScene();
}

TEST_F(DiligentShadowQualityGPU, ShadowEdgeFallsOffAcrossSeveralPixels)
{
    CreateScene();
    // Coarse map: one texel spans several screen pixels, so an unfiltered
    // compare would step in large blocks. One cascade keeps it coarse near
    // the camera too.
    UseShadowQuality(12.0f, 256u, 1u, 1u);

    const auto edge = MeasureShadowEdge();
    ASSERT_GT(edge.contrast, 40.0f) << "column does not cross the shadow edge";
    EXPECT_LT(edge.maxStep, 0.2f * edge.contrast) << "edge steps in blocks";
    EXPECT_GE(edge.transitionPixels, 6u) << "edge is a hard line";
    DestroyScene();
}

TEST_F(DiligentShadowQualityGPU, WiderShadowFilterSoftensTheEdge)
{
    CreateScene();
    UseShadowQuality(12.0f, 256u, 0u);
    const auto single = MeasureShadowEdge();
    UseShadowQuality(12.0f, 256u, SagaEngine::Render::Quality::kMaxShadowFilterRadius);
    const auto wide = MeasureShadowEdge();

    ASSERT_GT(single.contrast, 40.0f);
    ASSERT_GT(wide.contrast, 40.0f);
    EXPECT_GT(wide.transitionPixels, single.transitionPixels)
        << "filter width has no effect on the edge";
    DestroyScene();
}

TEST_F(DiligentShadowQualityGPU, FlatReceiverAtGrazingLightHasNoSelfShadowing)
{
    CreateScene();
    for (const float maxDistance : {10.0f, 35.0f})
    {
        UseShadowQuality(maxDistance, 2048u);
        auto view = MakeView(false);
        view.lighting.directional.direction = {0.95f, 0.0f, -0.3f};
        auto unshadowed = view;
        unshadowed.lighting.shadowsEnabled = false;

        const auto camera = SagaTests::Render::MakeCamera();
        const auto reference = RenderAndCapture(camera, unshadowed);
        const auto shadowed = RenderAndCapture(camera, view);

        std::uint32_t darkened = 0;
        std::uint32_t total = 0;
        for (std::uint32_t y = 0; y < shadowed.height; y += 2u)
        {
            for (std::uint32_t x = 0; x < shadowed.width; x += 2u)
            {
                const float ref = LuminanceAt(reference, {x, y});
                const float got = LuminanceAt(shadowed, {x, y});
                ++total;
                if (got + 6.0f < ref)
                    ++darkened;
            }
        }
        EXPECT_LT(darkened, total / 200u) << "maxDistance " << maxDistance;
    }
    DestroyScene();
}
