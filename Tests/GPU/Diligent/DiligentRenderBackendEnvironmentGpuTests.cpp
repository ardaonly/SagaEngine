// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendEnvironmentGpuTests.cpp
/// @brief GPU tests for the environment and material features: sky, fog,
///        HDR tone mapping, local lights, transparency, PBR, emissive,
///        camera-fitted shadows, texture upload and bone palette limits.

#include "DiligentGpuTestFixture.h"

#include <algorithm>
#include <array>
#include <cmath>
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

using Rgb = std::array<float, 3>;

[[nodiscard]] float LinearToSrgb(float c)
{
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

/// Matrix times column vector, as HLSL mul(matrix, vector) reads it.
[[nodiscard]] Rgb MulColumn(const float (&m)[3][3], const Rgb& v)
{
    Rgb out{};
    for (int row = 0; row < 3; ++row)
        out[row] = m[row][0] * v[0] + m[row][1] * v[1] + m[row][2] * v[2];
    return out;
}

/// Stephen Hill's fitted ACES, as the tone map shader runs it.
[[nodiscard]] Rgb CpuAces(Rgb x)
{
    static constexpr float toAces[3][3] = {{0.59719f, 0.35458f, 0.04823f},
                                           {0.07600f, 0.90834f, 0.01566f},
                                           {0.02840f, 0.13383f, 0.83777f}};
    static constexpr float fromAces[3][3] = {{1.60475f, -0.53108f, -0.07367f},
                                             {-0.10208f, 1.10813f, -0.00605f},
                                             {-0.00327f, -0.07276f, 1.07602f}};
    Rgb v = MulColumn(toAces, x);
    for (auto& c : v)
        c = (c * (c + 0.0245786f) - 0.000090537f) / (c * (0.983729f * c + 0.4329510f) + 0.238081f);
    v = MulColumn(fromAces, v);
    for (auto& c : v)
        c = std::clamp(c, 0.0f, 1.0f);
    return v;
}

/// Row vector times a row-major 3x3, as HLSL mul(vector, matrix) reads it.
[[nodiscard]] Rgb MulRow(const Rgb& v, const float (&m)[3][3])
{
    Rgb out{};
    for (int j = 0; j < 3; ++j)
        out[j] = v[0] * m[0][j] + v[1] * m[1][j] + v[2] * m[2][j];
    return out;
}

[[nodiscard]] Rgb CpuAgx(Rgb color)
{
    constexpr float inset[3][3] = {{0.842479062253094f, 0.0423282422610123f, 0.0423756549057051f},
                                   {0.0784335999999992f, 0.878468636469772f, 0.0784336f},
                                   {0.0792237451477643f, 0.0791661274605434f, 0.879142973793104f}};
    constexpr float outset[3][3] = {
        {1.19687900512017f, -0.0528968517574562f, -0.0529716355144438f},
        {-0.0980208811401368f, 1.15190312990417f, -0.0980434501171241f},
        {-0.0990297440797205f, -0.0989611768448433f, 1.15107367264116f}};
    constexpr float minEv = -12.47393f;
    constexpr float maxEv = 4.026069f;

    for (auto& c : color)
        c = std::max(c, 1e-10f);
    Rgb v = MulRow(color, inset);
    for (auto& c : v)
    {
        c = (std::clamp(std::log2(c), minEv, maxEv) - minEv) / (maxEv - minEv);
        const float c2 = c * c;
        const float c4 = c2 * c2;
        c = 15.5f * c4 * c2 - 40.14f * c4 * c + 31.96f * c4 - 6.868f * c2 * c + 0.4298f * c2 +
            0.1191f * c - 0.00232f;
    }
    v = MulRow(v, outset);
    for (auto& c : v)
        c = std::pow(std::max(c, 0.0f), 2.2f);
    return v;
}

/// The pixel the tone map pass should write for an unlit albedo, worked out
/// on the CPU from the same curves the shader uses. The solid test texture
/// is linear, so its bytes reach the HDR target as they are.
[[nodiscard]] SagaTests::Render::Rgba8 ExpectedToneMapped(SagaTests::Render::Rgba8 albedo,
                                                          ToneMapper toneMapper,
                                                          float exposure)
{
    Rgb hdr{albedo.r / 255.0f * exposure,
            albedo.g / 255.0f * exposure,
            albedo.b / 255.0f * exposure};
    const Rgb ldr = toneMapper == ToneMapper::AgX ? CpuAgx(hdr) : CpuAces(hdr);
    const auto toByte = [](float c) {
        return static_cast<std::uint8_t>(std::lround(LinearToSrgb(c) * 255.0f));
    };
    return {toByte(ldr[0]), toByte(ldr[1]), toByte(ldr[2]), 255u};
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

TEST_F(DiligentEnvironmentGPU, ToneMapPassMatchesTheCurvesWorkedOutOnTheCpu)
{
    // The tone map runs as a render graph pass. This pins its output to the
    // curves themselves, so moving the pass again cannot shift a colour.
    constexpr SagaTests::Render::Rgba8 kAlbedo{200u, 120u, 40u, 255u};
    const auto scene = CreateQuad(405u, kAlbedo, EngineRender::OpaqueShadingModel::Unlit);
    const auto camera = SagaTests::Render::MakeCamera();

    struct Case
    {
        ToneMapper toneMapper;
        float exposure;
    };
    for (const Case c : {Case{ToneMapper::Aces, 1.0f},
                         Case{ToneMapper::Aces, 3.0f},
                         Case{ToneMapper::AgX, 1.0f},
                         Case{ToneMapper::AgX, 0.5f}})
    {
        auto view = MakeSingleDrawView(scene.mesh, scene.material);
        view.environment.post.toneMapper = c.toneMapper;
        view.environment.post.exposure = c.exposure;

        const auto capture = RenderAndCapture(camera, view);
        EXPECT_EQ(m_Backend.LastFrameDiagnostics().toneMapPassExecuted, 1u);
        const auto expected = ExpectedToneMapped(kAlbedo, c.toneMapper, c.exposure);
        const auto actual = SagaTests::Render::PixelAt(capture,
                                                       capture.width / 2u,
                                                       capture.height / 2u);
        EXPECT_TRUE(SagaTests::Render::ColorNear(actual, expected, 2))
            << "tone mapper " << static_cast<int>(c.toneMapper) << " exposure " << c.exposure
            << ": got " << int(actual.r) << "," << int(actual.g) << "," << int(actual.b)
            << " expected " << int(expected.r) << "," << int(expected.g) << "," << int(expected.b);
    }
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
    constexpr int kLights = static_cast<int>(kMaxLocalLightsPerView) + 4;
    for (int i = 0; i < kLights; ++i)
    {
        LocalLightData light{};
        light.position = {0.0f, 0.0f, 1.0f + static_cast<float>(i)};
        light.range = 2.0f;
        view.lighting.localLights.push_back(light);
    }

    (void)RenderAndCapture(SagaTests::Render::MakeCamera(), view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.localLightsUploaded, static_cast<std::uint32_t>(kMaxLocalLightsPerView));
    EXPECT_EQ(diag.localLightsDropped, 4u);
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
