// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendShadowCascadeGpuTests.cpp
/// @brief Cascaded directional shadows: the practical split, the cascade
///        fit with its blend band, casters drawn only where they reach, and
///        shadows that stay sharp near the camera and unbroken across the
///        cascade boundaries.

#include "DiligentGpuTestFixture.h"

#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"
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

[[nodiscard]] PixelPos ProjectToPixel(const Camera& camera,
                                      const RenderFrameCapture& capture,
                                      Math::Vec3 world)
{
    const auto clip = camera.viewProj.TransformPointHomogeneous(world);
    const float u = (clip[0] / clip[3] * 0.5f + 0.5f) * static_cast<float>(capture.width);
    const float v = (0.5f - clip[1] / clip[3] * 0.5f) * static_cast<float>(capture.height);
    PixelPos p{};
    p.x = static_cast<std::uint32_t>(std::clamp(u, 0.0f, static_cast<float>(capture.width - 1u)));
    p.y = static_cast<std::uint32_t>(std::clamp(v, 0.0f, static_cast<float>(capture.height - 1u)));
    return p;
}

[[nodiscard]] float LuminanceAt(const RenderFrameCapture& capture, PixelPos p)
{
    return SagaTests::Render::Luminance(SagaTests::Render::PixelAt(capture, p.x, p.y));
}

/// Standing 3 m above a ground in the XY plane, looking along +Y and a
/// down, so the ground runs from 2 m ahead out past 45 m.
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

[[nodiscard]] float ViewDepth(const Camera& camera, const ShadowCascades& cascades, Math::Vec3 p)
{
    const Math::Vec3 d{p.x - camera.position.x, p.y - camera.position.y, p.z - camera.position.z};
    return d.x * cascades.cameraForward.x + d.y * cascades.cameraForward.y +
           d.z * cascades.cameraForward.z;
}

/// Whether `p` lands inside the square of the map `viewProj` covers.
[[nodiscard]] bool InsideMap(const Math::Mat4& viewProj, Math::Vec3 p)
{
    const auto clip = viewProj.TransformPointHomogeneous(p);
    const float x = clip[0] / clip[3];
    const float y = clip[1] / clip[3];
    const float z = clip[2] / clip[3];
    return std::fabs(x) <= 1.0f && std::fabs(y) <= 1.0f && z >= 0.0f && z <= 1.0f;
}

} // namespace

// ─── Splits and fit (pure math) ─────────────────────────────────────

TEST(DiligentShadowCascades, SplitsFollowThePracticalSplit)
{
    const float nearDepth = 0.1f;
    const float farDepth = 45.0f;
    const auto splits = ComputeCascadeSplits(nearDepth, farDepth, 3u, 0.75f);
    for (std::uint32_t i = 1; i <= 3u; ++i)
    {
        const float t = static_cast<float>(i) / 3.0f;
        const float logSplit = nearDepth * std::pow(farDepth / nearDepth, t);
        const float evenSplit = nearDepth + (farDepth - nearDepth) * t;
        EXPECT_NEAR(splits[i - 1u], 0.75f * logSplit + 0.25f * evenSplit, 1.0e-3f);
    }
    EXPECT_FLOAT_EQ(splits[2], farDepth);
    // Near cascades are the small ones.
    EXPECT_LT(splits[0], splits[1] - splits[0]);
    EXPECT_LT(splits[1] - splits[0], splits[2] - splits[1]);

    // One cascade covers everything; more than four are cut to four.
    EXPECT_FLOAT_EQ(ComputeCascadeSplits(nearDepth, farDepth, 0u, 0.75f)[0], farDepth);
    EXPECT_FLOAT_EQ(ComputeCascadeSplits(nearDepth, farDepth, 9u, 0.75f)[3], farDepth);
}

TEST(DiligentShadowCascades, CameraAxisReadsTheViewDirectionAndNearPlane)
{
    const auto camera = SagaTests::Render::MakeCamera();
    const auto axis = ComputeCameraViewAxis(camera.viewProj, camera.position);
    ASSERT_TRUE(axis.valid);
    EXPECT_NEAR(axis.forward.x, 0.0f, 1.0e-4f);
    EXPECT_NEAR(axis.forward.y, 0.0f, 1.0e-4f);
    EXPECT_NEAR(axis.forward.z, -1.0f, 1.0e-4f);
    EXPECT_NEAR(axis.nearDepth, 0.1f, 1.0e-3f);
}

TEST(DiligentShadowCascades, EachCascadeCoversItsSliceAndTheBandBeforeIt)
{
    const auto camera = MakeGroundCamera();
    const Math::Vec3 light{0.7f, 0.0f, -0.7f};
    const auto cascades = FitShadowCascades(camera, light, 45.0f, 60.0f, 2048u, 3u);
    ASSERT_EQ(cascades.count, 3u);
    EXPECT_FLOAT_EQ(cascades.splits[2], 45.0f);

    float begin = 0.0f;
    for (std::uint32_t i = 0; i < cascades.count; ++i)
    {
        SCOPED_TRACE(i);
        if (i > 0u)
        {
            EXPECT_GT(cascades.splits[i], cascades.splits[i - 1u]);
            // Farther cascades spread the same map over more ground.
            EXPECT_GT(cascades.metrics[i].texelWorldSize, cascades.metrics[i - 1u].texelWorldSize);
        }
        const float end = cascades.splits[i];
        const float bandStart = end - (end - begin) * kShadowCascadeBlendBand;
        // Points on the view axis: the cascade holds its whole slice, and
        // the next one holds the band where this one fades into it.
        for (const float depth : {std::max(begin, 0.2f), (begin + end) * 0.5f, end})
        {
            const Math::Vec3 p{camera.position.x + cascades.cameraForward.x * depth,
                               camera.position.y + cascades.cameraForward.y * depth,
                               camera.position.z + cascades.cameraForward.z * depth};
            EXPECT_NEAR(ViewDepth(camera, cascades, p), depth, 1.0e-3f);
            EXPECT_TRUE(InsideMap(cascades.viewProj[i], p)) << "depth " << depth;
        }
        if (i + 1u < cascades.count)
        {
            const Math::Vec3 band{camera.position.x + cascades.cameraForward.x * bandStart,
                                  camera.position.y + cascades.cameraForward.y * bandStart,
                                  camera.position.z + cascades.cameraForward.z * bandStart};
            EXPECT_TRUE(InsideMap(cascades.viewProj[i + 1u], band));
        }
        begin = end;
    }
}

// ─── Pixel behaviour ────────────────────────────────────────────────

class DiligentShadowCascadeGPU : public DiligentGPU
{
protected:
    static constexpr float kPostX = -1.5f;
    static constexpr float kPostHalfWidth = 0.2f;
    static constexpr float kWallX = -2.0f;

    EngineRender::World::MeshId ground = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MeshId cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId groundMat = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId casterMat = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle groundTex = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle casterTex = EngineRender::TextureHandle::kInvalid;

    void CreateScene()
    {
        ground = m_Backend.CreateMesh(
            SagaTests::Render::BuildQuadMeshAsset(1.0f, 0.0f, "CascadeGround"));
        cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset("CascadeCaster"));
        groundMat = CreateSolidMaterial(530u,
                                        {220u, 220u, 220u, 255u},
                                        &groundTex,
                                        EngineRender::OpaqueShadingModel::LitDiffuse);
        casterMat = CreateSolidMaterial(531u,
                                        {180u, 180u, 180u, 255u},
                                        &casterTex,
                                        EngineRender::OpaqueShadingModel::LitDiffuse);
        ASSERT_NE(ground, EngineRender::World::MeshId::kInvalid);
        ASSERT_NE(cube, EngineRender::World::MeshId::kInvalid);
        ASSERT_NE(groundMat, EngineRender::World::MaterialId::kInvalid);
        ASSERT_NE(casterMat, EngineRender::World::MaterialId::kInvalid);
    }

    void DestroyScene()
    {
        m_Backend.DestroyMaterial(groundMat);
        m_Backend.DestroyMaterial(casterMat);
        m_Backend.DestroyTexture(groundTex);
        m_Backend.DestroyTexture(casterTex);
        m_Backend.DestroyMesh(ground);
        m_Backend.DestroyMesh(cube);
    }

    void UseCascades(std::uint32_t cascades, std::uint32_t resolution = 2048u)
    {
        auto quality = SagaEngine::Render::Quality::MakeRenderQualitySettings(
            SagaEngine::Render::Quality::RenderQualityPreset::High);
        quality.shadows.maxDistance = 45.0f;
        quality.shadows.resolution = resolution;
        quality.shadows.cascades = cascades;
        m_Backend.SetQualitySettings(quality);
    }

    [[nodiscard]] RenderView MakeView() const
    {
        RenderView view{};
        view.lighting.directionalEnabled = true;
        view.lighting.shadowsEnabled = true;
        // Light from the left and above: shadows fall towards +X.
        view.lighting.directional.direction = {0.7f, 0.0f, -0.7f};
        view.lighting.directional.intensity = 1.0f;
        view.lighting.ambient.intensity = 0.2f;

        DrawItem receiver{};
        receiver.mesh = ground;
        receiver.material = groundMat;
        receiver.model = Math::Mat4::FromTranslation({0.0f, 40.0f, 0.0f}) *
                         Math::Mat4::FromScale({40.0f, 45.0f, 1.0f});
        view.drawItems.push_back(receiver);
        return view;
    }

    /// A block 2 m tall and 4 m long standing at depth `y`. Its length keeps
    /// its shadow several pixels deep even far away, where the ground is
    /// seen almost edge on.
    void AddPost(RenderView& view, float y) const
    {
        DrawItem post{};
        post.mesh = cube;
        post.material = casterMat;
        post.model = Math::Mat4::FromTranslation({kPostX, y, 1.0f}) *
                     Math::Mat4::FromScale({2.0f * kPostHalfWidth, 4.0f, 2.0f});
        view.drawItems.push_back(post);
    }
};

TEST_F(DiligentShadowCascadeGPU, CastersAreDrawnOnlyIntoTheCascadesTheyReach)
{
    CreateScene();
    UseCascades(3u);
    auto view = MakeView();
    for (const float y : {4.0f, 10.0f, 30.0f})
        AddPost(view, y);

    const auto camera = MakeGroundCamera();
    const auto capture = RenderAndCapture(camera, view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    ASSERT_EQ(diag.shadowCascades, 3u);
    // The ground reaches every cascade, each post fewer of them.
    EXPECT_GE(diag.shadowPassDrawCalls, 3u + 3u);
    EXPECT_LT(diag.shadowPassDrawCalls, 4u * 3u);

    // Every post still darkens the ground beside it.
    for (const float y : {4.0f, 10.0f, 30.0f})
    {
        SCOPED_TRACE(y);
        const float lit = LuminanceAt(capture,
                                      ProjectToPixel(camera, capture, {kPostX + 3.0f, y, 0.0f}));
        const float shadowed = LuminanceAt(
            capture, ProjectToPixel(camera, capture, {kPostX + 1.0f, y, 0.0f}));
        EXPECT_GT(lit, 100.0f);
        EXPECT_LT(shadowed, lit * 0.6f);
    }
    DestroyScene();
}

TEST_F(DiligentShadowCascadeGPU, CascadesSharpenTheShadowNearTheCamera)
{
    CreateScene();
    auto view = MakeView();
    const float postY = 5.0f;
    AddPost(view, postY);
    const auto camera = MakeGroundCamera();

    // Walks one pixel column across the near side edge of the post's shadow.
    const auto transition = [&](std::uint32_t cascades) {
        UseCascades(cascades, 512u);
        const auto capture = RenderAndCapture(camera, view);
        EXPECT_EQ(m_Backend.LastFrameDiagnostics().shadowCascades, cascades);
        const auto from = ProjectToPixel(camera, capture, {kPostX + 1.0f, postY - 2.6f, 0.0f});
        const auto to = ProjectToPixel(camera, capture, {kPostX + 1.0f, postY - 1.4f, 0.0f});
        std::vector<float> column;
        for (std::uint32_t y = std::min(from.y, to.y); y <= std::max(from.y, to.y); ++y)
            column.push_back(LuminanceAt(capture, {from.x, y}));
        const auto [minIt, maxIt] = std::minmax_element(column.begin(), column.end());
        const float contrast = *maxIt - *minIt;
        EXPECT_GT(contrast, 40.0f) << "column does not cross the shadow edge";
        std::uint32_t pixels = 0;
        for (const float l : column)
        {
            if (l > *minIt + 0.1f * contrast && l < *maxIt - 0.1f * contrast)
                ++pixels;
        }
        return pixels;
    };

    const auto single = transition(1u);
    const auto cascaded = transition(3u);
    EXPECT_LT(cascaded, single) << "the near cascade is no sharper than one map";
    DestroyScene();
}

TEST_F(DiligentShadowCascadeGPU, LongShadowStaysUnbrokenAcrossCascades)
{
    CreateScene();
    UseCascades(3u);
    auto view = MakeView();
    // A wall 1 m high running from 1 m to 41 m ahead, through every cascade
    // boundary; its shadow is a 1 m strip on its +X side.
    DrawItem wall{};
    wall.mesh = cube;
    wall.material = casterMat;
    wall.model = Math::Mat4::FromTranslation({kWallX, 21.0f, 0.5f}) *
                 Math::Mat4::FromScale({0.3f, 40.0f, 1.0f});
    view.drawItems.push_back(wall);

    const auto camera = MakeGroundCamera();
    const auto capture = RenderAndCapture(camera, view);
    const auto cascades = FitShadowCascades(
        camera, view.lighting.directional.direction, 45.0f, 60.0f, 2048u, 3u);
    ASSERT_EQ(cascades.count, 3u);

    const float lit = LuminanceAt(capture, ProjectToPixel(camera, capture, {1.0f, 8.0f, 0.0f}));
    ASSERT_GT(lit, 100.0f);
    std::uint32_t samples = 0;
    float previous = -1.0f;
    for (float y = 2.5f; y <= 38.0f; y += 0.25f)
    {
        const Math::Vec3 p{kWallX + 0.6f, y, 0.0f};
        const float l = LuminanceAt(capture, ProjectToPixel(camera, capture, p));
        EXPECT_LT(l, lit * 0.6f) << "shadow broken at " << y << " m, view depth "
                                 << ViewDepth(camera, cascades, p);
        if (previous >= 0.0f)
            EXPECT_LT(std::fabs(l - previous), lit * 0.15f) << "seam at " << y << " m";
        previous = l;
        ++samples;
    }
    EXPECT_GT(samples, 100u);
    // The strip crosses both boundaries.
    EXPECT_LT(ViewDepth(camera, cascades, {kWallX + 0.6f, 2.5f, 0.0f}), cascades.splits[0]);
    EXPECT_GT(ViewDepth(camera, cascades, {kWallX + 0.6f, 38.0f, 0.0f}), cascades.splits[1]);
    DestroyScene();
}
