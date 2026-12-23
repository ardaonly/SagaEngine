// SPDX-License-Identifier: MPL-2.0
/// @file DiligentRenderBackendParticleGpuTests.cpp
/// @brief GPU particles: a particle is drawn where its emitter's time says
///        it is, pulled by its acceleration; the same time draws the same
///        frame; particles stay where they were born when the emitter moves;
///        smoke covers what is behind it and sparks add light; what stands
///        in front hides them; the budget keeps the nearest emitters; and
///        with the quality off nothing is drawn.

#include "DiligentGpuTestFixture.h"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace EngineRender = SagaEngine::Render;
namespace Math = SagaEngine::Math;
namespace Quality = SagaEngine::Render::Quality;

namespace
{

[[nodiscard]] Camera CameraAt(Math::Vec3 position, Math::Vec3 target)
{
    Camera camera{};
    camera.position = position;
    camera.view = Math::Mat4::LookAtRH(camera.position, target, {0.0f, 1.0f, 0.0f});
    camera.projection = Math::Mat4::PerspectiveRH_ZO(1.0472f, 4.0f / 3.0f, 0.1f, 100.0f);
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    return camera;
}

/// The average luminance of a few pixels around where `world` lands.
[[nodiscard]] float LuminanceAt(const RenderFrameCapture& capture,
                                const Camera& camera,
                                Math::Vec3 world)
{
    const auto clip = camera.viewProj.TransformPointHomogeneous(world);
    const float u = (clip[0] / clip[3] * 0.5f + 0.5f) * static_cast<float>(capture.width);
    const float v = (0.5f - clip[1] / clip[3] * 0.5f) * static_cast<float>(capture.height);
    const auto x = static_cast<std::uint32_t>(
        std::clamp(u, 2.0f, static_cast<float>(capture.width) - 3.0f));
    const auto y = static_cast<std::uint32_t>(
        std::clamp(v, 2.0f, static_cast<float>(capture.height) - 3.0f));
    return SagaTests::Render::AverageRegionLuminance(capture, x, y, 1u);
}

[[nodiscard]] bool SameFrame(const RenderFrameCapture& a, const RenderFrameCapture& b)
{
    return a.width == b.width && a.height == b.height && !a.pixels.empty() && a.pixels == b.pixels;
}

/// One white particle born at time 0, the only one its emitter makes, that
/// lives ten seconds and does not move unless pulled.
[[nodiscard]] ParticleEmitterData OneSpark(std::uint64_t id, Math::Vec3 at)
{
    ParticleEmitterData emitter{};
    emitter.id = id;
    emitter.position = at;
    emitter.rate = 1.0f;
    emitter.maxParticles = 1u;
    emitter.lifetime = 10.0f;
    emitter.variance = 0.0f;
    emitter.speed = 0.0f;
    emitter.coneAngle = 0.0f;
    emitter.startSize = 0.4f;
    emitter.endSize = 0.4f;
    for (int i = 0; i < 3; ++i)
    {
        emitter.startColor[i] = 1.0f;
        emitter.endColor[i] = 1.0f;
    }
    emitter.startColor[3] = 1.0f;
    emitter.endColor[3] = 1.0f;
    emitter.blend = ParticleBlend::Additive;
    emitter.lit = false;
    emitter.duration = 0.1f;
    emitter.time = 0.5f;
    return emitter;
}

} // namespace

class DiligentParticleGPU : public DiligentGPU
{
protected:
    void SetUp() override
    {
        DiligentGPU::SetUp();
        if (!m_HasGPU)
            return;
        m_Cube = m_Backend.CreateMesh(SagaTests::Render::BuildIndexedCubeMeshAsset("ParticleBox"));
        m_Dark = CreateSolidMaterial(870u, {40u, 40u, 40u, 255u}, &m_DarkTexture);
        m_Bright = CreateSolidMaterial(871u, {220u, 220u, 220u, 255u}, &m_BrightTexture);
        UseQuality(true);
    }

    void TearDown() override
    {
        if (m_HasGPU)
        {
            m_Backend.DestroyMaterial(m_Dark);
            m_Backend.DestroyMaterial(m_Bright);
            m_Backend.DestroyTexture(m_DarkTexture);
            m_Backend.DestroyTexture(m_BrightTexture);
            m_Backend.DestroyMesh(m_Cube);
        }
        DiligentGPU::TearDown();
    }

    void UseQuality(bool enabled, std::uint32_t budget = 65536u)
    {
        auto settings = Quality::MakeRenderQualitySettings(Quality::RenderQualityPreset::High);
        // One frame stands alone, so frames can be compared byte for byte.
        settings.antiAliasing.mode = Quality::AntiAliasingMode::Smaa;
        settings.particles.enabled = enabled;
        settings.particles.budget = budget;
        m_Backend.SetQualitySettings(settings);
    }

    /// An unlit floor whose top is y = 0, dark or bright, with an ambient
    /// light for lit particles.
    [[nodiscard]] RenderView FloorView(bool bright = false) const
    {
        RenderView view{};
        AddBox(view, {0.0f, -0.5f, 0.0f}, {30.0f, 1.0f, 30.0f}, bright ? m_Bright : m_Dark);
        view.lighting.ambient.intensity = 1.0f;
        view.environment.post.toneMapper = ToneMapper::Aces;
        return view;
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

    EngineRender::World::MeshId m_Cube = EngineRender::World::MeshId::kInvalid;
    EngineRender::World::MaterialId m_Dark = EngineRender::World::MaterialId::kInvalid;
    EngineRender::World::MaterialId m_Bright = EngineRender::World::MaterialId::kInvalid;
    EngineRender::TextureHandle m_DarkTexture = EngineRender::TextureHandle::kInvalid;
    EngineRender::TextureHandle m_BrightTexture = EngineRender::TextureHandle::kInvalid;
};

TEST_F(DiligentParticleGPU, AParticleIsDrawnWhereItsAgeSaysItIs)
{
    const auto camera = CameraAt({0.0f, 1.5f, 6.0f}, {0.0f, 1.0f, 0.0f});
    const auto bare = RenderAndCapture(camera, FloorView());

    // Half a second old and still: it sits on the emitter.
    auto view = FloorView();
    view.particleEmitters.push_back(OneSpark(1u, {0.0f, 2.0f, 0.0f}));
    const auto still = RenderAndCapture(camera, view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    EXPECT_EQ(diag.particleUpdatePassExecuted, 1u);
    EXPECT_EQ(diag.particleEmittersDrawn, 1u);
    EXPECT_EQ(diag.particleSlotsDrawn, 1u);
    EXPECT_GT(LuminanceAt(still, camera, {0.0f, 2.0f, 0.0f}),
              LuminanceAt(bare, camera, {0.0f, 2.0f, 0.0f}) + 60.0f);

    // Pulled down at 2 m/s/s for a second, it falls a metre.
    auto falling = FloorView();
    auto spark = OneSpark(2u, {0.0f, 2.5f, 0.0f});
    spark.acceleration = {0.0f, -2.0f, 0.0f};
    spark.time = 1.0f;
    falling.particleEmitters.push_back(spark);
    const auto fallen = RenderAndCapture(camera, falling);
    EXPECT_GT(LuminanceAt(fallen, camera, {0.0f, 1.5f, 0.0f}),
              LuminanceAt(bare, camera, {0.0f, 1.5f, 0.0f}) + 60.0f);
    EXPECT_NEAR(LuminanceAt(fallen, camera, {0.0f, 2.5f, 0.0f}),
                LuminanceAt(bare, camera, {0.0f, 2.5f, 0.0f}),
                3.0f);

    // Past its life it is gone.
    spark.time = 10.5f;
    falling.particleEmitters = {spark};
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera, falling), bare));
}

TEST_F(DiligentParticleGPU, TheSameTimeDrawsTheSameFrame)
{
    const auto camera = CameraAt({0.0f, 1.5f, 6.0f}, {0.0f, 1.0f, 0.0f});
    auto view = FloorView();
    ParticleEmitterData fountain{};
    fountain.id = 7u;
    fountain.position = {0.0f, 0.5f, 0.0f};
    fountain.rate = 80.0f;
    fountain.maxParticles = 400u;
    fountain.lifetime = 2.0f;
    fountain.speed = 2.5f;
    fountain.acceleration = {0.0f, -2.0f, 0.0f};
    fountain.drag = 0.3f;
    fountain.startSize = 0.08f;
    fountain.endSize = 0.2f;
    fountain.startColor[0] = 2.0f;
    fountain.blend = ParticleBlend::Additive;
    fountain.lit = false;
    fountain.seed = 11u;
    fountain.time = 3.0f;
    view.particleEmitters.push_back(fountain);

    const auto first = RenderAndCapture(camera, view);
    EXPECT_GT(m_Backend.LastFrameDiagnostics().particleSlotsDrawn, 100u);
    view.particleEmitters[0].time = 3.4f;
    const auto later = RenderAndCapture(camera, view);
    EXPECT_FALSE(SameFrame(first, later));
    view.particleEmitters[0].time = 3.0f;
    EXPECT_TRUE(SameFrame(first, RenderAndCapture(camera, view)));

    // Another seed throws them another way.
    view.particleEmitters[0].seed = 12u;
    EXPECT_FALSE(SameFrame(first, RenderAndCapture(camera, view)));
}

TEST_F(DiligentParticleGPU, AMovedEmitterLeavesItsParticlesWhereTheyWereBorn)
{
    const auto camera = CameraAt({0.0f, 1.5f, 6.0f}, {0.0f, 1.0f, 0.0f});
    const auto bare = RenderAndCapture(camera, FloorView());

    auto view = FloorView();
    auto spark = OneSpark(3u, {-1.5f, 1.5f, 0.0f});
    view.particleEmitters.push_back(spark);
    (void)RenderAndCapture(camera, view);
    // The emitter jumps, but its particle was born where it was.
    view.particleEmitters[0].position = {1.5f, 1.5f, 0.0f};
    view.particleEmitters[0].time = 0.6f;
    const auto moved = RenderAndCapture(camera, view);
    EXPECT_GT(LuminanceAt(moved, camera, {-1.5f, 1.5f, 0.0f}),
              LuminanceAt(bare, camera, {-1.5f, 1.5f, 0.0f}) + 60.0f);
    EXPECT_NEAR(LuminanceAt(moved, camera, {1.5f, 1.5f, 0.0f}),
                LuminanceAt(bare, camera, {1.5f, 1.5f, 0.0f}),
                3.0f);
    // Made again, its next particle is born where it is now.
    view.particleEmitters[0].duration = 0.0f;
    view.particleEmitters[0].time = 10.5f;
    const auto reborn = RenderAndCapture(camera, view);
    EXPECT_GT(LuminanceAt(reborn, camera, {1.5f, 1.5f, 0.0f}),
              LuminanceAt(bare, camera, {1.5f, 1.5f, 0.0f}) + 60.0f);
}

TEST_F(DiligentParticleGPU, SmokeCoversWhatIsBehindAndSparksAddLight)
{
    const auto camera = CameraAt({0.0f, 1.0f, 4.0f}, {0.0f, 0.5f, 0.0f});
    const Math::Vec3 at{0.0f, 0.5f, 0.0f};
    auto wall = FloorView(true);
    AddBox(wall, {0.0f, 1.0f, -1.5f}, {6.0f, 3.0f, 1.0f}, m_Bright);
    const auto bare = RenderAndCapture(camera, wall);
    const float open = LuminanceAt(bare, camera, at);
    ASSERT_GT(open, 100.0f);

    auto smoke = wall;
    auto puff = OneSpark(4u, at);
    puff.startSize = puff.endSize = 0.8f;
    for (int i = 0; i < 3; ++i)
        puff.startColor[i] = puff.endColor[i] = 0.0f;
    puff.startColor[3] = puff.endColor[3] = 0.9f;
    puff.blend = ParticleBlend::Alpha;
    smoke.particleEmitters.push_back(puff);
    EXPECT_LT(LuminanceAt(RenderAndCapture(camera, smoke), camera, at), 0.5f * open);

    // A spark of no colour adds nothing; a coloured one only adds.
    auto sparks = wall;
    auto spark = OneSpark(5u, at);
    for (int i = 0; i < 3; ++i)
        spark.startColor[i] = spark.endColor[i] = 0.0f;
    sparks.particleEmitters.push_back(spark);
    EXPECT_TRUE(SameFrame(RenderAndCapture(camera, sparks), bare));
    sparks.particleEmitters[0].startColor[2] = sparks.particleEmitters[0].endColor[2] = 3.0f;
    const auto blue = RenderAndCapture(camera, sparks);
    const auto pixel = [&](const RenderFrameCapture& capture) {
        const auto clip = camera.viewProj.TransformPointHomogeneous(at);
        return SagaTests::Render::PixelAt(
            capture,
            static_cast<std::uint32_t>((clip[0] / clip[3] * 0.5f + 0.5f) * capture.width),
            static_cast<std::uint32_t>((0.5f - clip[1] / clip[3] * 0.5f) * capture.height));
    };
    EXPECT_GE(pixel(blue).r, pixel(bare).r);
    EXPECT_GT(pixel(blue).b, pixel(bare).b + 10u);
}

TEST_F(DiligentParticleGPU, WhatStandsInFrontHidesThem)
{
    const auto camera = CameraAt({0.0f, 1.0f, 5.0f}, {0.0f, 1.0f, 0.0f});
    auto view = FloorView();
    AddBox(view, {0.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 0.2f}, m_Dark);
    const auto bare = RenderAndCapture(camera, view);
    view.particleEmitters.push_back(OneSpark(6u, {0.0f, 1.0f, -1.0f}));
    const auto hidden = RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().particleEmittersDrawn, 1u);
    EXPECT_TRUE(SameFrame(bare, hidden));
}

TEST_F(DiligentParticleGPU, TheBudgetKeepsTheNearestEmitters)
{
    const auto camera = CameraAt({0.0f, 1.5f, 6.0f}, {0.0f, 1.0f, 0.0f});
    const auto make = [](std::uint64_t id, Math::Vec3 at) {
        ParticleEmitterData emitter{};
        emitter.id = id;
        emitter.position = at;
        emitter.rate = 1000.0f;
        emitter.maxParticles = 800u;
        emitter.lifetime = 1.0f;
        emitter.time = 2.0f;
        return emitter;
    };
    auto view = FloorView();
    view.particleEmitters = {make(10u, {0.0f, 1.0f, -6.0f}),
                             make(11u, {0.0f, 1.0f, 0.0f}),
                             make(12u, {0.0f, 1.0f, -12.0f})};
    UseQuality(true, 1024u);
    (void)RenderAndCapture(camera, view);
    const auto diag = m_Backend.LastFrameDiagnostics();
    // The nearest takes its 800, the next what is left, the farthest none.
    EXPECT_EQ(diag.particleEmittersDrawn, 2u);
    EXPECT_EQ(diag.particleSlotsDrawn, 1024u);
    EXPECT_EQ(diag.particleEmittersDropped, 1u);

    UseQuality(true);
    (void)RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().particleSlotsDrawn, 2400u);

    // An emitter without an id is not drawn.
    view.particleEmitters = {make(0u, {0.0f, 1.0f, 0.0f})};
    (void)RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().particleEmittersDrawn, 0u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().particleEmittersDropped, 1u);
}

TEST_F(DiligentParticleGPU, WithTheQualityOffNothingIsDrawn)
{
    const auto camera = CameraAt({0.0f, 1.5f, 6.0f}, {0.0f, 1.0f, 0.0f});
    const auto bare = RenderAndCapture(camera, FloorView());
    auto view = FloorView();
    view.particleEmitters.push_back(OneSpark(8u, {0.0f, 2.0f, 0.0f}));
    UseQuality(false);
    const auto off = RenderAndCapture(camera, view);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().particleEmittersDrawn, 0u);
    EXPECT_EQ(m_Backend.LastFrameDiagnostics().particleUpdatePassExecuted, 0u);
    EXPECT_TRUE(SameFrame(bare, off));
}
