// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Input/Mapping/DigitalActionMap.h>
#include <SagaEngine/Input/Mapping/GameplayInputFrame.h>

#include <gtest/gtest.h>
#include <limits>

namespace
{
using namespace SagaEngine::Input;

RawInputFrame Keys(uint64_t time, std::initializer_list<RawKeyEvent> keys = {})
{
    RawInputFrame raw;
    raw.frameTimestampUs = time;
    raw.keys = keys;
    return raw;
}

TEST(InputInteractionTests, TapAndHoldShareOneButtonWithoutOverlap)
{
    InputActionSet map;
    ASSERT_TRUE(map.Bind("Use", KeyCode::E));
    ASSERT_TRUE(map.BindInteraction("Quick", InteractionType::Tap, {"Use"}, 200));
    ASSERT_TRUE(map.BindInteraction("Charge", InteractionType::Hold, {"Use"}, 200));
    map.Advance(Keys(600000, {{KeyCode::E, true, false, {}, 1000},
                              {KeyCode::E, false, false, {}, 200999},
                              {KeyCode::E, true, false, {}, 250000},
                              {KeyCode::E, false, false, {}, 450000}}));
    EXPECT_EQ(map.Presses(), (std::vector<std::string>{"Use", "Quick", "Use", "Charge"}));
    EXPECT_TRUE(map.Held().empty());
    EXPECT_TRUE(map.Released().contains("Quick"));
    EXPECT_TRUE(map.Released().contains("Charge"));
}

TEST(InputInteractionTests, SilentPollFiresHoldsOnceInDeadlineOrder)
{
    InputActionSet map;
    ASSERT_TRUE(map.Bind("Use", KeyCode::E));
    ASSERT_TRUE(map.BindInteraction("Long", InteractionType::Hold, {"Use"}, 400));
    ASSERT_TRUE(map.BindInteraction("Short", InteractionType::Hold, {"Use"}, 200));
    map.Advance(Keys(1000, {{KeyCode::E, true, false, {}, 1000}}));
    map.Advance(Keys(200999, {{KeyCode::E, true, true, {}, 150000}}));
    EXPECT_TRUE(map.Presses().empty());
    map.Advance(Keys(450000));
    EXPECT_EQ(map.Presses(), (std::vector<std::string>{"Short", "Long"}));
    map.Advance(Keys(460000));
    EXPECT_TRUE(map.Presses().empty());
    EXPECT_TRUE(map.Held().contains("Short"));
    map.Advance(Keys(470000, {{KeyCode::E, false, false, {}, 470000}}));
    EXPECT_TRUE(map.Released().contains("Long"));
    EXPECT_TRUE(map.Released().contains("Short"));
    EXPECT_TRUE(map.Held().empty());
}

TEST(InputInteractionTests, DoubleTapChecksBothDurationsAndReleaseToPressGap)
{
    InputActionSet map;
    ASSERT_TRUE(map.Bind("Use", KeyCode::E));
    ASSERT_TRUE(map.BindInteraction("Double", InteractionType::DoubleTap, {"Use"}, 80, 120));
    const auto tap = [&](uint64_t start, uint64_t length) {
        map.Advance(Keys(start + length, {{KeyCode::E, true, false, {}, start},
                                        {KeyCode::E, false, false, {}, start + length}}));
        return map.Released().contains("Double");
    };
    EXPECT_FALSE(tap(1000, 50000));
    EXPECT_TRUE(tap(171000, 79000));
    EXPECT_FALSE(tap(300000, 1000));
    EXPECT_FALSE(tap(421001, 1000)); // one microsecond too late, starts a new pair
    EXPECT_FALSE(tap(425000, 80000)); // second tap too long
    EXPECT_FALSE(tap(510000, 1000));
    EXPECT_TRUE(tap(520000, 1000));
}

TEST(InputInteractionTests, ChordUsesLogicalHoldsAcrossDevicesAndReleasesOnFirstUp)
{
    InputActionSet map;
    ASSERT_TRUE(map.Bind("Select", MouseButton::Left));
    ASSERT_TRUE(map.Bind("Modifier", KeyCode::E));
    ASSERT_TRUE(map.Bind("Modifier", GamepadButton::South));
    ASSERT_TRUE(map.BindInteraction("Multi", InteractionType::Chord, {"Modifier", "Select"}));
    auto raw = Keys(50, {{KeyCode::E, true, false, {}, 20}, {KeyCode::E, false, false, {}, 40}});
    raw.mouseButtons = {{MouseButton::Left, true, 0, 0, 1, 10}};
    raw.gamepadButtons = {{7, GamepadButton::South, true, 30}};
    map.Advance(raw);
    EXPECT_EQ(map.Presses(), (std::vector<std::string>{"Select", "Modifier", "Multi"}));
    EXPECT_TRUE(map.Held().contains("Multi"));
    raw = Keys(100);
    raw.gamepadConnections = {{7, false, 80}};
    map.Advance(raw);
    EXPECT_TRUE(map.Released().contains("Multi"));
    EXPECT_TRUE(map.Held().contains("Select"));
    map.Advance(Keys(150, {{KeyCode::E, true, false, {}, 110}}));
    EXPECT_TRUE(map.Held().contains("Multi"));
}

TEST(InputInteractionTests, ComboKeepsOverlappingPrefixesAndExpiresLateSteps)
{
    InputActionSet map;
    ASSERT_TRUE(map.Bind("A", KeyCode::A));
    ASSERT_TRUE(map.Bind("B", KeyCode::B));
    ASSERT_TRUE(map.BindInteraction("Chain", InteractionType::Combo, {"A", "B", "A"}, 0, 50));
    map.Advance(Keys(100));
    for (const auto key : {KeyCode::A, KeyCode::A, KeyCode::B, KeyCode::A, KeyCode::B, KeyCode::A})
        map.Tap(key);
    EXPECT_EQ(map.Presses(), (std::vector<std::string>{"A", "A", "B", "A", "Chain", "B", "A", "Chain"}));
    map.Advance(Keys(50101));
    map.Tap(KeyCode::B);
    map.Tap(KeyCode::A);
    EXPECT_FALSE(map.Released().contains("Chain"));
}

TEST(InputInteractionTests, CancellationAndContextSwitchesCannotCompletePendingInput)
{
    InputActionSet map;
    ASSERT_TRUE(map.DefineContext("Menu", 10, true));
    ASSERT_TRUE(map.Bind("Use", KeyCode::E));
    ASSERT_TRUE(map.BindInteraction("Quick", InteractionType::Tap, {"Use"}, 100));
    ASSERT_TRUE(map.BindInteraction("Pair", InteractionType::DoubleTap, {"Use"}, 100, 300));
    ASSERT_TRUE(map.BindInteraction("Long", InteractionType::Hold, {"Use"}, 100));
    map.Tap(KeyCode::E);
    ASSERT_TRUE(map.PushContext("Menu"));
    map.Advance(Keys(1000));
    ASSERT_TRUE(map.PopContext("Menu"));
    map.Advance(Keys(2000));
    map.Tap(KeyCode::E);
    EXPECT_FALSE(map.Released().contains("Pair"));
    map.Advance(Keys(3000, {{KeyCode::E, true, false, {}, 3000}}));
    ASSERT_TRUE(map.PushContext("Menu"));
    map.Advance(Keys(4000));
    EXPECT_TRUE(map.Presses().empty());
    EXPECT_FALSE(map.Released().contains("Quick"));
    map.Cancel();
    ASSERT_TRUE(map.PopContext("Menu"));
    map.Advance(Keys(200000, {{KeyCode::E, true, false, {}, 10000}}));
    EXPECT_TRUE(map.Held().contains("Long"));
    map.Cancel();
    EXPECT_TRUE(map.Presses().empty());
    EXPECT_TRUE(map.Released().contains("Long"));
    EXPECT_TRUE(map.Held().empty());
}

TEST(InputInteractionTests, GamepadHoldAtTheDeadlineIsIndependentOfPollGrouping)
{
    for (bool split : {false, true})
    {
        InputActionSet map;
        ASSERT_TRUE(map.Bind("Use", GamepadButton::South));
        ASSERT_TRUE(map.BindInteraction("Charge", InteractionType::Hold, {"Use"}, 100));
        RawInputFrame raw;
        raw.gamepadButtons = {{7, GamepadButton::South, true, 10000}};
        if (split)
        {
            raw.frameTimestampUs = 10000;
            map.Advance(raw);
            raw.Clear();
        }
        raw.frameTimestampUs = 110000;
        raw.gamepadButtons.push_back({7, GamepadButton::South, false, 110000});
        map.Advance(raw);
        EXPECT_TRUE(map.Released().contains("Charge"));
        EXPECT_TRUE(map.Held().empty());
    }
}

TEST(InputInteractionTests, DisconnectIsNotATap)
{
    InputActionSet map;
    ASSERT_TRUE(map.Bind("Use", GamepadButton::South));
    ASSERT_TRUE(map.BindInteraction("Tap", InteractionType::Tap, {"Use"}, 100));
    auto raw = Keys(2000);
    raw.gamepadButtons = {{42, GamepadButton::South, true, 1000}};
    raw.gamepadConnections = {{42, false, 1500}};
    map.Advance(raw);
    EXPECT_EQ(map.Presses(), std::vector<std::string>{"Use"});
    EXPECT_TRUE(map.Held().empty());
}

TEST(InputInteractionTests, StreamClockDoesNotWrapOrRunBackwards)
{
    InputActionSet map;
    ASSERT_TRUE(map.Bind("Use", KeyCode::E));
    ASSERT_TRUE(map.BindInteraction("Hold", InteractionType::Hold, {"Use"}, 1));
    constexpr auto end = std::numeric_limits<uint64_t>::max();
    map.Advance(Keys(end - 999, {{KeyCode::E, true, false, {}, end - 1000}}));
    map.Advance(Keys(1));
    EXPECT_FALSE(map.Held().contains("Hold"));
    map.Advance(Keys(end));
    EXPECT_TRUE(map.Held().contains("Hold"));
}

TEST(InputInteractionTests, NumericStreamEmitsOneHeldEventPerTickAndKeepsBindingsOnCancel)
{
    auto game = std::make_shared<InputActionMap>("Game");
    game->Bind(10, KeyChord{KeyCode::E});
    InputActionMapStack stack;
    stack.Push(game);
    InputActionResolver resolver;
    ASSERT_TRUE(resolver.BindInteraction({20, InteractionType::Hold, {10}, 50}));
    GameplayInputFrame frame;
    resolver.Advance(stack, Keys(60000, {{KeyCode::E, true, false, {}, 1}}), 7, frame.actions);
    EXPECT_TRUE(frame.WasPressed(20));
    ASSERT_EQ(frame.actions.size(), 2U);
    frame.Clear();
    resolver.Advance(stack, Keys(70000), 8, frame.actions);
    ASSERT_EQ(frame.actions.size(), 2U);
    for (const auto& action : frame.actions)
    {
        EXPECT_EQ(action.tick, 8U);
        EXPECT_EQ(action.state, ActionState::Held);
    }
    resolver.Cancel(9, frame.actions);
    EXPECT_TRUE(frame.WasReleased(20));
    frame.Clear();
    resolver.Advance(stack, Keys(50000, {{KeyCode::E, true, false, {}, 0}}), 10, frame.actions);
    EXPECT_TRUE(frame.WasPressed(20));
}

TEST(InputInteractionTests, PollFrequencyDoesNotChangeOrderedTriggerResults)
{
    // The same event trace is replayed at several frame rates and as one stalled frame.
    const std::vector<RawKeyEvent> trace{
        {KeyCode::A, true, false, {}, 10000}, {KeyCode::A, false, false, {}, 50000},
        {KeyCode::A, true, false, {}, 100000}, {KeyCode::B, true, false, {}, 110000},
        {KeyCode::A, false, false, {}, 130000}, {KeyCode::B, false, false, {}, 140000},
        {KeyCode::A, true, false, {}, 200000}, {KeyCode::A, false, false, {}, 450000}};
    for (const uint64_t step : {1000, 6944, 16667, 33333, 500000})
    {
        InputActionSet map;
        ASSERT_TRUE(map.Bind("A", KeyCode::A));
        ASSERT_TRUE(map.Bind("B", KeyCode::B));
        ASSERT_TRUE(map.BindInteraction("Tap", InteractionType::Tap, {"A"}, 100));
        ASSERT_TRUE(map.BindInteraction("Hold", InteractionType::Hold, {"A"}, 100));
        ASSERT_TRUE(map.BindInteraction("Double", InteractionType::DoubleTap, {"A"}, 100, 100));
        ASSERT_TRUE(map.BindInteraction("Chord", InteractionType::Chord, {"A", "B"}));
        ASSERT_TRUE(map.BindInteraction("Combo", InteractionType::Combo, {"A", "B", "A"}, 0, 150));
        std::vector<std::string> observed;
        auto next = trace.begin();
        for (uint64_t now = step; next != trace.end(); now += step)
        {
            auto raw = Keys(now);
            while (next != trace.end() && next->timestampUs <= now)
                raw.keys.push_back(*next++);
            map.Advance(raw);
            observed.insert(observed.end(), map.Presses().begin(), map.Presses().end());
        }
        EXPECT_EQ(observed, (std::vector<std::string>{
            "A", "Tap", "A", "B", "Chord", "Tap", "Double", "A", "Combo", "Hold"})) << step;
        EXPECT_TRUE(map.Held().empty());
    }
}

TEST(InputInteractionTests, RejectsAmbiguousAndRecursiveRules)
{
    InputActionSet map;
    ASSERT_TRUE(map.Bind("Use", KeyCode::E));
    EXPECT_FALSE(map.BindInteraction("Use", InteractionType::Hold, {"Use"}, 100));
    EXPECT_FALSE(map.BindInteraction("Missing", InteractionType::Tap, {"None"}, 100));
    EXPECT_FALSE(map.BindInteraction("Bad", InteractionType::DoubleTap, {"Use"}, 100));
    EXPECT_FALSE(map.BindInteraction("Bad", InteractionType::Chord, {"Use", "Use"}));
    EXPECT_FALSE(map.BindInteraction("Bad", InteractionType::Combo, {"Use", "Use"}, 0, 60001));
    ASSERT_TRUE(map.BindInteraction("Tap", InteractionType::Tap, {"Use"}, 100));
    EXPECT_FALSE(map.BindInteraction("Nested", InteractionType::Hold, {"Tap"}, 100));
    EXPECT_FALSE(map.Bind("Tap", KeyCode::F));
}
} // namespace
