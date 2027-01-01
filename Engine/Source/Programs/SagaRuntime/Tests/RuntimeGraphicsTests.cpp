// SPDX-License-Identifier: MPL-2.0

#include "RuntimeGraphics.h"

#include <SagaEngine/Render/Scene/RenderEnvironmentPresets.h>

#include <gtest/gtest.h>

#include <cmath>
#include <initializer_list>
#include <utility>

using namespace SagaRuntimeApp;

namespace
{
using Op = RuntimeGraphics::Operation;
using Look = SagaEngine::Scripting::ScriptLookSetting;
using Player = SagaEngine::Scripting::ScriptPlayerGraphics;
using Vec3 = RuntimeGraphics::Vec3;
using Environment = SagaEngine::Render::Scene::RenderEnvironmentData;
namespace Scene = SagaEngine::Render::Scene;

constexpr RuntimeGraphics::Entity kCave{1};
constexpr RuntimeGraphics::Entity kBoss{2};

struct Stage
{
    RuntimeGraphics graphics;
    std::optional<RuntimeGraphics::Place> cave = RuntimeGraphics::Place{};
    std::optional<RuntimeGraphics::Place> boss = RuntimeGraphics::Place{};
    Vec3 camera{100.0f, 0.0f, 0.0f};
    std::array<float, 4> answer{};

    bool Ask(Op op, std::initializer_list<std::pair<Look, float>> look, std::array<float, 4> numbers = {},
             RuntimeGraphics::Entity entity = {}, int volume = 0)
    {
        RuntimeGraphics::Values values{}, weights{};
        for (const auto& [setting, value] : look)
        {
            values[static_cast<std::size_t>(setting)] = value;
            weights[static_cast<std::size_t>(setting)] = 1.0f;
        }
        SagaEngine::Scripting::ScriptGraphicsRequest request{op, entity, volume, numbers, {}, {}};
        if (op == Op::Apply || op == Op::Change || op == Op::AddVolume)
        {
            request.values = values;
            request.weights = weights;
        }
        answer = {};
        return graphics.Command(request, answer);
    }
    bool Do(Op op, std::array<float, 4> numbers = {}, RuntimeGraphics::Entity entity = {}, int volume = 0)
    { return Ask(op, {}, numbers, entity, volume); }

    Environment Draw(const float seconds = 0.0f)
    {
        auto look = Scene::MakeOutdoorEnvironment();
        graphics.ApplyLook(look, camera, {0.0f, 0.0f, -1.0f}, seconds,
            [this](const auto entity) { return entity.value == kCave.value ? cave : boss; });
        return look;
    }
};
} // namespace

TEST(RuntimeGraphicsTests, KeepsTheScenesLookUntilAsked)
{
    Stage stage;
    EXPECT_FALSE(stage.graphics.LookInUse());
    const auto scene = Scene::MakeOutdoorEnvironment();

    // Only what a profile names changes.
    ASSERT_TRUE(stage.Ask(Op::Apply, {{Look::Bloom, 0.5f}}));
    const auto look = stage.Draw();
    EXPECT_FLOAT_EQ(look.post.bloomIntensity, 0.5f);
    EXPECT_FLOAT_EQ(look.fog.density, scene.fog.density);
    EXPECT_FLOAT_EQ(look.fog.color.x, scene.fog.color.x);
    EXPECT_NEAR(look.sky.sunDiskSize, scene.sky.sunDiskSize, 1e-5f);
    EXPECT_FLOAT_EQ(look.post.exposureCompensation, scene.post.exposureCompensation);
    EXPECT_EQ(look.post.exposureMode, scene.post.exposureMode);
    EXPECT_FALSE(look.post.depthOfField.enabled);
    EXPECT_FALSE(look.post.motionBlur.enabled);
    EXPECT_FLOAT_EQ(look.post.colorGrading.saturation, 1.0f);

    // Once cleared, nothing is left to blend.
    ASSERT_TRUE(stage.Do(Op::Clear, {1.0f}));
    EXPECT_NEAR(stage.Draw(0.5f).post.bloomIntensity, (0.5f + scene.post.bloomIntensity) / 2.0f, 1e-4f);
    (void)stage.Draw(0.6f);
    (void)stage.Draw(0.1f);
    EXPECT_FALSE(stage.graphics.LookInUse());
}

TEST(RuntimeGraphicsTests, ChangesOverTimeWithoutJumpsWhenInterrupted)
{
    Stage stage;
    ASSERT_TRUE(stage.Ask(Op::Apply, {{Look::FogDensity, 0.1f}}, {2.0f}));
    const float halfway = stage.Draw(1.0f).fog.density;
    EXPECT_GT(halfway, 0.03f);
    EXPECT_LT(halfway, 0.08f);

    ASSERT_TRUE(stage.Ask(Op::Apply, {{Look::FogDensity, 0.0f}}, {2.0f}));
    EXPECT_NEAR(stage.Draw(0.0f).fog.density, halfway, 1e-5f);
    const auto clear = stage.Draw(2.0f);
    EXPECT_FLOAT_EQ(clear.fog.density, 0.0f);
    EXPECT_FALSE(clear.fog.enabled);
}

TEST(RuntimeGraphicsTests, ApplyReplacesAndChangeAdds)
{
    Stage stage;
    const auto scene = Scene::MakeOutdoorEnvironment();
    ASSERT_TRUE(stage.Ask(Op::Apply, {{Look::Vignette, 0.4f}}));
    ASSERT_TRUE(stage.Ask(Op::Change, {{Look::Bloom, 0.2f}}));
    auto look = stage.Draw();
    EXPECT_FLOAT_EQ(look.post.lens.vignette, 0.4f);
    EXPECT_FLOAT_EQ(look.post.bloomIntensity, 0.2f);

    ASSERT_TRUE(stage.Ask(Op::Apply, {{Look::Saturation, 0.0f}}));
    look = stage.Draw();
    EXPECT_FLOAT_EQ(look.post.lens.vignette, scene.post.lens.vignette);
    EXPECT_NEAR(look.post.bloomIntensity, scene.post.bloomIntensity, 1e-6f);
    EXPECT_FLOAT_EQ(look.post.colorGrading.saturation, 0.0f);
    EXPECT_TRUE(look.post.colorGrading.enabled);
}

TEST(RuntimeGraphicsTests, FogFollowsTheHorizonUnlessItHasItsOwnColor)
{
    Stage stage;
    const auto horizon = static_cast<int>(Look::SkyHorizon);
    ASSERT_TRUE(stage.Ask(Op::Apply, {{Look::SkyHorizon, 0.9f}, {static_cast<Look>(horizon + 1), 0.3f},
        {static_cast<Look>(horizon + 2), 0.1f}}));
    EXPECT_FLOAT_EQ(stage.Draw().fog.color.x, 0.9f);
    EXPECT_FLOAT_EQ(stage.Draw().fog.color.z, 0.1f);
    ASSERT_TRUE(stage.Ask(Op::Change, {{Look::FogColor, 0.2f}}));
    EXPECT_FLOAT_EQ(stage.Draw().fog.color.x, 0.2f);
}

TEST(RuntimeGraphicsTests, KeepsEveryNumberInRange)
{
    Stage stage;
    ASSERT_TRUE(stage.Ask(Op::Apply, {{Look::FogMaxOpacity, 50.0f}, {Look::Temperature, 1.0f},
        {Look::FocusFStop, 0.0f}, {Look::ExposureToDark, -5.0f}, {Look::Bloom, -1.0f}, {Look::SunSize, 0.0f},
        {Look::ExposureDarkest, 5.0f}, {Look::ExposureBrightest, -5.0f}}));
    const auto look = stage.Draw();
    EXPECT_FLOAT_EQ(look.fog.maxOpacity, 1.0f);
    EXPECT_NEAR(look.post.colorGrading.temperature, 1500.0f, 0.1f);
    EXPECT_NEAR(look.post.depthOfField.fStop, 0.7f, 1e-4f);
    EXPECT_GT(look.post.adaptationSpeedDarker, 0.0f);
    EXPECT_FLOAT_EQ(look.post.bloomIntensity, 0.0f);
    EXPECT_FLOAT_EQ(look.sky.sunDiskIntensity, 0.0f);
    EXPECT_LE(look.post.autoExposureMinEv, look.post.autoExposureMaxEv);

    // A look with the wrong number of settings is no look.
    EXPECT_FALSE(stage.graphics.Command({Op::Apply, {}, 0, {}, {}, {}}, stage.answer));
}

TEST(RuntimeGraphicsTests, ExposureIsOnTopOfTheScenes)
{
    Stage stage;
    const auto scene = Scene::MakeOutdoorEnvironment();
    ASSERT_TRUE(stage.Ask(Op::Apply, {{Look::ExposureCompensation, 1.0f}}));
    EXPECT_FLOAT_EQ(stage.Draw().post.exposureCompensation, scene.post.exposureCompensation + 1.0f);
    ASSERT_TRUE(stage.Ask(Op::Change, {{Look::ExposureAutomatic, 0.0f}}));
    const auto fixed = stage.Draw();
    EXPECT_EQ(fixed.post.exposureMode, Scene::ExposureMode::Manual);
    EXPECT_FLOAT_EQ(fixed.post.exposure, scene.post.exposure * 2.0f);
}

TEST(RuntimeGraphicsTests, VolumesBlendByDistanceAndPriority)
{
    Stage stage;
    // Ten meters wide, turned a quarter around, so it is long along z.
    stage.cave->box.half = {5.0f, 2.0f, 1.0f};
    stage.cave->box.rotation = {0.0f, std::sqrt(0.5f), 0.0f, std::sqrt(0.5f)};
    ASSERT_TRUE(stage.Ask(Op::AddVolume, {{Look::Vignette, 0.8f}}, {2.0f, 0.0f, 1.0f}, kCave));
    const int cave = static_cast<int>(stage.answer[0]);
    EXPECT_GT(cave, 0);

    stage.camera = {0.0f, 0.0f, 4.5f};
    EXPECT_FLOAT_EQ(stage.Draw().post.lens.vignette, 0.8f);
    stage.camera = {2.0f, 0.0f, 0.0f}; // One meter outside of two.
    EXPECT_NEAR(stage.Draw().post.lens.vignette, 0.4f, 1e-4f);
    stage.camera = {4.5f, 0.0f, 0.0f};
    EXPECT_FLOAT_EQ(stage.Draw().post.lens.vignette, 0.0f);

    // The higher priority wins, whichever came first.
    stage.camera = {};
    ASSERT_TRUE(stage.Ask(Op::AddVolume, {{Look::Vignette, 0.1f}}, {0.0f, -1.0f, 1.0f}, kBoss));
    EXPECT_FLOAT_EQ(stage.Draw().post.lens.vignette, 0.8f);
    ASSERT_TRUE(stage.Do(Op::WeighVolume, {0.0f}, {}, cave));
    EXPECT_FLOAT_EQ(stage.answer[0], 1.0f);
    EXPECT_FLOAT_EQ(stage.Draw().post.lens.vignette, 0.1f);

    // Asleep while its object is switched off, and gone with it.
    stage.boss->active = false;
    EXPECT_FLOAT_EQ(stage.Draw().post.lens.vignette, 0.0f);
    stage.boss->active = true;
    EXPECT_FLOAT_EQ(stage.Draw().post.lens.vignette, 0.1f);
    stage.boss.reset();
    EXPECT_FLOAT_EQ(stage.Draw().post.lens.vignette, 0.0f);
    ASSERT_TRUE(stage.Do(Op::RemoveVolume, {}, {}, cave));
    EXPECT_FLOAT_EQ(stage.answer[0], 1.0f);
    EXPECT_FALSE(stage.graphics.LookInUse());
    ASSERT_TRUE(stage.Do(Op::RemoveVolume, {}, {}, cave));
    EXPECT_FLOAT_EQ(stage.answer[0], 0.0f);
}

TEST(RuntimeGraphicsTests, FocusFollowsItsTargetAndLetsGo)
{
    Stage stage;
    stage.camera = {};
    stage.boss->box.center = {3.0f, 0.0f, -8.0f};
    EXPECT_FALSE(stage.Do(Op::Focus, {0.0f}, kBoss));
    EXPECT_FALSE(stage.Do(Op::Focus, {2.0f, 1.0f, 0.0f})); // Neither an object nor a distance.
    ASSERT_TRUE(stage.Do(Op::Focus, {2.0f, 1.0f}, kBoss));
    const auto opening = stage.Draw(0.5f).post.depthOfField;
    EXPECT_GT(opening.fStop, 2.5f);
    auto lens = stage.Draw(0.6f).post.depthOfField;
    EXPECT_TRUE(lens.enabled);
    EXPECT_NEAR(lens.fStop, 2.0f, 1e-3f);
    EXPECT_NEAR(lens.focusDistance, 8.0f, 1e-3f); // Across the view, not straight to it.
    stage.boss->box.center = {3.0f, 0.0f, -4.0f};
    EXPECT_NEAR(stage.Draw(0.1f).post.depthOfField.focusDistance, 4.0f, 1e-3f);

    // Over to something else the focus is pulled, not cut.
    ASSERT_TRUE(stage.Do(Op::Focus, {2.0f, 1.0f, 16.0f}));
    EXPECT_NEAR(stage.Draw(0.0f).post.depthOfField.focusDistance, 4.0f, 1e-3f);
    EXPECT_NEAR(stage.Draw(0.5f).post.depthOfField.focusDistance, 8.0f, 1e-2f);
    EXPECT_NEAR(stage.Draw(0.6f).post.depthOfField.focusDistance, 16.0f, 1e-2f);

    // Everything is sharp again once what was in focus is gone.
    ASSERT_TRUE(stage.Do(Op::Focus, {2.0f, 0.0f}, kBoss));
    EXPECT_TRUE(stage.Draw(0.1f).post.depthOfField.enabled);
    stage.boss.reset();
    for (int frame = 0; frame < 10; ++frame) lens = stage.Draw(0.05f).post.depthOfField;
    EXPECT_FALSE(lens.enabled);
    EXPECT_FALSE(stage.graphics.LookInUse());
}

TEST(RuntimeGraphicsTests, ANewSceneStartsFromItsOwnLook)
{
    Stage stage;
    ASSERT_TRUE(stage.Ask(Op::Apply, {{Look::Bloom, 1.0f}}));
    ASSERT_TRUE(stage.Ask(Op::AddVolume, {{Look::Bloom, 1.0f}}, {}, kCave));
    ASSERT_TRUE(stage.Do(Op::Focus, {2.0f}, kBoss));
    ASSERT_TRUE(stage.Do(Op::SetPlayer, {static_cast<float>(Player::Quality), 0.0f}));
    stage.graphics.Reset();
    EXPECT_FALSE(stage.graphics.LookInUse());
    ASSERT_TRUE(stage.graphics.TakeSettings().has_value());
}

TEST(RuntimeGraphicsTests, SurfacesChangeOneObjectAndGoBack)
{
    using Part = SagaEngine::Scripting::ScriptSurfacePart;
    const auto part = [](const Part value) { return static_cast<float>(value); };
    Stage stage;
    const auto step = [&](const float seconds)
    { stage.graphics.AdvanceSurfaces(seconds, [&](const auto entity) { return entity.value != kCave.value || stage.cave; }); };
    EXPECT_FALSE(stage.graphics.SurfacesInUse());

    // A new glow has its own color from the start and only grows stronger.
    ASSERT_TRUE(stage.Do(Op::Emission, {4.0f, 0.0f, 0.0f, 1.0f}, kBoss));
    step(0.5f);
    const auto* boss = stage.graphics.Surface(kBoss);
    ASSERT_NE(boss, nullptr);
    EXPECT_FLOAT_EQ(boss->emissive[0], 4.0f);
    EXPECT_FLOAT_EQ(boss->emissiveShare, 0.5f);
    EXPECT_FLOAT_EQ(boss->metallicShare, 0.0f);
    EXPECT_EQ(stage.graphics.Surface(kCave), nullptr);

    // From one color to the next it goes on from where it is.
    step(0.5f);
    ASSERT_TRUE(stage.Do(Op::Emission, {0.0f, 0.0f, 2.0f, 1.0f}, kBoss));
    step(0.0f);
    EXPECT_FLOAT_EQ(stage.graphics.Surface(kBoss)->emissive[0], 4.0f);
    step(1.0f);
    EXPECT_FLOAT_EQ(stage.graphics.Surface(kBoss)->emissive[0], 0.0f);
    EXPECT_FLOAT_EQ(stage.graphics.Surface(kBoss)->emissive[2], 2.0f);

    ASSERT_TRUE(stage.Do(Op::Surface, {part(Part::Metallic), 9.0f, 0.0f}, kBoss));
    ASSERT_TRUE(stage.Do(Op::Surface, {part(Part::ClearCoatRoughness), 0.3f, 0.0f}, kBoss));
    step(0.0f);
    EXPECT_FLOAT_EQ(stage.graphics.Surface(kBoss)->metallic, 1.0f);
    EXPECT_FLOAT_EQ(stage.graphics.Surface(kBoss)->clearCoatRoughness, 0.3f);
    EXPECT_FLOAT_EQ(stage.graphics.Surface(kBoss)->clearCoatShare, 0.0f);
    EXPECT_FALSE(stage.Do(Op::Surface, {part(Part::Emission), 1.0f}, kBoss));
    EXPECT_FALSE(stage.Do(Op::Surface, {9.0f, 1.0f}, kBoss));
    EXPECT_FALSE(stage.Do(Op::Surface, {part(Part::Metallic), 1.0f}));

    // One part goes back alone, keeping its color on the way.
    ASSERT_TRUE(stage.Do(Op::ClearSurface, {part(Part::Emission), 1.0f}, kBoss));
    step(0.5f);
    EXPECT_FLOAT_EQ(stage.graphics.Surface(kBoss)->emissive[2], 2.0f);
    EXPECT_FLOAT_EQ(stage.graphics.Surface(kBoss)->emissiveShare, 0.5f);
    step(0.5f);
    EXPECT_FLOAT_EQ(stage.graphics.Surface(kBoss)->metallicShare, 1.0f);
    ASSERT_TRUE(stage.Do(Op::ClearSurface, {-1.0f, 0.0f}, kBoss));
    step(0.1f);
    EXPECT_FALSE(stage.graphics.SurfacesInUse());
    EXPECT_TRUE(stage.Do(Op::ClearSurface, {-1.0f, 0.0f}, kBoss));
    EXPECT_FALSE(stage.graphics.SurfacesInUse());

    // Gone with its object and with the scene.
    ASSERT_TRUE(stage.Do(Op::Emission, {1.0f}, kCave));
    stage.cave.reset();
    step(0.1f);
    EXPECT_FALSE(stage.graphics.SurfacesInUse());
    ASSERT_TRUE(stage.Do(Op::Emission, {1.0f}, kBoss));
    stage.graphics.Reset();
    EXPECT_FALSE(stage.graphics.SurfacesInUse());
}

TEST(RuntimeGraphicsTests, LampsCastShadowsWhenAsked)
{
    Stage stage;
    const auto step = [&] { stage.graphics.AdvanceSurfaces(0.1f, [](auto) { return true; }); };
    EXPECT_FALSE(stage.graphics.LampCastsShadows(kBoss));
    ASSERT_TRUE(stage.Do(Op::LampShadows, {1.0f}, kBoss));
    step();
    EXPECT_TRUE(stage.graphics.LampCastsShadows(kBoss));
    EXPECT_FALSE(stage.graphics.LampCastsShadows(kCave));
    ASSERT_TRUE(stage.Do(Op::LampShadows, {0.0f}, kBoss));
    EXPECT_FALSE(stage.graphics.LampCastsShadows(kBoss));
    step();
    EXPECT_FALSE(stage.graphics.SurfacesInUse());
}

TEST(RuntimeGraphicsTests, PlayerSettingsAreTakenOnceAndRead)
{
    Stage stage;
    stage.graphics.ShowSettings({RuntimeQualityPreset::High, 100, true, false, false}, RuntimeQualityPreset::Medium);
    EXPECT_FALSE(stage.graphics.TakeSettings().has_value());
    const auto read = [&](const Player setting)
    {
        EXPECT_TRUE(stage.Do(Op::GetPlayer, {static_cast<float>(setting)}));
        return stage.answer[0];
    };
    const auto write = [&](const Player setting, const float value)
    { return stage.Do(Op::SetPlayer, {static_cast<float>(setting), value}); };
    EXPECT_FLOAT_EQ(read(Player::Quality), 2.0f);
    EXPECT_FLOAT_EQ(read(Player::Recommended), 1.0f);

    // The same value again is no change.
    EXPECT_TRUE(write(Player::VSync, 1.0f));
    EXPECT_FALSE(stage.graphics.TakeSettings().has_value());

    EXPECT_TRUE(write(Player::Quality, 3.0f));
    EXPECT_TRUE(write(Player::RenderScale, 10.0f));
    EXPECT_TRUE(write(Player::Fullscreen, 1.0f));
    EXPECT_FALSE(write(Player::Quality, 4.0f));
    EXPECT_FALSE(write(Player::Recommended, 1.0f));
    const auto chosen = stage.graphics.TakeSettings();
    ASSERT_TRUE(chosen.has_value());
    EXPECT_EQ(chosen->quality, RuntimeQualityPreset::Ultra);
    EXPECT_EQ(chosen->renderScale, 50u);
    EXPECT_TRUE(chosen->vsync);
    EXPECT_TRUE(chosen->fullscreen);
    EXPECT_TRUE(chosen->fullscreenChosen);
    EXPECT_FALSE(stage.graphics.TakeSettings().has_value());
}
