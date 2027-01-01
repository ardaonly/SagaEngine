// SPDX-License-Identifier: MPL-2.0

#include "RuntimeGraphicsAreas.h"

#include <gtest/gtest.h>

#include <map>
#include <numbers>

using namespace SagaRuntimeApp;

namespace
{
using Op = SagaEngine::Scripting::ScriptGraphicsOperation;
using Entity = RuntimeGraphicsAreas::Entity;
using Vec3 = RuntimeGraphicsAreas::Vec3;

constexpr Entity kHall{1};
constexpr Entity kRoom{2};
constexpr Entity kFar{3};
constexpr float kReflections = 0.0f;
constexpr float kIndirect = 1.0f;

[[nodiscard]] RuntimeGraphicsPlace Filling(const Vec3 center, const Vec3 half)
{
    return {{center, SagaEngine::Math::Quat::Identity(), half}, true, center};
}

struct Stage
{
    RuntimeGraphicsAreas areas;
    std::map<std::uint64_t, RuntimeGraphicsPlace> places{
        {kHall.value, Filling({0.0f, 0.0f, 0.0f}, {10.0f, 10.0f, 10.0f})},
        {kRoom.value, Filling({5.0f, 0.0f, 0.0f}, {2.0f, 2.0f, 2.0f})},
        {kFar.value, Filling({50.0f, 0.0f, 0.0f}, {2.0f, 2.0f, 2.0f})}};
    Vec3 camera{};
    Vec3 sky{0.1f, 0.2f, 0.3f};
    std::array<float, 4> answer{};
    SagaEngine::Render::Scene::RenderView view;

    bool Ask(const Op op, const Entity entity = {}, const std::array<float, 4> numbers = {}, const int volume = 0)
    {
        answer = {};
        return areas.Command({op, entity, volume, numbers, {}, {}, {}}, answer);
    }
    bool Draw(const float seconds = 0.0f)
    {
        view = {};
        view.environment.sky.zenithColor = sky;
        return areas.Light(view, camera, seconds, [this](const Entity entity) -> std::optional<RuntimeGraphicsPlace>
        {
            const auto found = places.find(entity.value);
            return found == places.end() ? std::nullopt : std::optional{found->second};
        });
    }
    [[nodiscard]] const auto& Probe() const { return view.environment.probe; }
    [[nodiscard]] const auto& Volume() const { return view.environment.irradiance; }
};
} // namespace

TEST(RuntimeGraphicsAreasTests, TheSmallestPlaceAroundTheCameraCounts)
{
    Stage stage;
    EXPECT_FALSE(stage.areas.InUse());
    ASSERT_TRUE(stage.Ask(Op::AddLightArea, kHall, {kReflections, 2.0f}));
    ASSERT_TRUE(stage.Ask(Op::AddLightArea, kRoom, {kReflections, 1.0f}));
    ASSERT_TRUE(stage.Ask(Op::AddLightArea, kFar, {kReflections, 1.0f}));
    EXPECT_TRUE(stage.Draw());
    EXPECT_TRUE(stage.Probe().enabled);
    EXPECT_FALSE(stage.Probe().followsLight);
    EXPECT_FALSE(stage.Volume().enabled);
    EXPECT_FLOAT_EQ(stage.Probe().boxMax.x, 10.0f);
    EXPECT_FLOAT_EQ(stage.Probe().blendDistance, 2.0f);
    const auto first = stage.Probe().revision;
    EXPECT_FALSE(stage.Draw(5.0f));
    EXPECT_EQ(stage.Probe().revision, first);

    // Into the room: at once, with its own middle.
    stage.camera = {5.0f, 0.0f, 0.0f};
    EXPECT_TRUE(stage.Draw());
    EXPECT_FLOAT_EQ(stage.Probe().position.x, 5.0f);
    EXPECT_NE(stage.Probe().revision, first);

    // Outside them all it stays with the last one, until in another.
    stage.camera = {30.0f, 0.0f, 0.0f};
    EXPECT_FALSE(stage.Draw());
    EXPECT_FLOAT_EQ(stage.Probe().position.x, 5.0f);
    stage.camera = {50.0f, 0.0f, 0.0f};
    EXPECT_TRUE(stage.Draw());
    EXPECT_FLOAT_EQ(stage.Probe().position.x, 50.0f);

    // Gone or switched off, the nearest of the others takes over.
    stage.places.erase(kFar.value);
    EXPECT_TRUE(stage.Draw());
    EXPECT_FLOAT_EQ(stage.Probe().boxMax.x, 10.0f);
    stage.places.at(kHall.value).active = false;
    EXPECT_TRUE(stage.Draw());
    EXPECT_FLOAT_EQ(stage.Probe().boxMax.x, 7.0f);
    stage.places.at(kRoom.value).active = false;
    EXPECT_FALSE(stage.Draw());
    EXPECT_FALSE(stage.Probe().enabled);
}

TEST(RuntimeGraphicsAreasTests, ChangingLightIsDrawnAgainNowAndThen)
{
    Stage stage;
    ASSERT_TRUE(stage.Ask(Op::AddLightArea, kHall, {kReflections, 1.0f}));
    ASSERT_TRUE(stage.Ask(Op::AddLightArea, kHall, {kIndirect, 1.0f}));
    EXPECT_TRUE(stage.Draw());
    EXPECT_TRUE(stage.Volume().enabled);
    const auto probe = stage.Probe().revision;
    const auto volume = stage.Volume().revision;

    // A sky that changes on each of forty frames in two seconds.
    for (int frame = 0; frame < 40; ++frame)
    {
        stage.sky.x += 0.01f;
        (void)stage.Draw(0.05f);
    }
    EXPECT_GE(stage.Probe().revision - probe, 1u);
    EXPECT_LE(stage.Probe().revision - probe, 2u);
    EXPECT_GE(stage.Volume().revision - volume, 3u);
    EXPECT_LE(stage.Volume().revision - volume, 4u);

    // The last change is not forgotten once it stands still.
    (void)stage.Draw(1.0f);
    EXPECT_FALSE(stage.Draw(1.0f));
    EXPECT_FALSE(stage.Draw(10.0f));

    // So is a place that moves.
    stage.places.at(kHall.value).box.center.x = 1.0f;
    EXPECT_TRUE(stage.Draw(1.0f));
    EXPECT_FLOAT_EQ(stage.Volume().boxMax.x, 11.0f);
}

TEST(RuntimeGraphicsAreasTests, ScriptsAskForItAndTakeItAway)
{
    Stage stage;
    EXPECT_FALSE(stage.Ask(Op::AddLightArea, {}, {kReflections, 1.0f}));
    EXPECT_FALSE(stage.Ask(Op::AddLightArea, kHall, {2.0f, 1.0f}));
    EXPECT_FALSE(stage.Ask(Op::AddLightArea, kHall, {kReflections, -1.0f}));
    EXPECT_FALSE(stage.Ask(Op::RemoveLightArea));
    ASSERT_TRUE(stage.Ask(Op::AddLightArea, kHall, {kReflections, 1.0f}));
    EXPECT_TRUE(stage.Draw());
    EXPECT_FALSE(stage.Draw(0.01f));
    ASSERT_TRUE(stage.Ask(Op::RefreshLight));
    EXPECT_TRUE(stage.Draw(0.01f));
    EXPECT_FALSE(stage.Draw(0.01f));
    ASSERT_TRUE(stage.Ask(Op::RefreshLightEvery, {}, {0.5f}));
    EXPECT_FALSE(stage.Draw(0.3f));
    EXPECT_TRUE(stage.Draw(0.3f));

    // Asking again for the same object takes the place of the first.
    ASSERT_TRUE(stage.Ask(Op::AddLightArea, kHall, {kReflections, 3.0f}));
    const int area = static_cast<int>(stage.answer[0]);
    (void)stage.Draw();
    EXPECT_FLOAT_EQ(stage.Probe().blendDistance, 3.0f);
    ASSERT_TRUE(stage.Ask(Op::RemoveLightArea, {}, {}, area));
    EXPECT_FLOAT_EQ(stage.answer[0], 1.0f);
    EXPECT_FALSE(stage.areas.InUse());
    ASSERT_TRUE(stage.Ask(Op::RemoveLightArea, {}, {}, area));
    EXPECT_FLOAT_EQ(stage.answer[0], 0.0f);

    ASSERT_TRUE(stage.Ask(Op::AddLightArea, kHall, {kReflections, 1.0f}));
    ASSERT_TRUE(stage.Ask(Op::AddLightArea, kHall, {kIndirect, 1.0f}));
    (void)stage.Draw();
    const auto before = stage.Probe().revision;
    ASSERT_TRUE(stage.Ask(Op::RemoveLightArea, kHall));
    EXPECT_FALSE(stage.areas.InUse());

    // A new scene never passes for the last one.
    ASSERT_TRUE(stage.Ask(Op::AddLightArea, kHall, {kReflections, 1.0f}));
    stage.areas.Reset();
    EXPECT_FALSE(stage.areas.InUse());
    ASSERT_TRUE(stage.Ask(Op::AddLightArea, kHall, {kReflections, 1.0f}));
    EXPECT_TRUE(stage.Draw());
    EXPECT_NE(stage.Probe().revision, before);
}

TEST(RuntimeGraphicsAreasTests, ATurnedPlaceFillsTheBoxAroundIt)
{
    Stage stage;
    stage.places.at(kRoom.value) = {{{0.0f, 0.0f, 0.0f},
        SagaEngine::Math::Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, std::numbers::pi_v<float> / 2), {4.0f, 1.0f, 2.0f}},
        true, {}};
    ASSERT_TRUE(stage.Ask(Op::AddLightArea, kRoom, {kIndirect, 1.0f}));
    EXPECT_TRUE(stage.Draw());
    EXPECT_NEAR(stage.Volume().boxMax.x, 2.0f, 1.0e-4f);
    EXPECT_NEAR(stage.Volume().boxMax.y, 1.0f, 1.0e-4f);
    EXPECT_NEAR(stage.Volume().boxMin.z, -4.0f, 1.0e-4f);
}
