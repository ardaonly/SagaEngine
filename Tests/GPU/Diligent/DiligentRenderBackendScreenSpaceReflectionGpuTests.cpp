// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendScreenSpaceReflectionGpuTests.cpp
/// @brief GPU tests for screen-space reflections: which presets trace and
///        at what size, that a mirror floor shows a cube where its mirror
///        image belongs, that a ray passing behind a cube shows what lies
///        beyond it and the mirrored cube ends where its underside belongs,
///        that rough surfaces and rays that find nothing keep
///        the reflections of the sky, that a clear coat over a rough floor
///        shows the cube, and that turning them off draws the frame drawn
///        before they existed.

#include "DiligentGpuTestFixture.h"

#include "SagaEngine/Math/Quat.h"
#include "SagaEngine/Render/Scene/RenderEnvironmentPresets.h"

#include <array>
#include <cstdint>
#include <vector>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;
namespace Quality = SagaEngine::Render::Quality;
using Quality::RenderQualityPreset;

namespace
{

[[nodiscard]] Quality::RenderQualitySettings HighWithReflections(bool enabled)
{
    auto settings = Quality::MakeRenderQualitySettings(RenderQualityPreset::High);
    settings.screenSpaceReflections.enabled = enabled;
    // Frames are compared one with another, so nothing may carry over from
    // the frame before: temporal anti-aliasing would.
    settings.antiAliasing.mode = Quality::AntiAliasingMode::Smaa;
    return settings;
}

[[nodiscard]] bool SameFrame(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
}

[[nodiscard]] bool Red(const SagaTests::Render::Rgba8& pixel)
{
    return pixel.r > pixel.g + 60 && pixel.r > pixel.b + 60;
}

/// Looking down at the floor from above and in front of the cube.
[[nodiscard]] Camera MakeFloorCamera(float aspect)
{
    Camera camera{};
    camera.position = {0.0f, 1.6f, 4.0f};
    camera.view = Math::Mat4::LookAtRH(camera.position, {0.0f, 0.2f, 0.0f}, {0.0f, 1.0f, 0.0f});
    camera.projection = Math::Mat4::PerspectiveRH_ZO(1.0472f, aspect, 0.1f, 100.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

} // namespace

class DiligentScreenSpaceReflectionGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Floor = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(10.0f, 0.0f));
        m_Cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset());
        const auto white = SagaTests::Render::SolidTexturePixels({255u, 255u, 255u, 255u});
        m_FloorTexture = m_Backend.CreateTexture(1u, 1u, white.data());
        m_Box = CreateSolidMaterial(952u, {220u, 30u, 30u, 255u}, &m_BoxTexture);
    }

    void TearDown() override
    {
        for (const auto material : m_Mirrors)
            m_Backend.DestroyMaterial(material);
        m_Backend.DestroyMaterial(m_Box);
        m_Backend.DestroyTexture(m_BoxTexture);
        m_Backend.DestroyTexture(m_FloorTexture);
        m_Backend.DestroyMesh(m_Cube);
        m_Backend.DestroyMesh(m_Floor);
        DiligentGPU::TearDown();
    }

    /// A metal floor of the given roughness, made once per roughness.
    [[nodiscard]] EngineRender::World::MaterialId Mirror(float roughness)
    {
        auto floor = SagaTests::Render::MakeMaterial(960u + static_cast<std::uint64_t>(
                                                                m_Mirrors.size()),
                                                     m_FloorTexture,
                                                     EngineRender::MaterialCullMode::None,
                                                     EngineRender::OpaqueShadingModel::LitPBR);
        floor.metallic = 1.0f;
        floor.roughness = roughness;
        m_Mirrors.push_back(m_Backend.CreateMaterial(floor));
        return m_Mirrors.back();
    }

    /// A floor of `floorMaterial` under the sky and, when `cube` is set, a
    /// bright red cube standing on it, or `lift` metres above it.
    [[nodiscard]] RenderView MakeView(EngineRender::World::MaterialId floorMaterial,
                                      bool cube,
                                      float lift = 0.0f) const
    {
        RenderView view{};
        DrawItem floor{};
        floor.mesh = m_Floor;
        floor.material = floorMaterial;
        // The quad faces +Z; laid down it faces up.
        floor.model = Math::Mat4::FromQuat(
            Math::Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, -1.5707963f));
        view.drawItems.push_back(floor);
        if (cube)
        {
            DrawItem box{};
            box.mesh = m_Cube;
            box.material = m_Box;
            box.model = Math::Mat4::FromTranslation({0.0f, 0.5f + lift, 0.0f});
            view.drawItems.push_back(box);
        }
        view.lighting.directionalEnabled = true;
        view.lighting.directional.direction = {-0.3f, -0.8f, -0.5f};
        view.environment = MakeOutdoorEnvironment();
        view.environment.fog.enabled = false;
        view.environment.post.bloomIntensity = 0.0f;
        view.environment.post.exposureMode = ExposureMode::Manual;
        return view;
    }

    RenderFrameCapture RenderWith(const Quality::RenderQualitySettings& settings,
                                  const RenderView& view)
    {
        m_Backend.SetQualitySettings(settings);
        return RenderAndCapture(MakeFloorCamera(float(kWidth) / float(kHeight)), view);
    }

    /// The pixel where the camera sees `world`.
    [[nodiscard]] static SagaTests::Render::Rgba8 PixelOf(const RenderFrameCapture& capture,
                                                          Math::Vec3 world)
    {
        return SagaTests::Render::PixelSeenAt(capture,
                                              MakeFloorCamera(float(kWidth) / float(kHeight)),
                                              world);
    }

    EngineRender::World::MeshId m_Floor = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MeshId m_Cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_Box = EngineRender::World::MaterialId::kInvalid;
    std::vector<EngineRender::World::MaterialId> m_Mirrors;
    EngineRender::TextureHandle m_FloorTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_BoxTexture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentScreenSpaceReflectionGPU, EveryPresetButLowTracesAtItsSize)
{
    constexpr std::array kPresets{
        RenderQualityPreset::Low,
        RenderQualityPreset::Medium,
        RenderQualityPreset::High,
        RenderQualityPreset::Ultra,
    };
    const auto mirror = Mirror(0.0f);
    for (const auto preset : kPresets)
    {
        SCOPED_TRACE(static_cast<int>(preset));
        (void)RenderWith(Quality::MakeRenderQualitySettings(preset), MakeView(mirror, true));
        const auto diag = m_Backend.LastFrameDiagnostics();
        const bool low = preset == RenderQualityPreset::Low;
        EXPECT_EQ(diag.reflectionInputsWritten, low ? 0u : 1u);
        EXPECT_EQ(diag.screenSpaceReflectionPassExecuted, low ? 0u : 1u);
        const std::uint32_t divisor = preset == RenderQualityPreset::Medium ? 2u : 1u;
        EXPECT_EQ(diag.screenSpaceReflectionWidth,
                  low ? 0u : (diag.sceneTargetWidth + divisor - 1u) / divisor);
        EXPECT_EQ(diag.screenSpaceReflectionHeight,
                  low ? 0u : (diag.sceneTargetHeight + divisor - 1u) / divisor);
    }
}

TEST_F(DiligentScreenSpaceReflectionGPU, AMirrorFloorShowsTheCubeWhereItsImageBelongs)
{
    const auto mirror = Mirror(0.0f);
    const auto without = RenderWith(HighWithReflections(false), MakeView(mirror, true));
    const auto with = RenderWith(HighWithReflections(true), MakeView(mirror, true));

    // The cube's front face mirrored in the floor, and beside it, where the
    // floor shows only the sky.
    const Math::Vec3 image{0.0f, -0.4f, 0.5f};
    const Math::Vec3 beside{1.6f, -0.4f, 0.5f};
    EXPECT_TRUE(Red(PixelOf(with, image)));
    EXPECT_FALSE(Red(PixelOf(without, image)));
    EXPECT_FALSE(Red(PixelOf(with, beside)));
    // The cube itself is the same.
    const Math::Vec3 face{0.0f, 0.5f, 0.5f};
    EXPECT_TRUE(SagaTests::Render::ColorNear(PixelOf(with, face), PixelOf(without, face), 1));
}

TEST_F(DiligentScreenSpaceReflectionGPU, ARayPassingBehindACubeShowsWhatIsBeyondIt)
{
    // A cube floats 0.6 m above the mirror floor. The mirror shows its image
    // from 0.6 m below the floor down, and between that and the floor the
    // gap under it, where rays pass beneath the cube and on behind it.
    const auto mirror = Mirror(0.0f);
    const auto with = RenderWith(HighWithReflections(true), MakeView(mirror, true, 0.6f));
    EXPECT_TRUE(Red(PixelOf(with, {0.0f, -1.1f, 0.5f})));
    for (const float y : {-0.15f, -0.3f, -0.45f})
        EXPECT_FALSE(Red(PixelOf(with, {0.0f, y, 0.5f}))) << "at " << y;
}

TEST_F(DiligentScreenSpaceReflectionGPU, TheMirroredCubeEndsWhereItsUndersideBelongs)
{
    // Up the mirror image of the floating cube, the red ends where the
    // image of its underside does: between the mirrored back and front
    // bottom edges, not up at the floor where rays that passed behind the
    // cube would carry it.
    const auto mirror = Mirror(0.0f);
    const auto with = RenderWith(HighWithReflections(true), MakeView(mirror, true, 0.6f));
    const auto camera = MakeFloorCamera(float(kWidth) / float(kHeight));
    const auto rowOf = [&](Math::Vec3 world) {
        const auto clip = camera.viewProj.TransformPointHomogeneous(world);
        return (0.5f - clip[1] / clip[3] * 0.5f) * float(with.height);
    };
    for (const float x : {-0.3f, -0.1f, 0.1f, 0.3f})
    {
        const auto clip = camera.viewProj.TransformPointHomogeneous({x, -0.6f, 0.5f});
        const auto column = static_cast<std::uint32_t>((clip[0] / clip[3] * 0.5f + 0.5f) *
                                                       float(with.width));
        const float front = rowOf({x, -0.6f, 0.5f});
        const float back = rowOf({x, -0.6f, -0.5f});
        // Up the column from inside the image, the topmost red row.
        int y = static_cast<int>(front) + 6;
        while (y > 0 &&
               Red(SagaTests::Render::PixelAt(with, column, static_cast<std::uint32_t>(y - 1))))
            --y;
        EXPECT_GE(float(y), back - 1.5f) << "at " << x;
        EXPECT_LE(float(y), front + 1.5f) << "at " << x;
    }
}

TEST_F(DiligentScreenSpaceReflectionGPU, AFloorRougherThanTheLimitKeepsItsFrame)
{
    const auto rough = Mirror(0.7f);
    const auto without = RenderWith(HighWithReflections(false), MakeView(rough, true));
    const auto with = RenderWith(HighWithReflections(true), MakeView(rough, true));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().screenSpaceReflectionPassExecuted, 1u);
    EXPECT_TRUE(SameFrame(without, with));
}

TEST_F(DiligentScreenSpaceReflectionGPU, AClearCoatOverARoughFloorShowsTheCube)
{
    // A rough dark floor shows no image of the cube; a smooth coat over it
    // does, traced on the coat.
    const std::array<std::uint8_t, 4> dark{40u, 40u, 40u, 255u};
    const auto texture = m_Backend.CreateTexture(1u, 1u, dark.data());
    auto floor = SagaTests::Render::MakeMaterial(990u,
                                                 texture,
                                                 EngineRender::MaterialCullMode::None,
                                                 EngineRender::OpaqueShadingModel::LitPBR);
    floor.roughness = 0.9f;
    const auto bare = m_Backend.CreateMaterial(floor);
    floor.materialId = 991u;
    floor.clearCoat = 1.0f;
    floor.clearCoatRoughness = 0.0f;
    const auto coated = m_Backend.CreateMaterial(floor);

    const Math::Vec3 image{0.0f, -0.4f, 0.5f};
    const auto redness = [](SagaTests::Render::Rgba8 pixel) { return int(pixel.r) - int(pixel.g); };
    const auto bareWith = PixelOf(RenderWith(HighWithReflections(true), MakeView(bare, true)),
                                  image);
    const auto coatedWithout = PixelOf(
        RenderWith(HighWithReflections(false), MakeView(coated, true)), image);
    const auto coatedWith = PixelOf(RenderWith(HighWithReflections(true), MakeView(coated, true)),
                                    image);
    EXPECT_LT(redness(bareWith), 0);
    EXPECT_LT(redness(coatedWithout), 0);
    EXPECT_GT(redness(coatedWith), redness(coatedWithout) + 12)
        << int(coatedWith.r) << " " << int(coatedWith.g);

    m_Backend.DestroyMaterial(bare);
    m_Backend.DestroyMaterial(coated);
    m_Backend.DestroyTexture(texture);
}

TEST_F(DiligentScreenSpaceReflectionGPU, RaysThatFindNothingKeepTheSkysReflection)
{
    // Every ray off the empty mirror floor leaves the screen or reaches the
    // sky, so the floor keeps the sky's reflection.
    const auto mirror = Mirror(0.0f);
    const auto without = RenderWith(HighWithReflections(false), MakeView(mirror, false));
    const auto with = RenderWith(HighWithReflections(true), MakeView(mirror, false));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().screenSpaceReflectionPassExecuted, 1u);
    EXPECT_TRUE(SameFrame(without, with));
}

TEST_F(DiligentScreenSpaceReflectionGPU, SwitchingOffAndBackOnDrawsTheSameFrame)
{
    const auto mirror = Mirror(0.0f);
    const auto first = RenderWith(HighWithReflections(true), MakeView(mirror, true));
    const auto off = RenderWith(HighWithReflections(false), MakeView(mirror, true));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().screenSpaceReflectionPassExecuted, 0u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().reflectionInputsWritten, 0u);
    const auto again = RenderWith(HighWithReflections(true), MakeView(mirror, true));
    EXPECT_TRUE(SameFrame(first, again));
    EXPECT_FALSE(SameFrame(first, off));
}

TEST_F(DiligentScreenSpaceReflectionGPU, WithoutToneMappingNothingRuns)
{
    auto view = MakeView(Mirror(0.0f), true);
    view.environment.post.toneMapper = ToneMapper::None;
    (void)RenderWith(HighWithReflections(true), view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().reflectionInputsWritten, 0u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().screenSpaceReflectionPassExecuted, 0u);
}
