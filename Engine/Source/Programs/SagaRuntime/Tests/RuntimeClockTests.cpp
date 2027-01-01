// SPDX-License-Identifier: MPL-2.0

#include "RuntimeGameplaySession.h"
#include "RuntimeNetSessionTestsSupport.h"

#include <gtest/gtest.h>

#include <limits>

namespace
{
using namespace SagaRuntimeApp;
namespace Play = SagaRuntime::Play;
using Op = SagaEngine::Scripting::ScriptClockOperation;

class MenuTarget final : public Play::INamedActionTarget
{
public:
    bool InvokeNamedAction(std::string_view, std::string_view, std::string_view) override { return true; }
};

TEST(RuntimeClock, FixedStepAtEverySpeedAndNoPausedInputOnResume)
{
    RuntimeWorld world({});
    RuntimeScriptInputPort input(RuntimeScriptInputPort::Policy{{"demo", {"Use"}}});
    MenuTarget target;
    Play::ScriptEventBindingDispatcher dispatcher(target);
    RuntimeTriggerSession triggers(world, dispatcher);
    SagaEngine::Scripting::ScriptStateContext context{};
    context.behaviorId = "demo";
    const auto pressed = [&] {
        return input.Query(context, "Use", SagaEngine::Scripting::ScriptLogicalInputState::Pressed).value;
    };
    int updates = 0;
    int presses = 0;
    int menuPresses = 0;
    RuntimeGameClock clock;
    RuntimeGameplaySession session(world, input, triggers, [&](double dt) {
        EXPECT_DOUBLE_EQ(dt, 1.0 / 60);
        ++updates;
        if (pressed()) ++presses;
        return true;
    }, [] { return RuntimeGameplayOwnershipCounters{}; });
    session.UseClock(clock, [&] {
        if (pressed()) ++menuPresses;
        return true;
    });
    ASSERT_TRUE(clock.SetSpeed(0.5));
    ASSERT_TRUE(session.Advance(1.0 / 60, {"Use"}));
    EXPECT_EQ(updates, 0);
    ASSERT_TRUE(session.Advance(1.0 / 60));
    EXPECT_EQ(updates, 1);
    EXPECT_EQ(presses, 1);
    ASSERT_TRUE(clock.Freeze(0.1F));
    ASSERT_TRUE(session.Advance(0.1, {"Use"}));
    EXPECT_EQ(menuPresses, 1);
    EXPECT_EQ(updates, 1);
    EXPECT_DOUBLE_EQ(clock.Speed(), 0.5);
    ASSERT_TRUE(session.Advance(2.0 / 60));
    EXPECT_EQ(updates, 2);
    EXPECT_EQ(presses, 1);
    ASSERT_TRUE(clock.SetSpeed(4));
    ASSERT_TRUE(session.Advance(1.0 / 60, {"Use"}));
    EXPECT_EQ(updates, 6);
    EXPECT_EQ(presses, 2);
    EXPECT_EQ(session.TickCount(), 6U);
}

TEST(RuntimeClock, InvalidRequestsLeaveTimeAloneAndScenesStartAtNormalSpeed)
{
    RuntimeControlPort control;
    double result = 0;
    ASSERT_TRUE(control.Clock(Op::SetSpeed, 0.25, result));
    EXPECT_FALSE(control.Clock(Op::SetSpeed, -1, result));
    EXPECT_FALSE(control.Clock(Op::SetSpeed, 5, result));
    EXPECT_FALSE(control.Clock(Op::Freeze, std::numeric_limits<double>::infinity(), result));
    ASSERT_TRUE(control.Clock(Op::SetSpeed, 0, result));
    EXPECT_DOUBLE_EQ(result, 0);
    ASSERT_TRUE(control.Clock(Op::Freeze, 0.1, result));
    EXPECT_DOUBLE_EQ(control.GameClock().Advance(1), 0);
    ASSERT_TRUE(control.Clock(Op::RealSeconds, 0, result));
    EXPECT_DOUBLE_EQ(result, 1);
    ASSERT_TRUE(control.Clock(Op::Resume, 0, result));
    EXPECT_DOUBLE_EQ(result, 0.25);
    control.SetCurrentScene("Next");
    EXPECT_DOUBLE_EQ(control.GameClock().Speed(), 1);
    EXPECT_DOUBLE_EQ(control.GameClock().RealSeconds(), 0);
    control.SetScenes({}, RuntimeSceneRule::PlayersFollowServer);
    EXPECT_FALSE(control.Clock(Op::SetSpeed, 0.5, result));
    EXPECT_TRUE(control.Clock(Op::Speed, 0, result));
    EXPECT_DOUBLE_EQ(result, 1);
}

TEST(RuntimeClock, ServerSpeedReachesPlayersIncludingOneJoiningDuringPause)
{
    using namespace RuntimeNetSessionTestsSupport;
    RuntimeGameClock server, ada, bora, late;
    Arena arena;
    arena.server.net->UseClock(server);
    arena.ada.net->UseClock(ada);
    arena.bora.net->UseClock(bora);
    ASSERT_TRUE(server.SetSpeed(0.5));
    arena.Run(5);
    EXPECT_DOUBLE_EQ(ada.Speed(), 0.5);
    EXPECT_DOUBLE_EQ(bora.Speed(), 0.5);
    ASSERT_TRUE(server.SetSpeed(0));
    Process player(Client("Cem"), arena.network, "10.0.0.13");
    player.net->UseClock(late);
    arena.JoinLate(player);
    ASSERT_TRUE(player.net->Ready());
    EXPECT_DOUBLE_EQ(late.Speed(), 0);
    EXPECT_DOUBLE_EQ(ada.Speed(), 0);
    server.Resume();
    arena.JoinLate(player);
    EXPECT_DOUBLE_EQ(late.Speed(), 0.5);
    EXPECT_DOUBLE_EQ(bora.Speed(), 0.5);
}
} // namespace
