// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeSubscenesTests.cpp
/// @brief Opening, timing and closing the scenes that play inside another.

#include "RuntimeSubscenes.h"

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <string>

namespace
{
using namespace SagaRuntimeApp;
using Op = SagaEngine::Scripting::ScriptSubsceneOperation;

struct Played
{
    std::size_t scene = 0;
    double seconds = 0.0;
    int stops = 0;
    bool ended = false;
    bool fails = false;
};

class FakeScene final : public RuntimeSubscene
{
public:
    explicit FakeScene(Played& played) : played_(played) {}
    bool Advance(const double seconds) override
    {
        played_.seconds += seconds;
        return !played_.fails;
    }
    bool Ended() const override { return played_.ended; }
    void Stop() override { ++played_.stops; }

private:
    Played& played_;
};

class RuntimeSubscenesTest : public ::testing::Test
{
protected:
    RuntimeSubscenesTest()
    {
        control.SetScenes({{"menu.scene", "Menu"}, {"level-2.scene", "Level2"}}, RuntimeSceneRule::Allowed);
    }

    std::int64_t Open(const std::string& scene, const std::int64_t replaced = 0)
    {
        double id = 0.0;
        return subscenes.Command(Op::Open, replaced, scene, 0.0, id) ? static_cast<std::int64_t>(id) : 0;
    }
    bool IsOpen(const std::int64_t id)
    {
        double open = 0.0;
        EXPECT_TRUE(subscenes.Command(Op::IsOpen, id, {}, 0.0, open));
        return open == 1.0;
    }
    bool SetSpeed(const std::int64_t id, const double speed)
    {
        double ignored = 0.0;
        return subscenes.Command(Op::SetSpeed, id, {}, speed, ignored);
    }
    void Close(const std::int64_t id)
    {
        double ignored = 0.0;
        EXPECT_TRUE(subscenes.Command(Op::Close, id, {}, 0.0, ignored));
    }

    RuntimeControlPort control;
    std::map<std::int64_t, Played> played;
    bool refuse = false;
    RuntimeSubscenes subscenes{control,
        [this](const std::size_t scene, const std::int64_t id, std::string& problem) -> std::unique_ptr<RuntimeSubscene>
        {
            if (refuse)
            {
                problem = "Refused by the test.";
                return nullptr;
            }
            played[id].scene = scene;
            return std::make_unique<FakeScene>(played[id]);
        }};
};

TEST_F(RuntimeSubscenesTest, StartsInTheNextFrameAndKeepsItsOwnSpeed)
{
    const auto id = Open("level 2");
    ASSERT_GT(id, 0);
    EXPECT_TRUE(IsOpen(id));
    EXPECT_TRUE(played.empty()) << "a script that opens a scene is still running";
    subscenes.Advance(0.1);
    EXPECT_EQ(played[id].scene, 1U);
    EXPECT_DOUBLE_EQ(played[id].seconds, 0.1);

    ASSERT_TRUE(SetSpeed(id, 0.5));
    subscenes.Advance(0.1);
    EXPECT_DOUBLE_EQ(played[id].seconds, 0.15);
    ASSERT_TRUE(SetSpeed(id, 0.0));
    subscenes.Advance(1.0);
    EXPECT_DOUBLE_EQ(played[id].seconds, 0.15);
    EXPECT_FALSE(SetSpeed(id, -1.0));
    EXPECT_FALSE(SetSpeed(id, 4.5));
    EXPECT_FALSE(SetSpeed(id + 1, 1.0));
}

TEST_F(RuntimeSubscenesTest, ClosesOnceAndSaysItIsClosedAtOnce)
{
    const auto id = Open("Menu");
    subscenes.Advance(0.1);
    Close(id);
    EXPECT_FALSE(IsOpen(id));
    EXPECT_EQ(played[id].stops, 0) << "it ends between frames, not inside a script's call";
    subscenes.Advance(0.1);
    EXPECT_EQ(played[id].stops, 1);
    EXPECT_DOUBLE_EQ(played[id].seconds, 0.1);
    Close(id);
    subscenes.Advance(0.1);
    EXPECT_EQ(played[id].stops, 1);
}

TEST_F(RuntimeSubscenesTest, OpensFourAtMostAndOneCanTakeAnothersPlace)
{
    std::int64_t last = 0;
    for (std::size_t index = 0; index < RuntimeSubscenes::MaximumOpen; ++index) last = Open("Menu");
    subscenes.Advance(0.1);
    EXPECT_EQ(Open("Level2"), 0);
    const auto next = Open("Level2", last);
    ASSERT_GT(next, last);
    EXPECT_FALSE(IsOpen(last));
    subscenes.Advance(0.1);
    EXPECT_EQ(played[last].stops, 1);
    EXPECT_EQ(played[next].scene, 1U);
    EXPECT_EQ(subscenes.OpenCount(), RuntimeSubscenes::MaximumOpen);
}

TEST_F(RuntimeSubscenesTest, AnUnknownSceneLeavesTheOpenOneAlone)
{
    const auto id = Open("Menu");
    EXPECT_EQ(Open("Level9", id), 0);
    EXPECT_TRUE(IsOpen(id));
}

TEST_F(RuntimeSubscenesTest, ASceneThatQuitsFailsOrCannotStartIsClosed)
{
    const auto quits = Open("Menu");
    const auto fails = Open("Menu");
    subscenes.Advance(0.1);
    played[quits].ended = true;
    played[fails].fails = true;
    subscenes.Advance(0.1);
    EXPECT_FALSE(IsOpen(quits));
    EXPECT_FALSE(IsOpen(fails));
    EXPECT_EQ(played[quits].stops, 1);
    EXPECT_EQ(played[fails].stops, 1);

    refuse = true;
    const auto refused = Open("Menu");
    EXPECT_TRUE(IsOpen(refused));
    subscenes.Advance(0.1);
    EXPECT_FALSE(IsOpen(refused));
    EXPECT_EQ(subscenes.OpenCount(), 0U);
}

TEST_F(RuntimeSubscenesTest, LeavingTheSceneOutsideClosesEverything)
{
    const auto playing = Open("Menu");
    subscenes.Advance(0.1);
    const auto waiting = Open("Level2");
    subscenes.CloseAll();
    EXPECT_EQ(played[playing].stops, 1);
    EXPECT_FALSE(played.contains(waiting));
    EXPECT_EQ(subscenes.OpenCount(), 0U);
    subscenes.Advance(0.1);
    EXPECT_FALSE(played.contains(waiting));
}

} // namespace
