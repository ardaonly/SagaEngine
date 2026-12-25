// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Input/Core/InputManager.h>
#include <SagaEngine/Input/Devices/GamepadDevice.h>
#include <SagaEngine/Input/Devices/KeyboardDevice.h>
#include <SagaEngine/Input/Devices/MouseDevice.h>
#include <SagaEngine/Input/Mapping/DigitalActionMap.h>
#include <SagaEngine/Input/Frames/OrderedInputEvents.h>

#include <gtest/gtest.h>
#include <memory>
#include <random>
#include <limits>
#include <cmath>

namespace
{
using namespace SagaEngine::Input;
constexpr InputActionId interact = 7;
constexpr InputActionId confirm = 9;

TEST(InputActionResolverTests, ConsumptionIsPhysicalAndAppliesOnlyToLowerMaps)
{
    InputState state;
    state.keyboard.SetDown(KeyCode::E, true);
    auto game = std::make_shared<InputActionMap>("game");
    auto menu = std::make_shared<InputActionMap>("menu");
    game->Bind(interact, KeyChord{KeyCode::E});
    game->Bind(interact, MouseButtonChord{MouseButton::Left});
    menu->Bind(confirm, KeyChord{KeyCode::E});
    InputActionMapStack stack;
    stack.Push(game);
    stack.Push(menu);

    auto events = stack.ResolveAll(state, 1);
    ASSERT_EQ(events.size(), 1U);
    EXPECT_EQ(events.front().id, confirm);
    state.mouse.SetButtonDown(MouseButton::Left, true);
    events = stack.ResolveAll(state, 2);
    ASSERT_EQ(events.size(), 2U);
    EXPECT_EQ(events.back().id, interact);

    state.mouse.SetButtonDown(MouseButton::Left, false);
    menu->Clear();
    menu->Bind(confirm, KeyChord{KeyCode::E}, false);
    events = stack.ResolveAll(state, 3);
    ASSERT_EQ(events.size(), 2U);
    EXPECT_EQ(events[0].id, confirm);
    EXPECT_EQ(events[1].id, interact);
}

TEST(InputActionResolverTests, DroppingModifierReleasesChordAndRestoresBaseBinding)
{
    auto game = std::make_shared<InputActionMap>("game");
    auto menu = std::make_shared<InputActionMap>("menu");
    game->Bind(interact, KeyChord{KeyCode::E});
    menu->Bind(confirm, KeyChord{KeyCode::E, ModifierFlags::Shift});
    InputActionMapStack stack;
    stack.Push(game);
    stack.Push(menu);
    InputState state;
    state.keyboard.SetDown(KeyCode::E, true);
    state.keyboard.SetDown(KeyCode::RShift, true);
    state.FlipFrame();
    state.keyboard.SetDown(KeyCode::RShift, false);

    const auto result = stack.ResolveAll(state, 10);
    ASSERT_EQ(result.size(), 2U);
    EXPECT_EQ(result[0].id, confirm);
    EXPECT_EQ(result[0].state, ActionState::Released);
    EXPECT_EQ(result[1].id, interact);
    EXPECT_EQ(result[1].state, ActionState::Pressed);
}

TEST(InputActionResolverTests, MultipleSourcesResolveOneLogicalTransition)
{
    InputActionMap map("game");
    map.Bind(interact, KeyChord{KeyCode::E});
    map.Bind(interact, GamepadButtonChord{GamepadButton::South});
    InputState state;
    state.keyboard.SetDown(KeyCode::E, true);
    state.gamepad.connected = true;
    state.gamepad.SetButtonDown(GamepadButton::South, true);
    std::vector<InputActionEvent> events{{confirm, ActionState::Pressed, 1.f, 1}};
    map.Resolve(state, 4, events);
    state.FlipFrame();
    state.keyboard.SetDown(KeyCode::E, false);
    map.Resolve(state, 5, events);
    state.BeginAggregateFrame();
    map.Resolve(state, 6, events);
    ASSERT_EQ(events.size(), 4U);
    EXPECT_EQ(events[0].id, confirm);
    EXPECT_EQ(events[1].state, ActionState::Pressed);
    EXPECT_EQ(events[2].state, ActionState::Held);
    EXPECT_EQ(events[3].state, ActionState::Released);
    EXPECT_EQ(events[3].tick, 6U);
}

TEST(InputActionResolverTests, SnapshotAndOrderedStreamAgreeOnEverySingleKeyTransition)
{
    auto game = std::make_shared<InputActionMap>("game");
    auto menu = std::make_shared<InputActionMap>("menu");
    game->Bind(interact, KeyChord{KeyCode::E});
    game->Bind(interact, KeyChord{KeyCode::Space});
    menu->Bind(confirm, KeyChord{KeyCode::E, ModifierFlags::Ctrl});
    InputActionMapStack stack;
    stack.Push(game);
    stack.Push(menu);

    constexpr KeyCode keys[]{KeyCode::E, KeyCode::Space, KeyCode::LCtrl, KeyCode::RCtrl};
    // For each starting mask, exercise every possible single-key transition.
    for (unsigned mask = 0; mask < 16; ++mask)
    {
        for (auto key : keys)
        {
            InputActionResolver resolver;
            InputState state;
            RawInputFrame raw;
            for (unsigned i = 0; i < 4; ++i)
            {
                if ((mask & (1U << i)) == 0) continue;
                state.keyboard.SetDown(keys[i], true);
                raw.keys.push_back({keys[i], true, false, {}, 0});
            }
            GameplayInputFrame ordered;
            resolver.Advance(stack, raw, 1, ordered.actions);
            ordered.Clear();
            state.FlipFrame();
            const bool down = !state.keyboard.IsDown(key);
            state.keyboard.SetDown(key, down);
            raw.keys = {{key, down, false, {}, 1}};
            resolver.Advance(stack, raw, 2, ordered.actions);
            GameplayInputFrame snapshot;
            snapshot.actions = stack.ResolveAll(state, 2);
            ASSERT_EQ(ordered.actions.size(), snapshot.actions.size());
            for (auto id : {interact, confirm})
            {
                EXPECT_EQ(ordered.WasPressed(id), snapshot.WasPressed(id));
                EXPECT_EQ(ordered.WasReleased(id), snapshot.WasReleased(id));
                EXPECT_EQ(ordered.IsHeld(id), snapshot.IsHeld(id));
            }
        }
    }
}

TEST(InputActionResolverTests, SeparatePlayersShareBindingsWithoutSharingState)
{
    InputActionMap map("game");
    map.Bind(interact, KeyChord{KeyCode::E});
    RawInputFrame raw;
    raw.keys = {{KeyCode::E, true, false, {}, 0}};
    InputActionResolver first, second;
    std::vector<InputActionEvent> events;
    first.Advance(map, raw, 1, events);
    second.Advance(map, {}, 1, events);
    first.Advance(map, {}, 2, events);
    map.Unbind(interact);
    first.Advance(map, {}, 3, events);
    first.Cancel(4, events);
    ASSERT_EQ(events.size(), 3U);
    EXPECT_EQ(events[0].state, ActionState::Pressed);
    EXPECT_EQ(events[1].state, ActionState::Held);
    EXPECT_EQ(events[2].state, ActionState::Released);
    EXPECT_EQ(events[2].tick, 3U);
}

TEST(InputActionResolverTests, AnalogSampleIsEmittedOnceEvenWithManyDigitalEdges)
{
    auto game = std::make_shared<InputActionMap>("game");
    game->Bind(interact, KeyChord{KeyCode::E});
    game->Bind(confirm, GamepadAxisChord{GamepadAxis::LeftX, 0.25f, -1.f});
    InputActionMapStack stack;
    stack.Push(game);
    InputActionResolver resolver;
    GameplayInputFrame frame;
    RawInputFrame raw;
    raw.gamepadAxes = {{12, GamepadAxis::LeftX, -0.625f, 1}};
    raw.keys = {{KeyCode::E, true, false, {}, 2}, {KeyCode::E, false, false, {}, 3}};
    resolver.Advance(stack, raw, 6, frame.actions);
    ASSERT_EQ(frame.actions.size(), 3U);
    EXPECT_FLOAT_EQ(frame.GetValue(confirm), 0.5f);
    EXPECT_FALSE(frame.IsHeld(interact));
    EXPECT_TRUE(frame.WasPressed(interact));
    EXPECT_TRUE(frame.WasReleased(interact));
    EXPECT_FLOAT_EQ(frame.GetValue(interact), 0.f);
    frame.Clear();
    raw.Clear();
    raw.gamepadConnections = {{12, false, 4}};
    resolver.Advance(stack, raw, 7, frame.actions);
    EXPECT_TRUE(frame.actions.empty());
}

class FrameBackend final : public SagaEngine::Platform::IPlatformInputBackend
{
public:
    RawInputFrame frame;
    bool Initialize() override { return true; }
    void Shutdown() override {}
    void PollRawEvents(RawInputFrame& out) override
    {
        out = frame;
        frame.Clear();
    }
    void SetTextInputEnabled(bool) override {}
    void SetCursorVisible(bool) override {}
    void SetCursorLocked(bool) override {}
    std::string_view GetBackendName() const noexcept override { return "FrameBackend"; }
};

TEST(InputActionResolverTests, UnregisteredKeyboardCannotProduceAPhantomTap)
{
    auto backend = std::make_unique<FrameBackend>();
    auto& raw = backend->frame;
    InputManager manager;
    manager.SetBackend(std::move(backend));
    ASSERT_TRUE(manager.Initialize());
    manager.RegisterDevice(MakeMouseDevice(2));
    auto map = std::make_shared<InputActionMap>("game");
    map->Bind(interact, KeyChord{KeyCode::E});
    map->Bind(confirm, MouseButtonChord{MouseButton::Left});
    manager.PushActionMap(map);
    raw.keys = {{KeyCode::E, true, false, {}, 1}};
    raw.mouseButtons = {{MouseButton::Left, true, 0, 0, 1, 2}};
    manager.Update(1);
    EXPECT_FALSE(manager.GetCurrentFrame().WasPressed(interact));
    EXPECT_TRUE(manager.GetCurrentFrame().WasPressed(confirm));
}

TEST(OrderedInputEventsTests, RejectedOrderCannotReplayPrefixOrDropDesktopSamples)
{
    using Type = RawInputFrame::DesktopEvent::Type;
    RawInputFrame raw;
    raw.keys = {{KeyCode::A, true, false, {}, 10}, {KeyCode::A, false, false, {}, 15}};
    raw.mouseMoves = {{17, 23, 1, 1, 9}};
    raw.mouseButtons = {{MouseButton::Left, true, 17, 23, 1, 11}};
    raw.text = {{"a", 12}};
    raw.mouseScrolls = {{0, 1, true, 13}};
    raw.desktopOrder.emplace();
    *raw.desktopOrder = {{Type::Key, 0}, {Type::Key, 0}, {Type::MouseButton, 0},
                         {Type::MouseMove, 0}, {Type::MouseScroll, 0}, {Type::Text, 0}};
    const std::vector<Type> expected{Type::MouseMove, Type::Key, Type::MouseButton,
                                     Type::Text, Type::MouseScroll, Type::Key};
    for (auto bad : {RawInputFrame::DesktopEvent{Type::Key, 0},
                     RawInputFrame::DesktopEvent{Type::Key, 99},
                     RawInputFrame::DesktopEvent{static_cast<Type>(255), 0}})
    {
        (*raw.desktopOrder)[1] = bad;
        std::vector<Type> seen;
        VisitOrderedInputEvents(raw, [&](Type t, std::size_t) { seen.push_back(t); });
        EXPECT_EQ(seen, expected);
    }
}

TEST(OrderedInputEventsTests, DisconnectFollowsSamplesOnTimestampTieUnlessPollSpecifiesOtherwise)
{
    using Type = RawInputFrame::DesktopEvent::Type;
    RawInputFrame raw;
    raw.gamepadConnections = {{8, true, 1}, {8, false, 1}};
    raw.gamepadButtons = {{8, GamepadButton::South, true, 1}};
    raw.gamepadAxes = {{8, GamepadAxis::LeftX, 1.f, 1}};
    const auto order = [&]
    {
        std::vector<Type> seen;
        VisitOrderedInputEvents(raw, [&](Type t, std::size_t) { seen.push_back(t); });
        return seen;
    };
    const std::vector<Type> fallback{Type::GamepadConnection, Type::GamepadButton,
                                     Type::GamepadAxis, Type::GamepadConnection};
    EXPECT_EQ(order(), fallback);
    raw.desktopOrder.emplace();
    raw.desktopOrder->push_back({Type::GamepadAxis, 0});
    EXPECT_EQ(order(), fallback);
    raw.desktopOrder->push_back({Type::GamepadConnection, 0});
    raw.desktopOrder->push_back({Type::GamepadConnection, 1});
    raw.desktopOrder->push_back({Type::GamepadButton, 0});
    EXPECT_EQ(order(), (std::vector<Type>{Type::GamepadAxis, Type::GamepadConnection,
                                         Type::GamepadConnection, Type::GamepadButton}));
}

TEST(InputActionResolverTests, EqualTimestampsAndReconnectDoNotReviveOldPadInputs)
{
    auto pad = MakeGamepadDevice(8);
    RawInputFrame raw;
    raw.gamepadConnections = {{8, true, 1}};
    raw.gamepadButtons = {{8, GamepadButton::South, true, 1}};
    pad->ConsumeFrame(raw);
    EXPECT_TRUE(pad->GetState().gamepad.IsButtonDown(GamepadButton::South));
    pad->BeginFrame();
    using Type = RawInputFrame::DesktopEvent::Type;
    raw.gamepadConnections = {{8, false, 1}, {8, true, 1}};
    raw.gamepadAxes = {{8, GamepadAxis::LeftX, 1.f, 1}};
    raw.desktopOrder.emplace();
    *raw.desktopOrder = {{Type::GamepadButton, 0}, {Type::GamepadAxis, 0},
                         {Type::GamepadConnection, 0}, {Type::GamepadConnection, 1}};
    pad->ConsumeFrame(raw);
    EXPECT_TRUE(pad->IsConnected());
    EXPECT_FALSE(pad->GetState().gamepad.IsButtonDown(GamepadButton::South));
    EXPECT_FLOAT_EQ(pad->GetState().gamepad.GetAxis(GamepadAxis::LeftX), 0.f);
}

TEST(InputActionResolverTests, ManagerAndNamedRuntimeAgreeAcrossOrderedPolls)
{
    auto backend = std::make_unique<FrameBackend>();
    auto& raw = backend->frame;
    InputManager manager;
    manager.SetBackend(std::move(backend));
    ASSERT_TRUE(manager.Initialize());
    manager.RegisterDevice(MakeKeyboardDevice(1));
    manager.RegisterDevice(MakeMouseDevice(2));
    auto map = std::make_shared<InputActionMap>("game");
    map->Bind(interact, KeyChord{KeyCode::E});
    map->Bind(interact, MouseButtonChord{MouseButton::Left});
    map->Bind(interact, GamepadButtonChord{GamepadButton::South});
    map->Bind(confirm, KeyChord{KeyCode::Enter});
    manager.PushActionMap(map);
    DigitalActionMap runtime;
    ASSERT_TRUE(runtime.Bind("Use", KeyCode::E));
    ASSERT_TRUE(runtime.Bind("Use", MouseButton::Left));
    ASSERT_TRUE(runtime.Bind("Use", GamepadButton::South));
    ASSERT_TRUE(runtime.Bind("Confirm", KeyCode::Enter));

    using Type = RawInputFrame::DesktopEvent::Type;
    raw.desktopOrder.emplace();
    std::mt19937 random(730);
    bool connected[2]{};
    for (uint32_t tick = 0; tick < 2000; ++tick)
    {
        auto& order = *raw.desktopOrder;
        for (auto remaining = random() % 9; remaining; --remaining)
        {
            const auto source = random() % 5;
            const bool down = random() % 2 != 0;
            if (source < 2)
            {
                order.push_back({Type::Key, raw.keys.size()});
                raw.keys.push_back({source ? KeyCode::E : KeyCode::Enter, down, false, {}, 0});
            }
            else if (source == 2)
            {
                order.push_back({Type::MouseButton, raw.mouseButtons.size()});
                raw.mouseButtons.push_back({MouseButton::Left, down, 0, 0, 1, 0});
            }
            else
            {
                auto& online = connected[source - 3];
                if (!online || random() % 5 == 0)
                {
                    online = !online;
                    order.push_back({Type::GamepadConnection, raw.gamepadConnections.size()});
                    raw.gamepadConnections.push_back({source, online, 0});
                }
                else
                {
                    order.push_back({Type::GamepadButton, raw.gamepadButtons.size()});
                    raw.gamepadButtons.push_back({source, GamepadButton::South, down, 0});
                }
            }
        }
        runtime.Advance(raw);
        manager.Update(tick);
        const auto& frame = manager.GetCurrentFrame();
        std::vector<std::string> presses;
        for (const auto& action : frame.actions)
        {
            ASSERT_EQ(action.tick, tick);
            if (action.state == ActionState::Pressed)
                presses.emplace_back(action.id == interact ? "Use" : "Confirm");
        }
        ASSERT_EQ(presses, runtime.Presses()) << tick;
        ASSERT_EQ(frame.IsHeld(interact), runtime.Held().contains("Use")) << tick;
        ASSERT_EQ(frame.WasReleased(interact), runtime.Released().contains("Use")) << tick;
        ASSERT_EQ(frame.IsHeld(confirm), runtime.Held().contains("Confirm")) << tick;
        ASSERT_EQ(frame.WasReleased(confirm), runtime.Released().contains("Confirm")) << tick;
    }
    manager.Shutdown();
}

TEST(InputContextTests, PriorityWinsThenMostRecentActivationBreaksTies)
{
    DigitalActionMap actions;
    ASSERT_TRUE(actions.DefineContext("Menu", 50, false, true));
    ASSERT_TRUE(actions.DefineContext("Chat", 10, false, true));
    EXPECT_FALSE(actions.DefineContext("Chat", 100));
    EXPECT_FALSE(actions.PushContext("Missing"));
    EXPECT_FALSE(actions.Bind("Unknown", KeyCode::E, "Missing"));
    ASSERT_TRUE(actions.Bind("Use", KeyCode::E));
    ASSERT_TRUE(actions.Bind("Accept", KeyCode::E, "Menu"));
    ASSERT_TRUE(actions.Bind("Send", KeyCode::E, "Chat"));
    EXPECT_FALSE(actions.Bind("Duplicate", KeyCode::E, "Chat"));

    const auto expectTap = [&](const char* name) {
        actions.Advance({});
        actions.Tap(KeyCode::E);
        EXPECT_EQ(actions.Presses(), std::vector<std::string>{name});
    };
    expectTap("Accept");
    ASSERT_TRUE(actions.SetContextPriority("Chat", 50));
    expectTap("Send");
    ASSERT_TRUE(actions.PushContext("Menu"));
    expectTap("Send");
    ASSERT_TRUE(actions.PopContext("Menu"));
    ASSERT_TRUE(actions.PushContext("Menu"));
    expectTap("Accept");
    ASSERT_TRUE(actions.SetContextPriority("Menu", -1));
    ASSERT_TRUE(actions.PopContext("Chat"));
    expectTap("Use");
}

TEST(InputContextTests, NonConsumingLayerCanObserveAnInputWithoutBlockingIt)
{
    DigitalActionMap actions;
    ASSERT_TRUE(actions.DefineContext("Overlay", 1, false, true));
    ASSERT_TRUE(actions.Bind("Mark", MouseButton::Left, "Overlay", false));
    ASSERT_TRUE(actions.Bind("Select", MouseButton::Left));
    RawInputFrame raw;
    raw.mouseButtons = {{MouseButton::Left, true, 0, 0, 1, 0}};
    actions.Advance(raw);
    EXPECT_EQ(actions.Presses(), (std::vector<std::string>{"Mark", "Select"}));
    ASSERT_TRUE(actions.PopContext("Overlay"));
    actions.Advance({});
    EXPECT_TRUE(actions.Presses().empty());
    EXPECT_TRUE(actions.Released().contains("Mark"));
    EXPECT_TRUE(actions.Held().contains("Select"));
}

TEST(InputContextTests, AKeyHeldAcrossBothTransitionsMustBeRearmed)
{
    DigitalActionMap actions;
    ASSERT_TRUE(actions.DefineContext("Menu", 1));
    ASSERT_TRUE(actions.Bind("Use", KeyCode::E));
    ASSERT_TRUE(actions.Bind("Walk", KeyCode::W));
    ASSERT_TRUE(actions.Bind("Confirm", KeyCode::E, "Menu"));
    RawInputFrame raw;
    raw.keys = {{KeyCode::E, true, false, {}, 1}, {KeyCode::W, true, false, {}, 2}};
    actions.Advance(raw);
    ASSERT_TRUE(actions.PushContext("Menu"));
    raw.keys = {{KeyCode::E, true, true, {}, 3}};
    actions.Advance(raw);
    EXPECT_TRUE(actions.Presses().empty());
    EXPECT_TRUE(actions.Released().contains("Use"));
    EXPECT_EQ(actions.Held(), std::set<std::string>{"Walk"});

    raw.keys = {{KeyCode::E, false, false, {}, 4}, {KeyCode::E, true, false, {}, 5}};
    actions.Advance(raw);
    EXPECT_EQ(actions.Presses(), std::vector<std::string>{"Confirm"});
    ASSERT_TRUE(actions.PopContext("Menu"));
    actions.Advance({});
    EXPECT_TRUE(actions.Released().contains("Confirm"));
    EXPECT_TRUE(actions.Presses().empty());
    EXPECT_EQ(actions.Held(), std::set<std::string>{"Walk"});
    actions.Advance(raw);
    EXPECT_EQ(actions.Presses(), std::vector<std::string>{"Use"});
}

TEST(InputContextTests, ExclusiveLayerBlocksUnboundControlsButKeepsHigherLayers)
{
    DigitalActionMap actions;
    ASSERT_TRUE(actions.DefineContext("Global", 20, false, true));
    ASSERT_TRUE(actions.DefineContext("Pause", 10, true, true));
    ASSERT_TRUE(actions.Bind("Exit", KeyCode::Escape, "Global"));
    ASSERT_TRUE(actions.Bind("Move", KeyCode::W));
    RawInputFrame raw;
    raw.keys = {{KeyCode::W, true, false, {}, 1}, {KeyCode::Escape, true, false, {}, 2}};
    actions.Advance(raw);
    EXPECT_EQ(actions.Presses(), std::vector<std::string>{"Exit"});
    ASSERT_TRUE(actions.PopContext("Pause"));
    actions.Advance({});
    EXPECT_EQ(actions.Held(), std::set<std::string>{"Exit"});
    actions.Cancel();
    actions.Advance(raw);
    EXPECT_TRUE(actions.Held().contains("Move"));
}

TEST(InputContextTests, PadCaptureEndsOnlyAfterTheLastSourceDisconnects)
{
    DigitalActionMap actions;
    ASSERT_TRUE(actions.DefineContext("Menu", 50));
    ASSERT_TRUE(actions.Bind("Jump", GamepadButton::South));
    ASSERT_TRUE(actions.Bind("Confirm", GamepadButton::South, "Menu"));
    RawInputFrame raw;
    raw.gamepadButtons = {{10, GamepadButton::South, true, 1}, {20, GamepadButton::South, true, 2}};
    actions.Advance(raw);
    ASSERT_TRUE(actions.PushContext("Menu"));
    raw.Clear();
    raw.gamepadConnections = {{10, false, 3}};
    actions.Advance(raw);
    EXPECT_TRUE(actions.Released().contains("Jump"));
    EXPECT_TRUE(actions.Held().empty());
    raw.gamepadConnections = {{20, false, 4}};
    actions.Advance(raw);
    raw.Clear();
    raw.gamepadButtons = {{10, GamepadButton::South, true, 5}};
    actions.Advance(raw);
    EXPECT_EQ(actions.Presses(), std::vector<std::string>{"Confirm"});
}

TEST(InputContextTests, SnapshotOnlyDevicesCanRearmAfterAContextChange)
{
    auto game = std::make_shared<InputActionMap>("game");
    game->Bind(interact, KeyChord{KeyCode::E});
    InputActionMapStack stack;
    stack.Push(game);
    stack.Push(std::make_shared<InputActionMap>("pause"), 1, true);
    InputActionResolver resolver;
    InputState state;
    GameplayInputFrame frame;
    state.keyboard.SetDown(KeyCode::E, true);
    resolver.Advance(stack, {}, 1, frame.actions, &state);
    stack.Pop();
    resolver.Advance(stack, {}, 2, frame.actions, &state);
    EXPECT_TRUE(frame.actions.empty());
    state.keyboard.SetDown(KeyCode::E, false);
    resolver.Advance(stack, {}, 3, frame.actions, &state);
    state.keyboard.SetDown(KeyCode::E, true);
    resolver.Advance(stack, {}, 4, frame.actions, &state);
    EXPECT_TRUE(frame.WasPressed(interact));
}

TEST(InputContextTests, ExclusiveMapStopsLegacyMovementAxes)
{
    auto backend = std::make_unique<FrameBackend>();
    auto& raw = backend->frame;
    InputManager manager;
    manager.SetBackend(std::move(backend));
    ASSERT_TRUE(manager.Initialize());
    manager.RegisterDevice(MakeKeyboardDevice(1));
    raw.keys = {{KeyCode::W, true, false, {}, 1}};
    manager.Update(1);
    EXPECT_NE(manager.GetCurrentFrame().move.y, 0.f);
    manager.PushActionMap(std::make_shared<InputActionMap>("Pause"), 100, true);
    manager.Update(2);
    EXPECT_FLOAT_EQ(manager.GetCurrentFrame().move.y, 0.f);
    manager.PopActionMap();
    manager.Update(3);
    EXPECT_FLOAT_EQ(manager.GetCurrentFrame().move.y, 0.f);
    raw.keys = {{KeyCode::W, false, false, {}, 4}, {KeyCode::W, true, false, {}, 5}};
    manager.Update(4);
    EXPECT_NE(manager.GetCurrentFrame().move.y, 0.f);
    manager.Shutdown();
}

TEST(InputAxisTests, RadialResponsePreservesDirectionAndRejectsInvalidSamples)
{
    AxisProcessor processor{0.2f, 0.8f, 2.f, true, false};
    EXPECT_FLOAT_EQ(processor.Apply(0.12f, 0.16f).LengthSquared(), 0.f);
    const auto sample = processor.Apply(0.3f, -0.4f);
    EXPECT_NEAR(sample.x, -0.15f, 1e-6f);
    EXPECT_NEAR(sample.y, -0.20f, 1e-6f);
    EXPECT_NEAR(processor.Apply(1.f, 1.f).LengthSquared(), 1.f, 1e-6f);
    EXPECT_EQ(processor.Apply(std::numeric_limits<float>::infinity()).x, 0.f);
    EXPECT_EQ(processor.Apply(std::numeric_limits<float>::quiet_NaN(), 1.f).y, 0.f);
    processor.saturation = processor.deadZone;
    EXPECT_FALSE(processor.Valid());
    EXPECT_EQ(processor.Apply(1.f).x, 0.f);
}

TEST(InputAxisTests, KeyboardCompositesCancelOppositesAndNormalizeDiagonals)
{
    InputActionSet map;
    constexpr auto type = ActionValueType::Axis2D;
    for (const auto& [key, direction] : {std::pair{"D", "PositiveX"}, {"Right", "PositiveX"},
                                        {"A", "NegativeX"}, {"W", "NegativeY"}})
    {
        const auto source = ParseAxisBinding(type, "Keyboard", key, direction);
        ASSERT_TRUE(source);
        ASSERT_TRUE(map.BindAxis("Move", type, *source));
    }
    EXPECT_FALSE(map.Bind("Move", KeyCode::F));
    EXPECT_FALSE(map.Bind("Other", KeyCode::W));
    EXPECT_FALSE(map.Axis("Missing"));
    RawInputFrame raw;
    raw.keys = {{KeyCode::D, true, false, {}, 1}, {KeyCode::Right, true, false, {}, 2},
                {KeyCode::W, true, false, {}, 3}};
    map.Advance(raw);
    EXPECT_NEAR(map.Axis("Move")->x, 0.707107f, 1e-6f);
    EXPECT_NEAR(map.Axis("Move")->y, -0.707107f, 1e-6f);
    EXPECT_TRUE(map.Presses().empty());
    EXPECT_TRUE(map.Held().empty());
    raw.keys = {{KeyCode::A, true, false, {}, 4}};
    map.Advance(raw);
    EXPECT_FLOAT_EQ(map.Axis("Move")->x, 0.f);
    EXPECT_FLOAT_EQ(map.Axis("Move")->y, -1.f);
    map.Cancel();
    EXPECT_FLOAT_EQ(map.Axis("Move")->LengthSquared(), 0.f);
    EXPECT_TRUE(map.Released().empty());
}

TEST(InputAxisTests, TriggerAndSignedAxisStayDistinctAndStableAcrossPolls)
{
    InputActionSet map;
    constexpr auto type = ActionValueType::Axis1D;
    const AxisProcessor linear{0.f};
    ASSERT_TRUE(map.BindAxis("Speed", type,
        ParseAxisBinding(type, "Gamepad", "RightTrigger", "", linear).value()));
    ASSERT_TRUE(map.BindAxis("Steer", type,
        ParseAxisBinding(type, "Gamepad", "LeftX", "", linear).value()));
    EXPECT_FALSE(ParseAxisBinding(type, "Gamepad", "LeftStick", ""));
    EXPECT_FALSE(ParseAxisBinding(type, "Keyboard", "D", "PositiveY"));
    EXPECT_FALSE(ParseAxisBinding(ActionValueType::Axis2D, "Gamepad", "LeftX", ""));
    RawInputFrame raw;
    raw.gamepadAxes = {{7, GamepadAxis::RightTrigger, 0.375f, 1}, {7, GamepadAxis::LeftX, -0.6f, 2}};
    map.Advance(raw);
    map.Advance({});
    EXPECT_FLOAT_EQ(map.Axis("Speed")->x, 0.375f);
    EXPECT_FLOAT_EQ(map.Axis("Steer")->x, -0.6f);
    EXPECT_EQ(map.PreferredDevice(), "Gamepad");
    raw.gamepadAxes = {{7, GamepadAxis::RightTrigger, -0.4f, 3},
                       {7, GamepadAxis::LeftX, std::numeric_limits<float>::quiet_NaN(), 4}};
    map.Advance(raw);
    EXPECT_FLOAT_EQ(map.Axis("Speed")->x, 0.f);
    EXPECT_FLOAT_EQ(map.Axis("Steer")->x, 0.f);
}

TEST(InputAxisTests, MouseMotionSumsAPollAndIsZeroWhenTheMouseStaysStill)
{
    InputActionSet map;
    constexpr auto vector = ActionValueType::Axis2D;
    constexpr auto single = ActionValueType::Axis1D;
    ASSERT_TRUE(map.BindAxis("Look", vector, ParseAxisBinding(vector, "Mouse", "Motion", "").value()));
    ASSERT_TRUE(map.BindAxis("Zoom", single, ParseAxisBinding(single, "Mouse", "Wheel", "").value()));
    // Motion is two-dimensional and the wheel one; neither takes a direction.
    EXPECT_FALSE(ParseAxisBinding(single, "Mouse", "Motion", ""));
    EXPECT_FALSE(ParseAxisBinding(vector, "Mouse", "Wheel", ""));
    EXPECT_FALSE(ParseAxisBinding(vector, "Mouse", "Motion", "PositiveX"));
    EXPECT_FALSE(ParseAxisBinding(vector, "Mouse", "Shake", ""));
    EXPECT_FALSE(map.BindAxis("Look", vector, ParseAxisBinding(vector, "Mouse", "Motion", "").value()));
    RawInputFrame raw;
    // Rows grow downward on screen, so moving the mouse up is positive.
    raw.mouseMoves = {{10, 10, 3, -2, 1}, {14, 6, 4, -4, 2}};
    raw.mouseScrolls = {{0.f, 1.f, false, 3}, {0.f, 2.f, false, 4}};
    map.Advance(raw);
    EXPECT_FLOAT_EQ(map.Axis("Look")->x, 7.f);
    EXPECT_FLOAT_EQ(map.Axis("Look")->y, 6.f);
    EXPECT_FLOAT_EQ(map.Axis("Zoom")->x, 3.f);
    EXPECT_TRUE(map.Held().empty());
    map.Advance({});
    EXPECT_FLOAT_EQ(map.Axis("Look")->LengthSquared(), 0.f);
    EXPECT_FLOAT_EQ(map.Axis("Zoom")->x, 0.f);
}

TEST(InputAxisTests, MouseMotionCanBeTurnedAroundAndSharesNoSlotWithButtons)
{
    InputActionSet map;
    constexpr auto vector = ActionValueType::Axis2D;
    AxisProcessor inverted{};
    inverted.invertY = true;
    ASSERT_TRUE(map.BindAxis("Look", vector, ParseAxisBinding(vector, "Mouse", "Motion", "", inverted).value()));
    ASSERT_TRUE(map.Bind("Fire", MouseButton::Left));
    RawInputFrame raw;
    raw.mouseMoves = {{0, 0, -5, 8, 1}};
    raw.mouseButtons = {{MouseButton::Left, true, 0, 0, 1, 2}};
    map.Advance(raw);
    EXPECT_FLOAT_EQ(map.Axis("Look")->x, -5.f);
    EXPECT_FLOAT_EQ(map.Axis("Look")->y, 8.f);
    ASSERT_EQ(map.Presses().size(), 1u);
    EXPECT_EQ(map.Presses().front(), "Fire");
    map.Cancel();
    EXPECT_FLOAT_EQ(map.Axis("Look")->LengthSquared(), 0.f);
}

TEST(InputAxisTests, AStickNeverCombinesComponentsAcrossDevicesOrKeyboard)
{
    InputActionSet map;
    constexpr auto type = ActionValueType::Axis2D;
    ASSERT_TRUE(map.BindAxis("Move", type,
        ParseAxisBinding(type, "Gamepad", "LeftStick", "", {0.f}).value()));
    ASSERT_TRUE(map.BindAxis("Move", type, ParseAxisBinding(type, "Keyboard", "W", "NegativeY").value()));
    EXPECT_FALSE(map.BindAxis("Overlapping", ActionValueType::Axis1D,
        ParseAxisBinding(ActionValueType::Axis1D, "Gamepad", "LeftY", "").value()));
    RawInputFrame raw;
    raw.gamepadAxes = {{8, GamepadAxis::LeftY, 0.75f, 1}, {3, GamepadAxis::LeftX, -0.5f, 2}};
    map.Advance(raw);
    EXPECT_FLOAT_EQ(map.Axis("Move")->x, -0.5f);
    EXPECT_FLOAT_EQ(map.Axis("Move")->y, 0.f);
    raw.Clear();
    raw.keys = {{KeyCode::W, true, false, {}, 3}};
    map.Advance(raw);
    EXPECT_FLOAT_EQ(map.Axis("Move")->x, 0.f);
    EXPECT_FLOAT_EQ(map.Axis("Move")->y, -1.f);
    raw.keys = {{KeyCode::W, false, false, {}, 4}};
    raw.gamepadConnections = {{3, false, 5}};
    map.Advance(raw);
    EXPECT_FLOAT_EQ(map.Axis("Move")->x, 0.f);
    EXPECT_FLOAT_EQ(map.Axis("Move")->y, 0.75f);
    raw.Clear();
    raw.gamepadConnections = {{8, false, 6}};
    map.Advance(raw);
    EXPECT_FLOAT_EQ(map.Axis("Move")->LengthSquared(), 0.f);
}

TEST(InputAxisTests, ContextCaptureRequiresNeutralEvenWhenClosingWithinAFrame)
{
    InputActionSet map;
    constexpr auto type = ActionValueType::Axis2D;
    const auto stick = ParseAxisBinding(type, "Gamepad", "LeftStick", "").value();
    ASSERT_TRUE(map.DefineContext("Menu", 50));
    ASSERT_TRUE(map.BindAxis("Move", type, stick));
    ASSERT_TRUE(map.BindAxis("Navigate", type, stick, "Menu"));
    RawInputFrame raw;
    raw.gamepadAxes = {{4, GamepadAxis::LeftX, 1.f, 1}};
    map.Advance(raw);
    EXPECT_FLOAT_EQ(map.Axis("Move")->x, 1.f);
    ASSERT_TRUE(map.PushContext("Menu"));
    map.Advance({});
    EXPECT_FLOAT_EQ(map.Axis("Move")->x, 0.f);
    EXPECT_FLOAT_EQ(map.Axis("Navigate")->x, 0.f);
    raw.gamepadAxes = {{4, GamepadAxis::LeftX, 0.09f, 2}, {4, GamepadAxis::LeftX, -1.f, 3}};
    map.Advance(raw);
    EXPECT_FLOAT_EQ(map.Axis("Navigate")->x, -1.f);
    EXPECT_FLOAT_EQ(map.Axis("Move")->x, 0.f);
    ASSERT_TRUE(map.PopContext("Menu"));
    map.Advance({});
    EXPECT_FLOAT_EQ(map.Axis("Move")->x, 0.f);
    map.Advance(raw);
    EXPECT_FLOAT_EQ(map.Axis("Move")->x, -1.f);
}

TEST(InputAxisTests, SnapshotStickClaimsBothPhysicalComponents)
{
    auto game = std::make_shared<InputActionMap>("Game");
    auto menu = std::make_shared<InputActionMap>("Menu");
    game->Bind(interact, GamepadAxisChord{GamepadAxis::LeftY, 0.f, 1.f});
    menu->Bind(confirm, GamepadAnalogChord{GamepadAxis::LeftX, GamepadAxis::LeftY, {0.f}});
    InputActionMapStack stack;
    stack.Push(game);
    stack.Push(menu, 10);
    InputState state;
    state.gamepad.connected = true;
    state.gamepad.SetAxis(GamepadAxis::LeftX, -0.3f);
    state.gamepad.SetAxis(GamepadAxis::LeftY, 0.4f);
    GameplayInputFrame frame;
    frame.actions = stack.ResolveAll(state, 7);
    ASSERT_EQ(frame.actions.size(), 1U);
    EXPECT_FLOAT_EQ(frame.GetVector(confirm).x, -0.3f);
    EXPECT_FLOAT_EQ(frame.GetVector(confirm).y, 0.4f);
    EXPECT_FLOAT_EQ(frame.GetValue(interact), 0.f);
}
} // namespace
