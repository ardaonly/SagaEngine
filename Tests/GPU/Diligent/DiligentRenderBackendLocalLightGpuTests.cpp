// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendLocalLightGpuTests.cpp
/// @brief GPU tests for clustered local lights: a hundred lights each light
///        a whole round patch wherever the clusters' edges fall, the
///        clusters are made for the camera's view, a light that reaches
///        nothing on screen changes nothing, and a view the clusters cannot
///        follow still sees every light.

#include "DiligentGpuTestFixture.h"

#include <array>
#include <cmath>
#include <vector>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;

namespace
{

constexpr int kGrid = 10;             // lights a side
constexpr float kSpacing = 1.5f;      // metres between them
constexpr float kRange = 0.7f;        // each light's reach
constexpr float kLightHeight = 0.25f; // above the floor

/// Where `world` lands on `capture`, or false when it is off screen.
[[nodiscard]] bool OnScreen(const RenderFrameCapture& capture,
                            const Camera& camera,
                            Math::Vec3 world,
                            std::uint32_t& x,
                            std::uint32_t& y)
{
    const auto& m = camera.viewProj;
    std::array<float, 4> clip{};
    for (int row = 0; row < 4; ++row)
        clip[row] = m.At(row, 0) * world.x + m.At(row, 1) * world.y + m.At(row, 2) * world.z +
                    m.At(row, 3);
    if (clip[3] <= 0.0f)
        return false;
    const float px = (clip[0] / clip[3] * 0.5f + 0.5f) * float(capture.width);
    const float py = (0.5f - clip[1] / clip[3] * 0.5f) * float(capture.height);
    if (px < 0.0f || py < 0.0f || px >= float(capture.width) || py >= float(capture.height))
        return false;
    x = static_cast<std::uint32_t>(px);
    y = static_cast<std::uint32_t>(py);
    return true;
}

[[nodiscard]] bool SameFrame(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
}

/// Seen from above and in front, so the floor runs from near to far and its
/// patches cross both the tiles and the depth slices of the clusters.
[[nodiscard]] Camera FloorCamera()
{
    Camera camera{};
    camera.position = {0.0f, 9.0f, 11.0f};
    camera.view = Math::Mat4::LookAtRH(camera.position, {0.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f});
    camera.projection = Math::Mat4::PerspectiveRH_ZO(1.0472f, 4.0f / 3.0f, 0.1f, 100.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

} // namespace

class DiligentLocalLightGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        m_Cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset());
        m_Floor = CreateSolidMaterial(801u,
                                      {220u, 220u, 220u, 255u},
                                      &m_Texture,
                                      EngineRender::OpaqueShadingModel::LitDiffuse);
    }

    void TearDown() override
    {
        m_Backend.DestroyMaterial(m_Floor);
        m_Backend.DestroyTexture(m_Texture);
        m_Backend.DestroyMesh(m_Cube);
        DiligentGPU::TearDown();
    }

    /// A wide floor whose top is y = 0, lit only by the local lights.
    [[nodiscard]] RenderView FloorView() const
    {
        RenderView view{};
        DrawItem floor{};
        floor.mesh = m_Cube;
        floor.material = m_Floor;
        floor.model = Math::Mat4::FromTranslation({0.0f, -0.5f, -1.0f}) *
                      Math::Mat4::FromScale({20.0f, 1.0f, 20.0f});
        view.drawItems.push_back(floor);
        view.lighting.ambient.intensity = 0.0f;
        return view;
    }

    /// The grid of lights, a little off a regular grid so that they fall
    /// anywhere within the clusters.
    [[nodiscard]] static std::vector<Math::Vec3> GridOfLights()
    {
        std::vector<Math::Vec3> positions;
        for (int row = 0; row < kGrid; ++row)
        {
            for (int column = 0; column < kGrid; ++column)
            {
                const float x = (static_cast<float>(column) - 4.5f) * kSpacing +
                                0.37f * std::sin(static_cast<float>(row * 7 + column));
                const float z = (static_cast<float>(row) - 4.5f) * kSpacing - 1.0f +
                                0.37f * std::cos(static_cast<float>(row * 3 + column * 5));
                positions.push_back({x, kLightHeight, z});
            }
        }
        return positions;
    }

    static void AddLight(RenderView& view, Math::Vec3 position)
    {
        LocalLightData light{};
        light.position = position;
        light.range = kRange;
        light.intensity = 0.8f;
        view.lighting.localLights.push_back(light);
    }

    EngineRender::World::MeshId m_Cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_Floor = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_Texture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentLocalLightGPU, AHundredLightsEachLightAWholePatch)
{
    auto view = FloorView();
    const auto lights = GridOfLights();
    for (const auto& position : lights)
        AddLight(view, position);
    const auto camera = FloorCamera();
    const auto capture = RenderAndCapture(camera, view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.localLightsUploaded, 100u);
    EXPECT_EQ(diag.localLightClustersBuilt, 1u);

    // Under each light the floor is lit, and lit alike in every direction
    // around it: a cluster that missed the light would cut its patch off.
    // Between the lights it stays dark.
    constexpr float kAround = 0.35f;
    int seen = 0;
    int aloneCount = 0;
    for (const auto& light : lights)
    {
        const Math::Vec3 below{light.x, 0.0f, light.z};
        std::uint32_t x = 0, y = 0;
        if (!OnScreen(capture, camera, below, x, y))
            continue;
        ++seen;
        const float center = SagaTests::Render::Luminance(
            SagaTests::Render::PixelAt(capture, x, y));
        EXPECT_GT(center, 60.0f) << light.x << ", " << light.z;
        // Where another light reaches the points around this one, the two
        // add up there.
        bool alone = true;
        for (const auto& other : lights)
        {
            const float dx = other.x - light.x;
            const float dz = other.z - light.z;
            const float apart = dx * dx + dz * dz;
            alone = alone && (apart < 1e-6f ||
                              apart > (kRange + kAround + 0.05f) * (kRange + kAround + 0.05f));
        }
        if (!alone)
            continue;
        ++aloneCount;
        const std::array<Math::Vec3, 4> around{{{below.x + kAround, 0.0f, below.z},
                                                {below.x - kAround, 0.0f, below.z},
                                                {below.x, 0.0f, below.z + kAround},
                                                {below.x, 0.0f, below.z - kAround}}};
        std::array<float, 4> ring{};
        for (std::size_t i = 0; i < around.size(); ++i)
        {
            if (!OnScreen(capture, camera, around[i], x, y))
                ring[i] = -1.0f;
            else
                ring[i] = SagaTests::Render::Luminance(SagaTests::Render::PixelAt(capture, x, y));
        }
        for (const float value : ring)
        {
            if (value < 0.0f)
                continue;
            EXPECT_GT(value, 10.0f) << light.x << ", " << light.z;
            EXPECT_NEAR(value, ring[0] < 0.0f ? value : ring[0], 0.25f * center + 4.0f)
                << light.x << ", " << light.z;
        }
    }
    EXPECT_GT(seen, 80);
    EXPECT_GT(aloneCount, 25);

    // Out of every light's reach, the floor stays dark.
    int dark = 0;
    for (float z = -9.0f; z < 6.0f; z += 0.5f)
    {
        for (float x0 = -7.0f; x0 < 7.0f; x0 += 0.5f)
        {
            bool reached = false;
            for (const auto& light : lights)
            {
                const float dx = light.x - x0;
                const float dz = light.z - z;
                reached = reached || dx * dx + dz * dz < (kRange + 0.1f) * (kRange + 0.1f);
            }
            std::uint32_t x = 0, y = 0;
            if (reached || !OnScreen(capture, camera, {x0, 0.0f, z}, x, y))
                continue;
            ++dark;
            EXPECT_LT(SagaTests::Render::Luminance(SagaTests::Render::PixelAt(capture, x, y)), 4.0f)
                << x0 << ", " << z;
        }
    }
    EXPECT_GT(dark, 100);
}

TEST_F(DiligentLocalLightGPU, ALightThatReachesNothingOnScreenChangesNothing)
{
    auto view = FloorView();
    for (const auto& position : GridOfLights())
        AddLight(view, position);
    const auto camera = FloorCamera();
    const auto before = RenderAndCapture(camera, view);
    // Behind the camera and up in the air, out of reach of the floor.
    AddLight(view, {0.0f, 12.0f, 16.0f});
    const auto after = RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().localLightsUploaded, 101u);
    EXPECT_TRUE(SameFrame(before, after));
}

TEST_F(DiligentLocalLightGPU, AViewTheClustersCannotFollowStillSeesEveryLight)
{
    // Looking straight down through an orthographic projection, which the
    // depth slices do not fit: every pixel tries every light instead.
    auto view = FloorView();
    AddLight(view, {1.0f, kLightHeight, -1.0f});
    AddLight(view, {-2.0f, kLightHeight, 1.0f});
    Camera camera{};
    camera.position = {0.0f, 10.0f, -1.0f};
    camera.view = Math::Mat4::LookAtRH(camera.position, {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f, -1.0f});
    camera.projection = Math::Mat4::OrthoRH_ZO(-4.0f, 4.0f, -3.0f, 3.0f, 0.1f, 50.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    const auto capture = RenderAndCapture(camera, view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.localLightPassExecuted, 1u);
    EXPECT_EQ(diag.localLightClustersBuilt, 0u);
    for (const Math::Vec3 below : {Math::Vec3{1.0f, 0.0f, -1.0f}, Math::Vec3{-2.0f, 0.0f, 1.0f}})
    {
        std::uint32_t x = 0, y = 0;
        ASSERT_TRUE(OnScreen(capture, camera, below, x, y));
        EXPECT_GT(SagaTests::Render::Luminance(SagaTests::Render::PixelAt(capture, x, y)), 60.0f);
    }
}

TEST_F(DiligentLocalLightGPU, WithoutLightsThePassDoesNotRun)
{
    (void)RenderAndCapture(FloorCamera(), FloorView());
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.localLightPassExecuted, 0u);
    EXPECT_EQ(diag.localLightClustersBuilt, 0u);
}
