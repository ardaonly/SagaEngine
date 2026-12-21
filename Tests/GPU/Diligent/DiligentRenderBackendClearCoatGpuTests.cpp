// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendClearCoatGpuTests.cpp
/// @brief GPU tests for the clear coat: a coat of zero, or one on a surface
///        without PBR shading, changes nothing; a smooth coat puts a sharp
///        highlight over a rough surface and a rougher one a wider, dimmer
///        one; it follows the mesh's normal, not the normal map; and it
///        reflects much more of the sky at a grazing angle than head on,
///        taking that light from the surface under it.

#include "DiligentGpuTestFixture.h"

#include "SagaEngine/Render/Scene/RenderEnvironmentPresets.h"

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

[[nodiscard]] bool SameFrame(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
}

[[nodiscard]] float Light(const RenderFrameCapture& capture, std::uint32_t x, std::uint32_t y)
{
    return SagaTests::Render::Luminance(SagaTests::Render::PixelAt(capture, x, y));
}

/// Looking down at the floor from a metre and a half up, towards -Z.
[[nodiscard]] Camera LowOverTheFloor(float aspect)
{
    Camera camera{};
    camera.position = {0.0f, 0.5f, 3.0f};
    camera.view = Math::Mat4::LookAtRH(camera.position, {0.0f, 0.0f, -6.0f}, {0.0f, 1.0f, 0.0f});
    camera.projection = Math::Mat4::PerspectiveRH_ZO(1.0472f, aspect, 0.1f, 100.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

} // namespace

class DiligentClearCoatGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Quad = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(30.0f, 0.0f));
        const std::array<std::uint8_t, 4> red{120u, 20u, 20u, 255u};
        m_RedTexture = m_Backend.CreateTexture(1u, 1u, red.data());
        const std::array<std::uint8_t, 4> white{230u, 230u, 230u, 255u};
        m_WhiteTexture = m_Backend.CreateTexture(1u, 1u, white.data());
        const std::array<std::uint8_t, 4> black{0u, 0u, 0u, 255u};
        m_BlackTexture = m_Backend.CreateTexture(1u, 1u, black.data());
        // A normal map that tips every normal well to the side.
        const std::array<std::uint8_t, 4> tipped{220u, 128u, 180u, 255u};
        m_TippedTexture = m_Backend.CreateTexture(1u, 1u, tipped.data());
        auto settings = Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::High);
        settings.antiAliasing.mode = Quality::AntiAliasingMode::Off;
        settings.bloom.enabled = false;
        settings.screenSpaceReflections.enabled = false;
        settings.ambientOcclusion.enabled = false;
        m_Backend.SetQualitySettings(settings);
    }

    void TearDown() override
    {
        for (const auto material : m_Materials)
            m_Backend.DestroyMaterial(material);
        m_Backend.DestroyTexture(m_RedTexture);
        m_Backend.DestroyTexture(m_WhiteTexture);
        m_Backend.DestroyTexture(m_BlackTexture);
        m_Backend.DestroyTexture(m_TippedTexture);
        m_Backend.DestroyMesh(m_Quad);
        DiligentGPU::TearDown();
    }

    /// A rough red surface with a coat of `coat` and `coatRoughness`, or
    /// one of `colour` in its place.
    [[nodiscard]] EngineRender::World::MaterialId Red(
        float coat,
        float coatRoughness = 0.1f,
        EngineRender::OpaqueShadingModel model = EngineRender::OpaqueShadingModel::LitPBR,
        bool tipped = false,
        EngineRender::TextureHandle colour = EngineRender::TextureHandle::kInvalid)
    {
        auto material = SagaTests::Render::MakeMaterial(
            890u + m_Materials.size(),
            colour != EngineRender::TextureHandle::kInvalid ? colour : m_RedTexture,
            EngineRender::MaterialCullMode::None,
            model);
        material.roughness = 0.9f;
        material.clearCoat = coat;
        material.clearCoatRoughness = coatRoughness;
        if (tipped)
            material.textures[static_cast<std::size_t>(EngineRender::MaterialTextureSlot::Normal)] =
                m_TippedTexture;
        m_Materials.push_back(m_Backend.CreateMaterial(material));
        return m_Materials.back();
    }

    /// The surface facing the camera head on, lit by a sun behind the
    /// camera, so the sun's highlight lies in the middle of the frame.
    [[nodiscard]] RenderFrameCapture HeadOn(EngineRender::World::MaterialId material)
    {
        RenderView view{};
        DrawItem wall{};
        wall.mesh = m_Quad;
        wall.material = material;
        view.drawItems.push_back(wall);
        view.lighting.directionalEnabled = true;
        view.lighting.directional.direction = {0.0f, 0.0f, -1.0f};
        view.lighting.directional.intensity = 1.0f;
        view.environment.post.toneMapper = ToneMapper::Aces;
        view.environment.post.exposure = 0.6f;
        return RenderAndCapture(SagaTests::Render::MakeCamera(), view);
    }

    /// The surface as a floor under the outdoor sky, without the sun:
    /// near the bottom of the frame seen steeply, far off at a grazing
    /// angle.
    [[nodiscard]] RenderFrameCapture Floor(EngineRender::World::MaterialId material)
    {
        RenderView view{};
        DrawItem floor{};
        floor.mesh = m_Quad;
        floor.material = material;
        floor.model = Math::Mat4::FromQuat(
            Math::Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, -1.5707963f));
        view.drawItems.push_back(floor);
        view.environment = MakeOutdoorEnvironment();
        view.environment.fog.enabled = false;
        view.environment.post.bloomIntensity = 0.0f;
        view.environment.post.exposureMode = ExposureMode::Manual;
        view.lighting.directionalEnabled = false;
        return RenderAndCapture(LowOverTheFloor(float(kWidth) / float(kHeight)), view);
    }

    EngineRender::World::MeshId m_Quad = EngineRender::World::MeshId::kInvalid;
    EngineRender::TextureHandle m_RedTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_WhiteTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_BlackTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_TippedTexture = EngineRender::TextureHandle::kInvalid;
    std::vector<EngineRender::World::MaterialId> m_Materials;
};

TEST_F(DiligentClearCoatGPU, NoCoatOrACoatWithoutPbrShadingChangesNothing)
{
    EXPECT_TRUE(SameFrame(HeadOn(Red(0.0f)), HeadOn(Red(0.0f, 0.5f))));
    EXPECT_TRUE(SameFrame(Floor(Red(0.0f)), Floor(Red(0.0f, 0.5f))));
    for (const auto model :
         {EngineRender::OpaqueShadingModel::LitDiffuse, EngineRender::OpaqueShadingModel::Unlit})
    {
        SCOPED_TRACE(static_cast<int>(model));
        EXPECT_TRUE(SameFrame(HeadOn(Red(1.0f, 0.1f, model)), HeadOn(Red(0.0f, 0.1f, model))));
    }
}

TEST_F(DiligentClearCoatGPU, ASmoothCoatPutsASharpHighlightOverARoughSurface)
{
    const auto bare = HeadOn(Red(0.0f));
    const auto smooth = HeadOn(Red(1.0f, 0.1f));
    const auto rough = HeadOn(Red(1.0f, 0.5f));
    const std::uint32_t cx = kWidth / 2u;
    const std::uint32_t cy = kHeight / 2u;

    // In the middle the sun's highlight: bright on the smooth coat, less
    // on the rough one, and the rough surface alone shows little.
    const float bareMiddle = Light(bare, cx, cy);
    const float smoothMiddle = Light(smooth, cx, cy);
    const float roughMiddle = Light(rough, cx, cy);
    EXPECT_GT(smoothMiddle, bareMiddle + 60.0f) << smoothMiddle << " vs " << bareMiddle;
    EXPECT_GT(roughMiddle, bareMiddle + 10.0f) << roughMiddle;
    EXPECT_LT(roughMiddle, smoothMiddle - 30.0f) << roughMiddle;

    // Off to the side the smooth coat's highlight has gone, and the coat
    // only takes its small share of the light; the rough coat's spreads
    // further.
    const std::uint32_t side = cx + kWidth / 4u;
    const float bareSide = Light(bare, side, cy);
    EXPECT_NEAR(Light(smooth, side, cy), bareSide, 4.0f);
    EXPECT_GT(Light(rough, side, cy), Light(smooth, side, cy) + 3.0f);
}

TEST_F(DiligentClearCoatGPU, TheCoatFollowsTheMeshNotTheNormalMap)
{
    // The normal map tips the surface's normals aside, which moves the
    // rough surface's light, while the coat's highlight stays in the
    // middle, where the mesh faces the sun.
    const auto bare = HeadOn(Red(0.0f, 0.1f, EngineRender::OpaqueShadingModel::LitPBR, true));
    const auto coated = HeadOn(Red(1.0f, 0.1f, EngineRender::OpaqueShadingModel::LitPBR, true));
    const auto flat = HeadOn(Red(0.0f));
    const std::uint32_t cx = kWidth / 2u;
    const std::uint32_t cy = kHeight / 2u;
    EXPECT_GT(std::abs(Light(bare, cx, cy) - Light(flat, cx, cy)), 3.0f);
    EXPECT_GT(Light(coated, cx, cy), Light(bare, cx, cy) + 60.0f);
}

TEST_F(DiligentClearCoatGPU, ItReflectsMoreSkyAtAGrazingAngleThanHeadOn)
{
    const auto bare = Floor(Red(0.0f));
    const auto coated = Floor(Red(1.0f, 0.05f));
    const std::uint32_t cx = kWidth / 2u;
    // Near the bottom the floor is seen steeply, near the horizon at a
    // grazing angle; find the horizon as the last floor row from the
    // bottom that the bare floor keeps red.
    std::uint32_t horizon = kHeight - 1u;
    while (horizon > 0u)
    {
        const auto pixel = SagaTests::Render::PixelAt(bare, cx, horizon - 1u);
        if (pixel.r < pixel.b + 10)
            break;
        --horizon;
    }
    ASSERT_LT(horizon + 20u, kHeight);
    const float steep = Light(coated, cx, kHeight - 3u) - Light(bare, cx, kHeight - 3u);
    const float grazing = Light(coated, cx, horizon + 3u) - Light(bare, cx, horizon + 3u);
    EXPECT_GT(steep, 0.0f);
    EXPECT_GT(grazing, 3.0f * steep + 10.0f) << grazing << " vs " << steep;

    // What the coat reflects it takes from the surface under it, so at a
    // grazing angle the red under it shows much less.
    const auto redness = [](SagaTests::Render::Rgba8 pixel) {
        return float(int(pixel.r) - int(pixel.g));
    };
    const float bareRed = redness(SagaTests::Render::PixelAt(bare, cx, horizon + 3u));
    const float coatedRed = redness(SagaTests::Render::PixelAt(coated, cx, horizon + 3u));
    ASSERT_GT(bareRed, 20.0f);
    EXPECT_LT(coatedRed, 0.6f * bareRed) << coatedRed << " vs " << bareRed;

    // Over black the coat shows only its reflection; over white it adds
    // far less, since it dims the white under it by as much as it
    // reflects.
    const auto onto = [&](EngineRender::TextureHandle colour) {
        const auto lit = EngineRender::OpaqueShadingModel::LitPBR;
        return Light(Floor(Red(1.0f, 0.05f, lit, false, colour)), cx, horizon + 3u) -
               Light(Floor(Red(0.0f, 0.05f, lit, false, colour)), cx, horizon + 3u);
    };
    const float overBlack = onto(m_BlackTexture);
    const float overWhite = onto(m_WhiteTexture);
    EXPECT_LT(overWhite, 0.25f * overBlack) << overWhite << " vs " << overBlack;
}
