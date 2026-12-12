// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendEnvironmentGpuTests.cpp
/// @brief GPU tests for the environment and material features: sky, fog,
///        HDR tone mapping, local lights, transparency, PBR, emissive,
///        camera-fitted shadows, texture upload and bone palette limits.

#include "DiligentGpuTestFixture.h"

#include <vector>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;

namespace
{

constexpr SagaTests::Render::Rgba8 kClear{0u, 0u, 0u, 255u};

struct LitQuadScene
{
    EngineRender::World::MeshId     mesh = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId material = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle     texture = EngineRender::TextureHandle::kInvalid;
};

[[nodiscard]] float CenterLuminance(const RenderFrameCapture& capture, std::uint32_t radius = 12u)
{
    return SagaTests::Render::AverageRegionLuminance(
        capture, capture.width / 2u, capture.height / 2u, radius);
}

} // namespace

class DiligentEnvironmentGPU : public DiligentGPU
{
protected:
    LitQuadScene CreateQuad(std::uint64_t materialId,
                            SagaTests::Render::Rgba8 color,
                            EngineRender::OpaqueShadingModel model,
                            float halfExtent = 1.0f)
    {
        LitQuadScene scene{};
        scene.mesh = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(halfExtent, 0.0f));
        scene.material = CreateSolidMaterial(materialId, color, &scene.texture, model);
        return scene;
    }

    EngineRender::World::MaterialId CreateMaterialFrom(EngineRender::MaterialRuntime runtime,
                                                       SagaTests::Render::Rgba8 color,
                                                       EngineRender::TextureHandle& outTexture)
    {
        const auto pixels = SagaTests::Render::SolidTexturePixels(color);
        outTexture = m_Backend.CreateTexture(1u, 1u, pixels.data());
        runtime.textures[static_cast<std::size_t>(EngineRender::MaterialTextureSlot::Albedo)] =
            outTexture;
        return m_Backend.CreateMaterial(runtime);
    }

    void Destroy(const LitQuadScene& scene)
    {
        m_Backend.DestroyMaterial(scene.material);
        m_Backend.DestroyTexture(scene.texture);
        m_Backend.DestroyMesh(scene.mesh);
    }
};

TEST_F(DiligentEnvironmentGPU, SkyFillsBackgroundWithVerticalGradient)
{
    RenderView view{};
    view.environment.sky.enabled = true;
    view.lighting.directionalEnabled = true;
    view.lighting.directional.direction = {0.3f, -1.0f, 0.2f};

    const auto capture = RenderAndCapture(SagaTests::Render::MakeCamera(), view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().skyPassExecuted, 1u);

    const auto top = SagaTests::Render::PixelAt(capture, capture.width / 2u, 2u);
    const auto bottom = SagaTests::Render::PixelAt(capture, capture.width / 2u, capture.height - 3u);
    EXPECT_FALSE(SagaTests::Render::ColorNear(top, kClear, 8));
    EXPECT_FALSE(SagaTests::Render::ColorNear(bottom, kClear, 8));
    // Looking along the horizon: the upper half leans to the zenith colour,
    // the lower half to the ground colour, so the two must differ.
    EXPECT_FALSE(SagaTests::Render::ColorNear(top, bottom, 4));
    EXPECT_GT(top.b, top.r);
}

TEST_F(DiligentEnvironmentGPU, SkyStaysBehindOpaqueGeometry)
{
    const auto scene = CreateQuad(400u, {255u, 0u, 0u, 255u}, EngineRender::OpaqueShadingModel::Unlit, 0.3f);
    auto view = MakeSingleDrawView(scene.mesh, scene.material);
    view.environment.sky.enabled = true;

    const auto capture = RenderAndCapture(SagaTests::Render::MakeCamera(), view);
    const auto center = SagaTests::Render::PixelAt(capture, capture.width / 2u, capture.height / 2u);
    EXPECT_TRUE(SagaTests::Render::ColorNear(center, {255u, 0u, 0u, 255u}, 6));
    Destroy(scene);
}

TEST_F(DiligentEnvironmentGPU, ToneMappingRunsAndKeepsClearColorOutsideGeometry)
{
    const auto scene = CreateQuad(401u, {200u, 200u, 200u, 255u}, EngineRender::OpaqueShadingModel::Unlit, 0.3f);
    auto view = MakeSingleDrawView(scene.mesh, scene.material);
    view.environment.post.toneMapper = ToneMapper::Aces;

    const auto capture = RenderAndCapture(SagaTests::Render::MakeCamera(), view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.toneMapPassExecuted, 1u);
    EXPECT_EQ(diag.mainPassDrawCalls, 1u);
    EXPECT_GT(CenterLuminance(capture), 40.0f);
    EXPECT_TRUE(SagaTests::Render::ColorNear(SagaTests::Render::PixelAt(capture, 1u, 1u), kClear, 3));
    Destroy(scene);
}

TEST_F(DiligentEnvironmentGPU, ExposureScalesToneMappedBrightness)
{
    const auto scene = CreateQuad(402u, {160u, 160u, 160u, 255u}, EngineRender::OpaqueShadingModel::Unlit);
    auto view = MakeSingleDrawView(scene.mesh, scene.material);
    view.environment.post.toneMapper = ToneMapper::AgX;
    view.environment.post.exposure = 0.25f;
    auto brightView = view;
    brightView.environment.post.exposure = 4.0f;

    const auto camera = SagaTests::Render::MakeCamera();
    const float dark = CenterLuminance(RenderAndCapture(camera, view));
    const float bright = CenterLuminance(RenderAndCapture(camera, brightView));
    EXPECT_GT(bright, dark + 60.0f);
    Destroy(scene);
}

TEST_F(DiligentEnvironmentGPU, PointLightBrightensNearbySurface)
{
    const auto scene = CreateQuad(403u, {220u, 220u, 220u, 255u}, EngineRender::OpaqueShadingModel::LitDiffuse);
    auto darkView = MakeSingleDrawView(scene.mesh, scene.material);
    darkView.lighting.ambient.intensity = 0.0f;

    auto litView = darkView;
    LocalLightData light{};
    light.type = LocalLightType::Point;
    light.position = {0.0f, 0.0f, 0.8f};
    light.range = 4.0f;
    light.intensity = 3.0f;
    litView.lighting.localLights.push_back(light);

    const auto camera = SagaTests::Render::MakeCamera();
    const float dark = CenterLuminance(RenderAndCapture(camera, darkView));
    const float lit = CenterLuminance(RenderAndCapture(camera, litView));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().localLightsUploaded, 1u);
    EXPECT_GT(lit, dark + 80.0f);
    Destroy(scene);
}

TEST_F(DiligentEnvironmentGPU, SpotLightOnlyLightsInsideItsCone)
{
    const auto scene = CreateQuad(404u, {220u, 220u, 220u, 255u}, EngineRender::OpaqueShadingModel::LitDiffuse);
    auto view = MakeSingleDrawView(scene.mesh, scene.material);
    view.lighting.ambient.intensity = 0.0f;

    LocalLightData spot{};
    spot.type = LocalLightType::Spot;
    spot.position = {-0.5f, 0.0f, 1.0f};
    spot.direction = {0.0f, 0.0f, -1.0f};
    spot.range = 5.0f;
    spot.intensity = 4.0f;
    spot.innerConeCos = 0.97f;
    spot.outerConeCos = 0.94f;
    view.lighting.localLights.push_back(spot);

    const auto capture = RenderAndCapture(SagaTests::Render::MakeCamera(), view);
    // The spot sits over the left half of the quad, pointing straight at it.
    const float inside = SagaTests::Render::AverageRegionLuminance(
        capture, capture.width / 2u - 52u, capture.height / 2u, 6u);
    const float outside = SagaTests::Render::AverageRegionLuminance(
        capture, capture.width / 2u + 60u, capture.height / 2u, 6u);
    EXPECT_GT(inside, outside + 80.0f);
    Destroy(scene);
}

TEST_F(DiligentEnvironmentGPU, LocalLightsBeyondLimitAreDroppedFarthestFirst)
{
    const auto scene = CreateQuad(405u, {200u, 200u, 200u, 255u}, EngineRender::OpaqueShadingModel::LitDiffuse);
    auto view = MakeSingleDrawView(scene.mesh, scene.material);
    for (int i = 0; i < 20; ++i)
    {
        LocalLightData light{};
        light.position = {0.0f, 0.0f, 1.0f + static_cast<float>(i)};
        light.range = 2.0f;
        view.lighting.localLights.push_back(light);
    }

    (void)RenderAndCapture(SagaTests::Render::MakeCamera(), view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.localLightsUploaded, static_cast<std::uint32_t>(kMaxLocalLightsPerView));
    EXPECT_EQ(diag.localLightsDropped, 20u - static_cast<std::uint32_t>(kMaxLocalLightsPerView));
    Destroy(scene);
}

TEST_F(DiligentEnvironmentGPU, TransparentMaterialBlendsOverOpaque)
{
    const auto back = CreateQuad(406u, {255u, 0u, 0u, 255u}, EngineRender::OpaqueShadingModel::Unlit);

    auto runtime = SagaTests::Render::MakeMaterial(407u, EngineRender::TextureHandle::kInvalid);
    runtime.renderQueue = EngineRender::MaterialRenderQueue::Transparent;
    runtime.writesDepth = false;
    EngineRender::TextureHandle blueTex = EngineRender::TextureHandle::kInvalid;
    const auto blue = CreateMaterialFrom(runtime, {0u, 0u, 255u, 128u}, blueTex);
    ASSERT_NE(blue, EngineRender::World::MaterialId::kInvalid);

    RenderView view{};
    // Transparent first in submission order: the backend must still draw it last.
    DrawItem front{};
    front.mesh = back.mesh;
    front.material = blue;
    front.model = SagaEngine::Math::Mat4::FromTranslation({0.0f, 0.0f, 0.5f});
    view.drawItems.push_back(front);
    DrawItem behind{};
    behind.mesh = back.mesh;
    behind.material = back.material;
    view.drawItems.push_back(behind);

    const auto capture = RenderAndCapture(SagaTests::Render::MakeCamera(), view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().transparentDrawCalls, 1u);
    const auto center = SagaTests::Render::PixelAt(capture, capture.width / 2u, capture.height / 2u);
    EXPECT_GT(center.r, 80u);
    EXPECT_GT(center.b, 80u);

    m_Backend.DestroyMaterial(blue);
    m_Backend.DestroyTexture(blueTex);
    Destroy(back);
}

TEST_F(DiligentEnvironmentGPU, PbrMaterialRespondsToLightDirection)
{
    const auto scene = CreateQuad(408u, {220u, 220u, 220u, 255u}, EngineRender::OpaqueShadingModel::LitPBR);
    auto litView = MakeSingleDrawView(scene.mesh, scene.material);
    litView.lighting.directionalEnabled = true;
    litView.lighting.directional.direction = {0.0f, 0.0f, -1.0f};
    litView.lighting.ambient.intensity = 0.02f;
    auto darkView = litView;
    darkView.lighting.directional.direction = {0.0f, 0.0f, 1.0f};

    const auto camera = SagaTests::Render::MakeCamera();
    const float lit = CenterLuminance(RenderAndCapture(camera, litView));
    const float dark = CenterLuminance(RenderAndCapture(camera, darkView));
    EXPECT_GT(lit, dark + 80.0f);
    Destroy(scene);
}

TEST_F(DiligentEnvironmentGPU, EmissiveGlowsWithoutLight)
{
    auto runtime = SagaTests::Render::MakeMaterial(
        409u, EngineRender::TextureHandle::kInvalid,
        EngineRender::MaterialCullMode::Back, EngineRender::OpaqueShadingModel::LitPBR);
    runtime.emissive = {1.0f, 0.5f, 0.1f, 1.0f};
    EngineRender::TextureHandle tex = EngineRender::TextureHandle::kInvalid;
    const auto material = CreateMaterialFrom(runtime, {40u, 40u, 40u, 255u}, tex);
    const auto mesh = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(1.0f, 0.0f));

    auto view = MakeSingleDrawView(mesh, material);
    view.lighting.ambient.intensity = 0.0f;
    const auto capture = RenderAndCapture(SagaTests::Render::MakeCamera(), view);
    const auto center = SagaTests::Render::PixelAt(capture, capture.width / 2u, capture.height / 2u);
    EXPECT_GT(center.r, 200u);
    EXPECT_GT(center.r, center.b + 100u);

    m_Backend.DestroyMaterial(material);
    m_Backend.DestroyTexture(tex);
    m_Backend.DestroyMesh(mesh);
}

TEST_F(DiligentEnvironmentGPU, FogPullsDistantSurfaceTowardFogColor)
{
    const auto scene = CreateQuad(410u, {255u, 0u, 0u, 255u}, EngineRender::OpaqueShadingModel::Unlit);
    auto clearView = MakeSingleDrawView(scene.mesh, scene.material);
    auto foggyView = clearView;
    foggyView.environment.fog.enabled = true;
    foggyView.environment.fog.color = {0.0f, 1.0f, 0.0f};
    foggyView.environment.fog.density = 1.5f;
    foggyView.environment.fog.heightFalloff = 0.0f;

    const auto camera = SagaTests::Render::MakeCamera();
    const auto plain = RenderAndCapture(camera, clearView);
    const auto foggy = RenderAndCapture(camera, foggyView);
    const auto plainCenter = SagaTests::Render::PixelAt(plain, plain.width / 2u, plain.height / 2u);
    const auto foggyCenter = SagaTests::Render::PixelAt(foggy, foggy.width / 2u, foggy.height / 2u);
    EXPECT_LT(plainCenter.g, 10u);
    EXPECT_GT(foggyCenter.g, 150u);
    EXPECT_LT(foggyCenter.r, plainCenter.r);
    Destroy(scene);
}

TEST_F(DiligentEnvironmentGPU, ShadowFollowsTheCameraWithTheQualityMapSize)
{
    const auto scene = CreateQuad(411u, {220u, 220u, 220u, 255u}, EngineRender::OpaqueShadingModel::LitDiffuse);
    auto view = MakeSingleDrawView(scene.mesh, scene.material);
    view.lighting.directionalEnabled = true;
    view.lighting.shadowsEnabled = true;
    view.lighting.directional.direction = {0.2f, -0.3f, -1.0f};
    auto quality = SagaEngine::Render::Quality::MakeRenderQualitySettings(
        SagaEngine::Render::Quality::RenderQualityPreset::Medium);
    quality.shadows.maxDistance = 20.0f;
    m_Backend.SetQualitySettings(quality);

    (void)RenderAndCapture(SagaTests::Render::MakeCamera(), view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.shadowCameraFitted, 1u);
    EXPECT_EQ(diag.shadowMapWidth, 1024u);
    EXPECT_EQ(diag.shadowPassExecuted, 1u);
    Destroy(scene);
}

TEST_F(DiligentEnvironmentGPU, UploadedSrgbMipmappedTextureSamplesCorrectColor)
{
    constexpr std::uint32_t kSize = 16u;
    std::vector<std::uint8_t> pixels(kSize * kSize * 4u);
    for (std::size_t i = 0; i < pixels.size(); i += 4u)
    {
        pixels[i + 0] = 255u;
        pixels[i + 1] = 128u;
        pixels[i + 2] = 0u;
        pixels[i + 3] = 255u;
    }
    TextureUploadDesc desc{};
    desc.width = kSize;
    desc.height = kSize;
    desc.rgba = pixels.data();
    desc.colorSpace = TextureColorSpace::Srgb;
    desc.generateMips = true;
    const auto texture = m_Backend.BackendInterface().UploadTexture(desc);
    ASSERT_NE(texture, EngineRender::TextureHandle::kInvalid);

    const auto material = m_Backend.CreateMaterial(SagaTests::Render::MakeMaterial(412u, texture));
    const auto mesh = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(1.0f, 0.0f));
    const auto capture = RenderAndCapture(SagaTests::Render::MakeCamera(), MakeSingleDrawView(mesh, material));

    // An sRGB texture written to an sRGB back buffer round-trips unchanged.
    const auto center = SagaTests::Render::PixelAt(capture, capture.width / 2u, capture.height / 2u);
    EXPECT_TRUE(SagaTests::Render::ColorNear(center, {255u, 128u, 0u, 255u}, 6));

    m_Backend.DestroyMaterial(material);
    m_Backend.DestroyTexture(texture);
    m_Backend.DestroyMesh(mesh);
}

TEST_F(DiligentEnvironmentGPU, OversizedBonePaletteIsClampedInsteadOfOverflowing)
{
    const auto scene = CreateQuad(413u, {200u, 200u, 200u, 255u}, EngineRender::OpaqueShadingModel::Unlit);
    std::vector<float> bones(255u * 16u, 0.0f);
    for (std::size_t b = 0; b < 255u; ++b)
        for (std::size_t d = 0; d < 4u; ++d)
            bones[b * 16u + d * 5u] = 1.0f;
    auto view = MakeSingleDrawView(scene.mesh, scene.material);
    view.drawItems[0].boneMatrices = bones.data();
    view.drawItems[0].boneCount = 255u;

    (void)RenderAndCapture(SagaTests::Render::MakeCamera(), view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.submittedDrawItems, 1u);
    EXPECT_EQ(diag.mainPassDrawCalls, 1u);
    Destroy(scene);
}
