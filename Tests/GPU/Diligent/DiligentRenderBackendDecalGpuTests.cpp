// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendDecalGpuTests.cpp
/// @brief Decals: a decal paints only what lies inside its box, and is lit
///        and shadowed as the surface under it; its picture shapes it and
///        its alpha cuts it; it sets the roughness and metalness it names;
///        surfaces turned away from it are left alone; a
///        later decal lies over an earlier one; a material can refuse them;
///        the quality's limit keeps the nearest; a view without clusters
///        still draws them; pictures are copied once; and without decals,
///        out of view or with the quality off the frame is the same.

#include "DiligentGpuTestFixture.h"

#include <SagaEngine/Math/Quat.h>
#include <cmath>
#include <vector>

namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;
namespace Quality = SagaEngine::Render::Quality;
using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
using SagaTests::Render::Rgba8;

namespace
{

/// A camera at `eye` looking at `target`, upright, as the fixture's.
[[nodiscard]] Camera CameraAt(Math::Vec3 eye, Math::Vec3 target)
{
    auto camera = SagaTests::Render::MakeCamera();
    camera.position = eye;
    camera.view = Math::Mat4::LookAtRH(eye, target, {0.0f, 1.0f, 0.0f});
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

[[nodiscard]] Camera AboveFloor()
{
    return CameraAt({0.0f, 6.0f, 4.0f}, {0.0f, 0.0f, 0.0f});
}

/// A decal lying on the floor around (x, 0, z), `size` metres square, cast
/// straight down; the picture's top points away from the camera.
[[nodiscard]] DecalData FloorDecal(float x, float z, float size, Rgba8 color)
{
    DecalData decal{};
    decal.transform = Math::Mat4::FromTranslation({x, 0.0f, z}) *
                      Math::Mat4::FromQuat(
                          Math::Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, -1.5707964f)) *
                      Math::Mat4::FromScale({size, size, 0.5f});
    decal.color[0] = color.r / 255.0f;
    decal.color[1] = color.g / 255.0f;
    decal.color[2] = color.b / 255.0f;
    decal.color[3] = color.a / 255.0f;
    return decal;
}

[[nodiscard]] bool SameFrame(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    return a.width == b.width && a.height == b.height && !a.pixels.empty() && a.pixels == b.pixels;
}

[[nodiscard]] Rgba8 Seen(const RenderFrameCapture& capture, const Camera& camera, Math::Vec3 at)
{
    return SagaTests::Render::PixelSeenAt(capture, camera, at);
}

[[nodiscard]] float LumSeen(const RenderFrameCapture& capture, const Camera& camera, Math::Vec3 at)
{
    return SagaTests::Render::Luminance(Seen(capture, camera, at));
}

constexpr Rgba8 kRed{220u, 30u, 30u, 255u};
constexpr Rgba8 kBlue{30u, 30u, 220u, 255u};

} // namespace

class DiligentDecalGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        if (!m_HasGPU)
            return;
        m_Cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset("DecalBox"));
        m_Grey = CreateSolidMaterial(880u, {128u, 128u, 128u, 255u}, &m_GreyTexture);
        m_Lit = CreateSolidMaterial(881u,
                                    {90u, 90u, 90u, 255u},
                                    &m_LitTexture,
                                    EngineRender::OpaqueShadingModel::LitDiffuse);
        auto refusing = SagaTests::Render::MakeMaterial(882u, m_GreyTexture);
        refusing.receivesDecals = false;
        m_Refusing = m_Backend.CreateMaterial(refusing);
        UseQuality(true);
    }

    void TearDown() override
    {
        if (m_HasGPU)
        {
            for (const auto material : {m_Grey, m_Lit, m_Refusing})
                m_Backend.DestroyMaterial(material);
            for (const auto texture : {m_GreyTexture, m_LitTexture})
                m_Backend.DestroyTexture(texture);
            m_Backend.DestroyMesh(m_Cube);
        }
        DiligentGPU::TearDown();
    }

    void UseQuality(bool enabled, std::uint32_t maxDecals = 128u)
    {
        auto settings = Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::High);
        settings.antiAliasing.mode = Quality::AntiAliasingMode::Smaa;
        settings.decals.enabled = enabled;
        settings.decals.maxDecals = maxDecals;
        m_Backend.SetQualitySettings(settings);
    }

    void AddBox(RenderView& view,
                Math::Vec3 centre,
                Math::Vec3 size,
                EngineRender::World::MaterialId material) const
    {
        DrawItem box{};
        box.mesh = m_Cube;
        box.material = material;
        box.model = Math::Mat4::FromTranslation(centre) * Math::Mat4::FromScale(size);
        view.drawItems.push_back(box);
    }

    /// A floor whose top is y = 0.
    [[nodiscard]] RenderView FloorView(EngineRender::World::MaterialId material) const
    {
        RenderView view{};
        AddBox(view, {0.0f, -0.5f, 0.0f}, {20.0f, 1.0f, 20.0f}, material);
        view.lighting.ambient.intensity = 1.0f;
        return view;
    }

    [[nodiscard]] EngineRender::TextureHandle HalfPicture()
    {
        // Left half white and solid, right half see-through.
        std::vector<std::uint8_t> pixels(8u * 8u * 4u, 255u);
        for (std::uint32_t y = 0; y < 8u; ++y)
            for (std::uint32_t x = 4u; x < 8u; ++x)
                pixels[(y * 8u + x) * 4u + 3u] = 0u;
        return m_Backend.CreateTexture(8u, 8u, pixels.data());
    }

    EngineRender::World::MeshId m_Cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_Grey = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId m_Lit = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId m_Refusing = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_GreyTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_LitTexture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentDecalGPU, ADecalPaintsOnlyWhatIsInsideItsBox)
{
    const auto camera = AboveFloor();
    const auto bare = RenderAndCapture(camera, FloorView(m_Grey));
    auto view = FloorView(m_Grey);
    view.decals.push_back(FloorDecal(1.0f, 0.0f, 1.0f, kRed));
    const auto painted = RenderAndCapture(camera, view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.decalsDrawn, 1u);
    EXPECT_EQ(diag.decalsDropped, 0u);
    EXPECT_EQ(diag.decalPicturesCopied, 0u);

    EXPECT_TRUE(SagaTests::Render::IsDominantRed(Seen(painted, camera, {1.0f, 0.0f, 0.0f})));
    EXPECT_TRUE(SagaTests::Render::IsDominantRed(Seen(painted, camera, {1.4f, 0.0f, 0.4f})));
    for (const Math::Vec3 at : {Math::Vec3{-1.0f, 0.0f, 0.0f},
                                Math::Vec3{1.0f, 0.0f, 0.7f},
                                Math::Vec3{1.7f, 0.0f, 0.0f}})
    {
        EXPECT_TRUE(
            SagaTests::Render::ColorNear(Seen(painted, camera, at), Seen(bare, camera, at), 1))
            << at.x << " " << at.z;
    }
    // Half its opacity, half its colour.
    view.decals[0].color[3] = 0.5f;
    const auto half = Seen(RenderAndCapture(camera, view), camera, {1.0f, 0.0f, 0.0f});
    const auto full = Seen(painted, camera, {1.0f, 0.0f, 0.0f});
    const auto none = Seen(bare, camera, {1.0f, 0.0f, 0.0f});
    EXPECT_GT(half.r, none.r);
    EXPECT_LT(half.r, full.r);
    EXPECT_GT(half.g, full.g);
}

TEST_F(DiligentDecalGPU, ItIsLitAndShadowedAsTheSurfaceUnderIt)
{
    const auto camera = CameraAt({0.0f, 1.5f, 5.0f}, {0.0f, 0.0f, 0.0f});
    auto view = FloorView(m_Lit);
    view.lighting.ambient.intensity = 0.15f;
    view.lighting.directionalEnabled = true;
    view.lighting.shadowsEnabled = true;
    view.lighting.directional.direction = {0.0f, -1.0f, 0.0f};
    view.lighting.directional.intensity = 0.6f;
    // A roof over the decal's left half, out of the camera's way.
    AddBox(view, {-1.0f, 1.0f, 0.0f}, {2.0f, 0.1f, 3.0f}, m_Lit);
    view.decals.push_back(FloorDecal(0.0f, 0.0f, 1.6f, {200u, 200u, 200u, 255u}));
    const Math::Vec3 sunny{0.5f, 0.0f, 0.0f};
    const Math::Vec3 shaded{-0.5f, 0.0f, 0.0f};
    const auto lit = RenderAndCapture(camera, view);
    EXPECT_GT(LumSeen(lit, camera, sunny), LumSeen(lit, camera, shaded) + 30.0f);

    // In the shadow it looks as it does without the sun.
    auto noSun = view;
    noSun.lighting.directionalEnabled = false;
    const auto dark = RenderAndCapture(camera, noSun);
    EXPECT_NEAR(LumSeen(lit, camera, shaded), LumSeen(dark, camera, shaded), 4.0f);
    // A white decal brightens the grey floor it lies on, by its own light.
    auto bare = view;
    bare.decals.clear();
    EXPECT_GT(LumSeen(lit, camera, sunny),
              LumSeen(RenderAndCapture(camera, bare), camera, sunny) + 15.0f);
}

TEST_F(DiligentDecalGPU, ItsPictureShapesItAndItsAlphaCutsIt)
{
    const auto camera = AboveFloor();
    const auto bare = RenderAndCapture(camera, FloorView(m_Grey));
    const auto picture = HalfPicture();
    auto view = FloorView(m_Grey);
    auto decal = FloorDecal(0.0f, 0.0f, 2.0f, {40u, 220u, 40u, 255u});
    decal.texture = picture;
    view.decals.push_back(decal);
    const auto drawn = RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().decalPicturesCopied, 1u);
    EXPECT_TRUE(SagaTests::Render::IsDominantGreen(Seen(drawn, camera, {-0.5f, 0.0f, 0.0f})));
    EXPECT_TRUE(SagaTests::Render::ColorNear(
        Seen(drawn, camera, {0.5f, 0.0f, 0.0f}), Seen(bare, camera, {0.5f, 0.0f, 0.0f}), 1));

    // The picture is kept: the next frame copies nothing.
    (void)RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().decalPicturesCopied, 0u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().decalsDrawn, 1u);

    // A picture that is gone is not drawn; a new one is copied.
    m_Backend.DestroyTexture(picture);
    (void)RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().decalsDrawn, 0u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().decalsDropped, 1u);
    const auto again = HalfPicture();
    view.decals[0].texture = again;
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera, view), drawn));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().decalPicturesCopied, 1u);
    m_Backend.DestroyTexture(again);
}

TEST_F(DiligentDecalGPU, ItSetsTheRoughnessAndMetalnessItNames)
{
    // A glossy floor showing the sun's highlight where the camera looks.
    auto glossy = SagaTests::Render::MakeMaterial(883u,
                                                  m_GreyTexture,
                                                  EngineRender::MaterialCullMode::Back,
                                                  EngineRender::OpaqueShadingModel::LitPBR);
    glossy.roughness = 0.15f;
    const auto floor = m_Backend.CreateMaterial(glossy);
    const auto camera = AboveFloor();
    auto view = FloorView(floor);
    view.lighting.ambient.intensity = 0.1f;
    view.lighting.directionalEnabled = true;
    view.lighting.directional.direction = Math::Vec3{0.0f, -6.0f, 4.0f}.Normalized();
    view.lighting.directional.intensity = 1.0f;
    const Math::Vec3 at{0.0f, 0.0f, 0.0f};
    const auto plain = RenderAndCapture(camera, view);
    const float shine = LumSeen(plain, camera, at);
    // Away from the highlight the floor shows its diffuse light.
    const Math::Vec3 aside{0.8f, 0.0f, -0.8f};
    const float matte = LumSeen(plain, camera, aside);

    // Its colour is the floor's, so only what it sets changes the floor.
    auto decal = FloorDecal(0.0f, 0.0f, 2.0f, {128u, 128u, 128u, 255u});
    view.decals = {decal};
    EXPECT_NEAR(LumSeen(RenderAndCapture(camera, view), camera, at), shine, 2.0f);
    view.decals[0].roughness = 1.0f;
    EXPECT_LT(LumSeen(RenderAndCapture(camera, view), camera, at), shine - 20.0f);
    view.decals[0].roughness = -1.0f;
    view.decals[0].metallic = 1.0f;
    EXPECT_GT(std::abs(LumSeen(RenderAndCapture(camera, view), camera, aside) - matte), 10.0f);
    m_Backend.DestroyMaterial(floor);
}

TEST_F(DiligentDecalGPU, SurfacesTurnedAwayAreLeftAlone)
{
    const auto camera = CameraAt({-3.0f, 1.0f, 0.0f}, {0.6f, 0.1f, 0.0f});
    auto view = FloorView(m_Grey);
    // A wall standing in the decal's box, its faces across the cast.
    AddBox(view, {0.6f, 0.5f, 0.0f}, {0.1f, 1.0f, 1.0f}, m_Grey);
    const auto bare = RenderAndCapture(camera, view);
    view.decals.push_back(FloorDecal(0.0f, 0.0f, 2.0f, kRed));
    const auto painted = RenderAndCapture(camera, view);
    const Math::Vec3 wall{0.55f, 0.18f, 0.0f};
    EXPECT_TRUE(
        SagaTests::Render::ColorNear(Seen(painted, camera, wall), Seen(bare, camera, wall), 1));
    EXPECT_TRUE(SagaTests::Render::IsDominantRed(Seen(painted, camera, {-0.4f, 0.0f, 0.0f})));
    // With the fade below the wall's angle it is painted too.
    view.decals[0].angleFade = -0.5f;
    EXPECT_TRUE(
        SagaTests::Render::IsDominantRed(Seen(RenderAndCapture(camera, view), camera, wall)));
}

TEST_F(DiligentDecalGPU, ALaterDecalLiesOverAnEarlierOne)
{
    const auto camera = AboveFloor();
    auto view = FloorView(m_Grey);
    view.decals = {FloorDecal(0.0f, 0.0f, 1.0f, kRed), FloorDecal(0.3f, 0.0f, 1.0f, kBlue)};
    const auto redFirst = RenderAndCapture(camera, view);
    const Math::Vec3 both{0.15f, 0.0f, 0.0f};
    EXPECT_TRUE(SagaTests::Render::IsDominantBlue(Seen(redFirst, camera, both)));
    EXPECT_TRUE(SagaTests::Render::IsDominantRed(Seen(redFirst, camera, {-0.4f, 0.0f, 0.0f})));
    std::swap(view.decals[0], view.decals[1]);
    EXPECT_TRUE(
        SagaTests::Render::IsDominantRed(Seen(RenderAndCapture(camera, view), camera, both)));
}

TEST_F(DiligentDecalGPU, AMaterialCanRefuseThem)
{
    const auto camera = AboveFloor();
    const auto bare = RenderAndCapture(camera, FloorView(m_Refusing));
    auto view = FloorView(m_Refusing);
    view.decals.push_back(FloorDecal(0.0f, 0.0f, 2.0f, kRed));
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera, view), bare));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().decalsDrawn, 1u);
}

TEST_F(DiligentDecalGPU, TheLimitKeepsTheNearest)
{
    const auto camera = AboveFloor();
    auto view = FloorView(m_Grey);
    view.decals = {FloorDecal(0.0f, -3.0f, 0.8f, kRed),
                   FloorDecal(-1.0f, 2.0f, 0.8f, kRed),
                   FloorDecal(1.0f, 2.0f, 0.8f, kBlue)};
    UseQuality(true, 2u);
    const auto kept = RenderAndCapture(camera, view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.decalsDrawn, 2u);
    EXPECT_EQ(diag.decalsDropped, 1u);
    EXPECT_FALSE(SagaTests::Render::IsDominantRed(Seen(kept, camera, {0.0f, 0.0f, -3.0f})));
    EXPECT_TRUE(SagaTests::Render::IsDominantRed(Seen(kept, camera, {-1.0f, 0.0f, 2.0f})));
    EXPECT_TRUE(SagaTests::Render::IsDominantBlue(Seen(kept, camera, {1.0f, 0.0f, 2.0f})));
}

TEST_F(DiligentDecalGPU, AViewWithoutClustersStillDrawsThem)
{
    Camera camera{};
    camera.position = {0.0f, 10.0f, 0.0f};
    camera.view = Math::Mat4::LookAtRH(camera.position, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
    camera.projection = Math::Mat4::OrthoRH_ZO(-4.0f, 4.0f, -3.0f, 3.0f, 0.1f, 50.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    auto view = FloorView(m_Grey);
    view.decals = {FloorDecal(1.0f, 0.0f, 1.0f, kRed), FloorDecal(-1.0f, 0.0f, 1.0f, kBlue)};
    const auto drawn = RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().localLightClustersBuilt, 0u);
    EXPECT_TRUE(SagaTests::Render::IsDominantRed(Seen(drawn, camera, {1.0f, 0.0f, 0.0f})));
    EXPECT_TRUE(SagaTests::Render::IsDominantBlue(Seen(drawn, camera, {-1.0f, 0.0f, 0.0f})));
}

TEST_F(DiligentDecalGPU, WithoutDecalsInViewOrTheQualityTheFrameIsTheSame)
{
    const auto camera = AboveFloor();
    const auto bare = RenderAndCapture(camera, FloorView(m_Grey));
    auto view = FloorView(m_Grey);
    // Behind the camera.
    view.decals.push_back(FloorDecal(0.0f, 12.0f, 1.0f, kRed));
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera, view), bare));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().decalsDrawn, 0u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().localLightPassExecuted, 0u);

    view.decals = {FloorDecal(0.0f, 0.0f, 2.0f, kRed)};
    UseQuality(false);
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera, view), bare));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().decalsDrawn, 0u);
    UseQuality(true);
    EXPECT_FALSE(SameFrame(RenderAndCapture(camera, view), bare));
    // A decal of no opacity is left out.
    view.decals[0].color[3] = 0.0f;
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera, view), bare));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().decalsDropped, 1u);
}
