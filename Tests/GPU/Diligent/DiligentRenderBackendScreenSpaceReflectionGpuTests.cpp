// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendScreenSpaceReflectionGpuTests.cpp
/// @brief GPU tests for screen-space reflections: which presets trace and
///        at what size, that a mirror floor shows a cube where its mirror
///        image belongs, that rough surfaces and rays that find nothing keep
///        the reflections of the sky, and that turning them off draws the
///        frame drawn before they existed.

#include "DiligentGpuTestFixture.h"

#include "SagaEngine/Math/Quat.h"
#include "SagaEngine/Render/Scene/RenderEnvironmentPresets.h"

#include <array>
#include <cmath>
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
    /// bright red cube standing on it.
    [[nodiscard]] RenderView MakeView(EngineRender::World::MaterialId floorMaterial,
                                      bool cube) const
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
            box.model = Math::Mat4::FromTranslation({0.0f, 0.5f, 0.0f});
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
        const auto camera = MakeFloorCamera(float(kWidth) / float(kHeight));
        const auto& m = camera.viewProj;
        std::array<float, 4> clip{};
        for (int row = 0; row < 4; ++row)
            clip[row] = m.At(row, 0) * world.x + m.At(row, 1) * world.y + m.At(row, 2) * world.z +
                        m.At(row, 3);
        const float x = (clip[0] / clip[3] * 0.5f + 0.5f) * float(capture.width);
        const float y = (0.5f - clip[1] / clip[3] * 0.5f) * float(capture.height);
        return SagaTests::Render::PixelAt(capture,
                                          static_cast<std::uint32_t>(x),
                                          static_cast<std::uint32_t>(y));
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

TEST_F(DiligentScreenSpaceReflectionGPU, AFloorRougherThanTheLimitKeepsItsFrame)
{
    const auto rough = Mirror(0.7f);
    const auto without = RenderWith(HighWithReflections(false), MakeView(rough, true));
    const auto with = RenderWith(HighWithReflections(true), MakeView(rough, true));
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().screenSpaceReflectionPassExecuted, 1u);
    EXPECT_TRUE(SameFrame(without, with));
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
