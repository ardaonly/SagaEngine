// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendProbeGpuTests.cpp
/// @brief GPU tests for the reflection probe: a mirror shows the walls
///        behind the camera the right way round, the probe is drawn again
///        only after a change, and past its box the sky comes back.

#include "DiligentGpuTestFixture.h"

#include "SagaEngine/Math/Quat.h"

#include <array>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;
namespace Quality = SagaEngine::Render::Quality;

namespace
{

constexpr float kDegrees = 3.14159265f / 180.0f;
constexpr std::uint32_t kOffset = 25u; ///< Pixels from the mirror's centre.

/// The wall behind the camera, in four coloured quarters as the camera
/// would see them if it turned round: red top left, green top right, blue
/// bottom left and white bottom right, seen from the mirror.
struct Quarter
{
    float x;
    float y;
    SagaTests::Render::Rgba8 color;
};
constexpr std::array<Quarter, 4> kQuarters{{
    {-2.0f, 2.0f, {255u, 0u, 0u, 255u}},
    {2.0f, 2.0f, {0u, 255u, 0u, 255u}},
    {-2.0f, -2.0f, {0u, 0u, 255u, 255u}},
    {2.0f, -2.0f, {255u, 255u, 255u, 255u}},
}};
constexpr float kWallZ = 4.0f;

[[nodiscard]] bool Dominant(const SagaTests::Render::Rgba8& got,
                            const SagaTests::Render::Rgba8& want)
{
    // Each channel the quarter has must be bright, and each it lacks dark.
    const auto check = [](std::uint8_t value, std::uint8_t expected) {
        return expected > 128u ? value > 110u : value < 70u;
    };
    return check(got.r, want.r) && check(got.g, want.g) && check(got.b, want.b);
}

} // namespace

class DiligentProbeGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Mirror.mesh = m_Backend.CreateMesh(SagaTests::Render::BuildQuadMeshAsset(1.0f, 0.0f));
        const auto white = SagaTests::Render::SolidTexturePixels({255u, 255u, 255u, 255u});
        m_Mirror.texture = m_Backend.CreateTexture(1u, 1u, white.data());
        auto mirror = SagaTests::Render::MakeMaterial(530u,
                                                      m_Mirror.texture,
                                                      EngineRender::MaterialCullMode::None,
                                                      EngineRender::OpaqueShadingModel::LitPBR);
        mirror.metallic = 1.0f;
        mirror.roughness = 0.0f;
        m_Mirror.material = m_Backend.CreateMaterial(mirror);
        ASSERT_NE(m_Mirror.material, EngineRender::World::MaterialId::kInvalid);

        for (std::size_t i = 0; i < kQuarters.size(); ++i)
        {
            const auto pixels = SagaTests::Render::SolidTexturePixels(kQuarters[i].color);
            m_Walls[i].texture = m_Backend.CreateTexture(1u, 1u, pixels.data());
            // Back faces are culled, so the probe's mirrored faces must
            // turn the culling round to see them at all.
            m_Walls[i].material = m_Backend.CreateMaterial(SagaTests::Render::MakeMaterial(
                531u + i, m_Walls[i].texture, EngineRender::MaterialCullMode::Back));
            ASSERT_NE(m_Walls[i].material, EngineRender::World::MaterialId::kInvalid);
        }
    }

    void TearDown() override
    {
        for (auto& wall : m_Walls)
        {
            m_Backend.DestroyMaterial(wall.material);
            m_Backend.DestroyTexture(wall.texture);
        }
        m_Backend.DestroyMaterial(m_Mirror.material);
        m_Backend.DestroyTexture(m_Mirror.texture);
        m_Backend.DestroyMesh(m_Mirror.mesh);
        DiligentGPU::TearDown();
    }

    /// A mirror facing the camera, the coloured wall behind the camera for
    /// the probe only, and a probe between them in a box that ends at the
    /// wall.
    [[nodiscard]] RenderView ProbeView()
    {
        auto view = MakeSingleDrawView(m_Mirror.mesh, m_Mirror.material);
        view.environment.sky.enabled = true;
        view.environment.sky.zenithColor = {0.10f, 0.20f, 0.90f};
        view.environment.sky.horizonColor = {0.20f, 0.80f, 0.20f};
        view.environment.sky.groundColor = {0.90f, 0.15f, 0.10f};
        view.lighting.ambient.intensity = 0.0f;

        // Facing -Z, towards the mirror.
        const auto turned = Math::Mat4::FromQuat(
            Math::Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, 180.0f * kDegrees));
        for (std::size_t i = 0; i < kQuarters.size(); ++i)
        {
            DrawItem wall{};
            wall.mesh = m_Mirror.mesh;
            wall.material = m_Walls[i].material;
            wall.model = Math::Mat4::FromTranslation({kQuarters[i].x, kQuarters[i].y, kWallZ}) *
                         turned * Math::Mat4::FromScale({2.0f, 2.0f, 1.0f});
            view.probeDrawItems.push_back(wall);
        }
        auto& probe = view.environment.probe;
        probe.enabled = true;
        probe.position = {0.0f, 0.0f, 1.5f};
        probe.boxMin = {-4.0f, -4.0f, -1.0f};
        probe.boxMax = {4.0f, 4.0f, kWallZ};
        probe.revision = 1u;
        return view;
    }

    [[nodiscard]] static SagaTests::Render::Rgba8 At(const RenderFrameCapture& capture,
                                                     int dx,
                                                     int dy)
    {
        return SagaTests::Render::PixelAt(capture,
                                          static_cast<std::uint32_t>(int(kWidth / 2u) + dx),
                                          static_cast<std::uint32_t>(int(kHeight / 2u) + dy));
    }

    struct Surface
    {
        EngineRender::World::MeshId mesh = EngineRender::World::MeshId::kInvalid;
        EngineRender::TextureHandle texture = EngineRender::TextureHandle::kInvalid;
        EngineRender::World::MaterialId material = EngineRender::World::MaterialId::kInvalid;
    };
    Surface m_Mirror;
    std::array<Surface, kQuarters.size()> m_Walls{};
};

TEST_F(DiligentProbeGPU, AMirrorShowsTheWallBehindTheCameraTheRightWayRound)
{
    const auto capture = RenderAndCapture(SagaTests::Render::MakeCamera(), ProbeView());
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().reflectionProbeUpdates, 1u);
    // Up on the screen is +Y; a mirror keeps left and right as they are.
    const int offsets[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    for (std::size_t i = 0; i < kQuarters.size(); ++i)
    {
        const auto pixel = At(capture,
                              offsets[i][0] * static_cast<int>(kOffset),
                              offsets[i][1] * static_cast<int>(kOffset));
        EXPECT_TRUE(Dominant(pixel, kQuarters[i].color))
            << "quarter " << i << ": got " << int(pixel.r) << "," << int(pixel.g) << ","
            << int(pixel.b);
    }
}

TEST_F(DiligentProbeGPU, WithoutTheProbeTheMirrorShowsTheSky)
{
    auto view = ProbeView();
    view.environment.probe.enabled = false;
    const auto sky = At(RenderAndCapture(SagaTests::Render::MakeCamera(), view), 0, 0);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().reflectionProbeUpdates, 0u);
    // The mirror faces the horizon, which this sky makes green.
    EXPECT_GT(sky.g, sky.r);
    EXPECT_GT(sky.g, sky.b);
}

TEST_F(DiligentProbeGPU, TheProbeIsDrawnAgainOnlyAfterAChange)
{
    const auto camera = SagaTests::Render::MakeCamera();
    auto view = ProbeView();
    const auto drawn = [&] {
        (void)RenderAndCapture(camera, view);
        return m_Backend.LastFrameDiagnostics().reflectionProbeUpdates;
    };

    EXPECT_EQ(drawn(), 1u);
    const auto& diagnostics = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diagnostics.reflectionProbeDrawCalls, 6u * kQuarters.size());
    EXPECT_EQ(diagnostics.mainPassDrawCalls, 1u); // the camera's mirror only

    // The list is given once; the backend keeps it.
    view.probeDrawItems.clear();
    EXPECT_EQ(drawn(), 0u);
    view.environment.probe.blendDistance = 3.0f;
    EXPECT_EQ(drawn(), 0u);

    ++view.environment.probe.revision;
    EXPECT_EQ(drawn(), 1u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().reflectionProbeDrawCalls, 6u * kQuarters.size());
    view.environment.probe.position.y = 0.5f;
    EXPECT_EQ(drawn(), 1u);
    view.environment.probe.boxMax.x = 5.0f;
    EXPECT_EQ(drawn(), 1u);
    view.environment.sky.zenithColor = {0.3f, 0.3f, 0.9f};
    EXPECT_EQ(drawn(), 1u);
    EXPECT_EQ(drawn(), 0u);

    // Low quality turns the probe off; the sky's maps stay.
    m_Backend.SetQualitySettings(
        Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::Low));
    EXPECT_EQ(drawn(), 0u);
    m_Backend.SetQualitySettings(
        Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::Medium));
    EXPECT_EQ(drawn(), 1u);
}

TEST_F(DiligentProbeGPU, PastTheBlendDistanceTheSkyComesBack)
{
    const auto camera = SagaTests::Render::MakeCamera();
    auto view = ProbeView();
    view.environment.probe.enabled = false;
    const auto sky = At(RenderAndCapture(camera, view), 0, 0);

    // The mirror at z = 0 is a metre outside a box that starts at z = 1.
    view = ProbeView();
    view.environment.probe.boxMin.z = 1.0f;
    view.environment.probe.blendDistance = 0.5f;
    const auto outside = At(RenderAndCapture(camera, view), 0, 0);
    EXPECT_TRUE(SagaTests::Render::ColorNear(outside, sky, 6u))
        << int(outside.r) << "," << int(outside.g) << "," << int(outside.b);

    view.environment.probe.blendDistance = 4.0f;
    const auto blended = At(RenderAndCapture(camera, view), 0, 0);
    EXPECT_FALSE(SagaTests::Render::ColorNear(blended, sky, 20u));
}
