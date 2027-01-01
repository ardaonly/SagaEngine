// SPDX-License-Identifier: MPL-2.0

#include "RuntimeGraphicsEffects.h"

#include <SagaEngine/Render/Materials/Material.h>

#include <gtest/gtest.h>

#include <numbers>
#include <utility>

using namespace SagaRuntimeApp;

namespace
{
using Op = SagaEngine::Scripting::ScriptGraphicsOperation;
using Emission = SagaEngine::Scripting::ScriptEmitterSetting;
using Mark = SagaEngine::Scripting::ScriptDecalSetting;
using Entity = RuntimeGraphicsEffects::Entity;
using Vec3 = RuntimeGraphicsEffects::Vec3;
using Texture = SagaEngine::Render::TextureHandle;

constexpr Entity kHero{1};
constexpr Entity kPicture{7};

void ExpectAt(const Vec3& actual, const Vec3& expected)
{
    EXPECT_NEAR(actual.x, expected.x, 1.0e-4f);
    EXPECT_NEAR(actual.y, expected.y, 1.0e-4f);
    EXPECT_NEAR(actual.z, expected.z, 1.0e-4f);
}
/// Column `index` of a decal's box: its three axes, then its middle.
[[nodiscard]] Vec3 Column(const SagaEngine::Render::Scene::DecalData& decal, const int index)
{
    const float* values = decal.transform.Data() + index * 4;
    return {values[0], values[1], values[2]};
}

struct Stage
{
    RuntimeGraphicsEffects effects;
    std::optional<RuntimeGraphicsPlace> hero = RuntimeGraphicsPlace{};
    Vec3 told{}; ///< Where the host says the hero is when it is asked.
    std::array<float, 4> answer{};
    SagaEngine::Render::Scene::RenderView view;

    bool Ask(const Op op, const Entity entity, const std::array<float, 4> numbers,
             const std::span<const float> values = {}, const int volume = 0)
    {
        answer = {};
        return effects.Command({op, entity, volume, numbers, values, {}, {told.x, told.y, told.z}}, answer);
    }
    bool Emit(const Entity entity, const std::array<float, 4> numbers, const float duration = 0.0f,
              const Entity picture = {})
    {
        std::array<float, SagaEngine::Scripting::kScriptEmitterSettings> values{};
        const auto set = [&](const Emission name, const float value) { values[static_cast<std::size_t>(name)] = value; };
        set(Emission::Direction, 2.0f);
        set(Emission::Spread, 90.0f);
        set(Emission::Rate, 10.0f);
        set(Emission::Lifetime, 1.0f);
        set(Emission::Duration, duration);
        set(Emission::MaxParticles, 1.0e9f);
        return Ask(Op::Emit, entity, numbers, values, static_cast<int>(picture.value));
    }
    bool Place(const Entity entity, const std::array<float, 4> numbers, const Vec3 normal, const float seconds = 0.0f,
               const float turn = 0.0f)
    {
        std::array<float, SagaEngine::Scripting::kScriptDecalSettings> values{normal.x, normal.y, normal.z,
            2.0f, 3.0f, 0.5f, turn, 1.0f, 0.0f, 0.0f, 0.8f, -1.0f, 0.5f, seconds, 1.0f};
        return Ask(Op::PlaceDecal, entity, numbers, values);
    }
    void Draw(const float seconds)
    {
        view.particleEmitters.clear();
        view.decals.clear();
        effects.Draw(view, seconds, [this](const Entity entity)
            { return entity.value == kHero.value ? hero : std::nullopt; },
            [](const Entity entity) { return entity.value == kPicture.value ? Texture{3} : Texture::kInvalid; });
    }
};
} // namespace

TEST(RuntimeGraphicsEffectsTests, ParticlesFollowTheirObjectAndLiveOnAfterIt)
{
    Stage stage;
    EXPECT_FALSE(stage.effects.InUse());
    ASSERT_TRUE(stage.Emit(kHero, {1.0f, 0.0f, 0.0f, 0.0f}, 0.0f, kPicture));
    EXPECT_GT(stage.answer[0], 0.0f);
    stage.hero->position = {5.0f, 0.0f, 0.0f};
    stage.hero->box.rotation = SagaEngine::Math::Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, std::numbers::pi_v<float> / 2);
    // The first frame counts as a short one.
    stage.Draw(3.0f);
    ASSERT_EQ(stage.view.particleEmitters.size(), 1u);
    const auto first = stage.view.particleEmitters[0];
    EXPECT_LT(first.time, 0.1f);
    EXPECT_NE(first.id, 0u);
    EXPECT_EQ(first.maxParticles, 16384u);
    EXPECT_EQ(first.texture, Texture{3});
    EXPECT_NEAR(first.coneAngle, std::numbers::pi_v<float> / 2, 1.0e-4f);
    ExpectAt(first.position, {5.0f, 0.0f, -1.0f});
    ExpectAt(first.direction, {0.0f, 0.0f, -1.0f});

    // Switched off it hides; its clock goes on.
    stage.hero->active = false;
    stage.Draw(1.0f);
    EXPECT_TRUE(stage.view.particleEmitters.empty());
    stage.hero->active = true;
    stage.Draw(1.0f);
    ASSERT_EQ(stage.view.particleEmitters.size(), 1u);
    EXPECT_FLOAT_EQ(stage.view.particleEmitters[0].time, first.time + 2.0f);

    // Gone: no more births, and the last ones fly where they are.
    stage.hero.reset();
    stage.Draw(0.5f);
    ASSERT_EQ(stage.view.particleEmitters.size(), 1u);
    EXPECT_FLOAT_EQ(stage.view.particleEmitters[0].duration, first.time + 2.0f);
    ExpectAt(stage.view.particleEmitters[0].position, {5.0f, 0.0f, -1.0f});
    stage.Draw(0.6f);
    EXPECT_FALSE(stage.effects.InUse());
}

TEST(RuntimeGraphicsEffectsTests, ABurstStaysWhereItBegan)
{
    Stage stage;
    stage.told = {1.0f, 2.0f, 3.0f};
    // Destroyed before the next frame, it still shows where it was.
    ASSERT_TRUE(stage.Emit(kHero, {0.0f, 1.0f, 0.0f, 1.0f}, 0.05f));
    stage.hero.reset();
    stage.Draw(0.02f);
    ASSERT_EQ(stage.view.particleEmitters.size(), 1u);
    ExpectAt(stage.view.particleEmitters[0].position, {1.0f, 3.0f, 3.0f});
    EXPECT_FLOAT_EQ(stage.view.particleEmitters[0].duration, 0.05f);
    stage.Draw(0.5f);
    EXPECT_EQ(stage.view.particleEmitters.size(), 1u);
    stage.Draw(0.6f);
    EXPECT_FALSE(stage.effects.InUse());

    // And it does not follow.
    stage.hero = RuntimeGraphicsPlace{};
    ASSERT_TRUE(stage.Emit(kHero, {0.0f, 0.0f, 0.0f, 1.0f}, 0.05f));
    stage.Draw(0.01f);
    stage.hero->position = {9.0f, 0.0f, 0.0f};
    stage.Draw(0.01f);
    ExpectAt(stage.view.particleEmitters[0].position, {0.0f, 0.0f, 0.0f});
}

TEST(RuntimeGraphicsEffectsTests, EmittersStopByNumberOrObject)
{
    Stage stage;
    ASSERT_TRUE(stage.Emit(kHero, {}));
    const int first = static_cast<int>(stage.answer[0]);
    ASSERT_TRUE(stage.Emit({}, {4.0f, 0.0f, 0.0f, 1.0f}));
    stage.Draw(0.01f);
    stage.Draw(0.5f);
    ASSERT_TRUE(stage.Ask(Op::StopEmitting, {}, {}, {}, first));
    EXPECT_FLOAT_EQ(stage.answer[0], 1.0f);
    stage.Draw(0.1f);
    EXPECT_EQ(stage.view.particleEmitters.size(), 2u);
    stage.Draw(1.0f);
    ASSERT_EQ(stage.view.particleEmitters.size(), 1u);
    ExpectAt(stage.view.particleEmitters[0].position, {4.0f, 0.0f, 0.0f});
    ASSERT_TRUE(stage.Ask(Op::StopEmitting, {}, {}, {}, first));
    EXPECT_FLOAT_EQ(stage.answer[0], 0.0f);

    ASSERT_TRUE(stage.Emit(kHero, {}));
    stage.Draw(0.1f);
    ASSERT_TRUE(stage.Ask(Op::StopEmitting, kHero, {1.0f}));
    stage.Draw(0.1f);
    EXPECT_EQ(stage.view.particleEmitters.size(), 1u);
    EXPECT_FALSE(stage.Ask(Op::StopEmitting, {}, {}));
    EXPECT_FALSE(stage.Ask(Op::Emit, kHero, {}));

    for (std::size_t count = 0; count < RuntimeGraphicsEffects::kMaxEmitters + 5; ++count)
        ASSERT_TRUE(stage.Emit({}, {}));
    stage.Draw(0.1f);
    EXPECT_EQ(stage.view.particleEmitters.size(), RuntimeGraphicsEffects::kMaxEmitters);
    stage.effects.Reset();
    EXPECT_FALSE(stage.effects.InUse());
}

TEST(RuntimeGraphicsEffectsTests, DecalsLieOnTheSurfaceAndMoveWithIt)
{
    Stage stage;
    // On a wall that looks along x the picture stands upright.
    ASSERT_TRUE(stage.Place({}, {1.0f, 2.0f, 3.0f}, {5.0f, 0.0f, 0.0f}));
    stage.Draw(0.0f);
    ASSERT_EQ(stage.view.decals.size(), 1u);
    const auto wall = stage.view.decals[0];
    ExpectAt(Column(wall, 0), {0.0f, 0.0f, -2.0f});
    ExpectAt(Column(wall, 1), {0.0f, 3.0f, 0.0f});
    ExpectAt(Column(wall, 2), {0.5f, 0.0f, 0.0f});
    ExpectAt(Column(wall, 3), {1.0f, 2.0f, 3.0f});
    EXPECT_FLOAT_EQ(wall.color[3], 0.8f);
    EXPECT_FLOAT_EQ(wall.roughness, -1.0f);
    EXPECT_FLOAT_EQ(wall.metallic, 0.5f);
    EXPECT_EQ(wall.texture, Texture::kInvalid);

    // On the floor its top points forward; turned a quarter, to the left.
    stage.effects.Reset();
    ASSERT_TRUE(stage.Place({}, {}, {0.0f, 1.0f, 0.0f}));
    ASSERT_TRUE(stage.Place({}, {}, {0.0f, 1.0f, 0.0f}, 0.0f, 90.0f));
    stage.Draw(0.0f);
    ExpectAt(Column(stage.view.decals[0], 0), {2.0f, 0.0f, 0.0f});
    ExpectAt(Column(stage.view.decals[0], 1), {0.0f, 0.0f, -3.0f});
    ExpectAt(Column(stage.view.decals[1], 1), {-3.0f, 0.0f, 0.0f});

    // One on an object keeps its place there.
    stage.effects.Reset();
    stage.hero->position = {10.0f, 0.0f, 0.0f};
    ASSERT_TRUE(stage.Place(kHero, {11.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}));
    stage.Draw(0.0f);
    ExpectAt(Column(stage.view.decals[0], 3), {11.0f, 0.0f, 0.0f});
    stage.hero->position = {0.0f, 5.0f, 0.0f};
    stage.hero->box.rotation = SagaEngine::Math::Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, std::numbers::pi_v<float> / 2);
    stage.Draw(0.0f);
    ExpectAt(Column(stage.view.decals[0], 3), {0.0f, 5.0f, -1.0f});
    ExpectAt(Column(stage.view.decals[0], 2), {0.0f, 0.0f, -0.5f});
    stage.hero.reset();
    stage.Draw(0.0f);
    EXPECT_FALSE(stage.effects.InUse());
    EXPECT_FALSE(stage.Place({}, {}, {}));
}

TEST(RuntimeGraphicsEffectsTests, MarksGoUnderAnObjectAndFadeAway)
{
    Stage stage;
    stage.hero->box = {{0.0f, 1.0f, 0.0f}, SagaEngine::Math::Quat::Identity(), {0.5f, 1.0f, 0.5f}};
    ASSERT_TRUE(stage.Place(kHero, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}, 3.0f));
    stage.Draw(1.0f);
    // The box begins just above the feet at height 0 and goes down.
    ExpectAt(Column(stage.view.decals[0], 3), {0.0f, -0.15f, 0.0f});
    EXPECT_FLOAT_EQ(stage.view.decals[0].color[3], 0.8f);
    stage.hero.reset();
    stage.Draw(1.5f);
    ASSERT_EQ(stage.view.decals.size(), 1u);
    EXPECT_NEAR(stage.view.decals[0].color[3], 0.4f, 1.0e-4f);
    stage.Draw(0.6f);
    EXPECT_FALSE(stage.effects.InUse());

    // Removing starts from how much is seen now.
    ASSERT_TRUE(stage.Place({}, {}, {0.0f, 1.0f, 0.0f}));
    const int mark = static_cast<int>(stage.answer[0]);
    ASSERT_TRUE(stage.Place({}, {}, {0.0f, 1.0f, 0.0f}));
    stage.Draw(5000.0f);
    EXPECT_EQ(stage.view.decals.size(), 2u);
    ASSERT_TRUE(stage.Ask(Op::RemoveDecal, {}, {2.0f}, {}, mark));
    EXPECT_FLOAT_EQ(stage.answer[0], 1.0f);
    stage.Draw(1.0f);
    EXPECT_NEAR(stage.view.decals[0].color[3], 0.4f, 1.0e-4f);
    EXPECT_FLOAT_EQ(stage.view.decals[1].color[3], 0.8f);
    ASSERT_TRUE(stage.Ask(Op::RemoveDecal, {}, {}));
    EXPECT_FALSE(stage.effects.InUse());
    ASSERT_TRUE(stage.Ask(Op::RemoveDecal, {}, {}, {}, mark));
    EXPECT_FLOAT_EQ(stage.answer[0], 0.0f);
}
