// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Input/Diagnostics/InputDebugger.h"
#include "SagaEngine/Input/Replay/InputReplay.h"

#include <gtest/gtest.h>
#include <random>
#include <thread>

namespace
{
using namespace SagaEngine::Input;
using R = TraceReason;
using S = TraceStage;

const InputTraceEvent* Find(const InputDebugger& trace, R reason, size_t occurrence = 0)
{
    for (size_t n = 0; n < trace.Size(); ++n)
        if (trace.At(n)->reason == reason && occurrence-- == 0) return trace.At(n);
    return nullptr;
}

TEST(InputDebuggerTests, RingRetainsNewestRecordsWithoutAliasingExpiredSelections)
{
    InputDebugger trace(3);
    {
        InputTraceScope scope(trace, 11);
        for (uint32_t seq = 1; seq <= 8; ++seq) scope.Command(R::Queued, MakeInputCommand(seq, 11, seq));
    }
    EXPECT_EQ(trace.Size(), 3u);
    EXPECT_EQ(trace.Overwritten(), 5u);
    EXPECT_EQ(trace.Count(S::Command), 8u);
    EXPECT_EQ(+trace.At(0)->command.sequence, 6u);
    EXPECT_EQ(trace.At(2)->serial, 8u);
    EXPECT_FALSE(trace.At(3));
    EXPECT_FALSE(trace.Find(5));
    EXPECT_FALSE(trace.Find(9));
    EXPECT_EQ(trace.Find(6), trace.At(0));
    trace.Clear();
    EXPECT_FALSE(trace.Find(8));
    EXPECT_EQ(trace.Count(S::Command), 0u);
    EXPECT_EQ(trace.Overwritten(), 0u);
    InputTraceScope scope(trace, 12);
    scope.Route(4, R::Routed, "A");
    EXPECT_EQ(trace.At(0)->serial, 9u);
    EXPECT_FALSE(trace.Find(8));
    EXPECT_EQ(InputDebugger(0).Capacity(), 1u);
}

TEST(InputDebuggerTests, ScopeIsThreadLocalAndPausedInnerPlayerCannotLeakToOuter)
{
    InputDebugger outer, inner;
    EXPECT_FALSE(InputTraceScope::Current());
    {
        InputTraceScope first(outer, 100);
        first.Route(1, R::Routed, "Outer");
        bool empty = false;
        std::thread worker([&] {
            empty = InputTraceScope::Current() == nullptr;
            InputTraceScope other(inner, 34);
            other.Route(4, R::Routed, "Inner");
        });
        worker.join();
        EXPECT_TRUE(empty);
        inner.Pause();
        {
            InputTraceScope second(inner, 102);
            EXPECT_FALSE(InputTraceScope::Current());
            second.Route(3, R::Shared, "Hidden");
        }
        EXPECT_EQ(InputTraceScope::Current(), &first);
        first.Route(2, R::Routed, "Outer");
    }
    EXPECT_FALSE(InputTraceScope::Current());
    ASSERT_EQ(outer.Size(), 2u);
    ASSERT_EQ(inner.Size(), 1u);
    EXPECT_EQ(inner.At(0)->tick, 34u);
    EXPECT_EQ(outer.At(1)->tick, 100u);
}

TEST(InputDebuggerTests, ConsumingLayerExplainsLostActionAndSwitchNeedsRelease)
{
    InputActionSet actions;
    ASSERT_TRUE(actions.DefineContext("Menu", 10, false, true));
    ASSERT_TRUE(actions.Bind("Jump", KeyCode::Space));
    ASSERT_TRUE(actions.Bind("Confirm", KeyCode::Space, "Menu"));
    InputDebugger trace;
    RawInputFrame raw;
    raw.keys = {{KeyCode::Space, true, false, {}, 123}};
    {
        InputTraceScope scope(trace, 21, &actions);
        actions.Advance(raw);
    }
    const auto* blocked = Find(trace, R::Consumed);
    ASSERT_TRUE(blocked);
    EXPECT_STREQ(blocked->name.data(), "Jump");
    EXPECT_STREQ(blocked->owner.data(), "Menu");
    EXPECT_STREQ(blocked->control.data(), "Space");
    EXPECT_STREQ(blocked->context.data(), "Default");
    EXPECT_EQ(blocked->timestampUs, 123u);
    EXPECT_EQ(blocked->ordinal, 1u);
    ASSERT_EQ(actions.Presses().size(), 1u);
    EXPECT_EQ(actions.Presses().front(), "Confirm");
    ASSERT_TRUE(actions.PopContext("Menu"));
    {
        InputTraceScope scope(trace, 22, &actions);
        actions.Advance({});
    }
    ASSERT_TRUE(Find(trace, R::Suppressed));
    EXPECT_EQ(Find(trace, R::Suppressed)->tick, 22u);
    EXPECT_TRUE(actions.Presses().empty());
    raw.keys.insert(raw.keys.begin(), {KeyCode::Space, false});
    actions.Advance(raw);
    EXPECT_EQ(actions.Presses(), std::vector<std::string>{"Jump"});
    actions = InputActionSet{};
    EXPECT_STREQ(blocked->name.data(), "Jump");
}

TEST(InputDebuggerTests, ExplainsExclusiveUnboundModifiersRepeatsAndRevokedKeys)
{
    InputActionResolver resolver;
    InputActionMapStack maps;
    auto base = std::make_shared<InputActionMap>("Game");
    base->Bind(1, KeyChord{KeyCode::E, ModifierFlags::Ctrl});
    maps.Push(base);
    InputDebugger trace;
    std::vector<InputActionEvent> out;
    RawInputFrame raw;
    raw.keys = {{KeyCode::E, true}, {KeyCode::E, true, true}, {KeyCode::W, true},
                {KeyCode::W, false, false, {}, 40, true}};
    InputTraceScope scope(trace, 12);
    resolver.Advance(maps, raw, 12, out);
    EXPECT_TRUE(Find(trace, R::MissingModifier));
    EXPECT_TRUE(Find(trace, R::Repeat));
    EXPECT_TRUE(Find(trace, R::Unbound));
    EXPECT_TRUE(Find(trace, R::Cancelled));
    maps.Push(std::make_shared<InputActionMap>("Dialog"), 10, true);
    raw.keys = {{KeyCode::Space, true}};
    resolver.Advance(maps, raw, 13, out);
    ASSERT_TRUE(Find(trace, R::Exclusive));
    EXPECT_STREQ(Find(trace, R::Exclusive)->owner.data(), "Dialog");
    EXPECT_TRUE(out.empty());
}

TEST(InputDebuggerTests, RawTimestampTiesPreserveDesktopOrderWithoutTextOrMutedKeys)
{
    using T = RawInputFrame::DesktopEvent::Type;
    InputActionSet actions;
    InputDebugger trace;
    RawInputFrame raw;
    raw.text.push_back({{'x'}, 5});
    raw.keys = {{KeyCode::A, true, false, {}, 5}};
    raw.mouseButtons = {{MouseButton::Left, true, 0, 0, 1, 5}};
    raw.desktopOrder.emplace();
    *raw.desktopOrder = {{T::MouseButton, 0}, {T::Text, 0}, {T::Key, 0}};
    InputTraceScope scope(trace, 1, &actions);
    actions.Advance(raw);
    ASSERT_EQ(trace.Count(S::Device), 2u);
    ASSERT_TRUE(Find(trace, R::Down, 1));
    EXPECT_STREQ(Find(trace, R::Down)->control.data(), "Mouse 1");
    EXPECT_STREQ(Find(trace, R::Down, 1)->control.data(), "Key A");
    EXPECT_EQ(Find(trace, R::Down, 1)->ordinal, 2u);
    raw.keys.front().code = KeyCode::B;
    actions.Advance(raw, true);
    EXPECT_EQ(trace.Count(S::Device), 2u);
    ASSERT_TRUE(Find(trace, R::Muted));
    EXPECT_STREQ(Find(trace, R::Muted)->control.data(), "");
}

TEST(InputDebuggerTests, AnalogDeadZoneAndDeviceRemovalIncludeSourceAndProcessedValues)
{
    InputActionSet actions;
    ASSERT_TRUE(actions.BindAxis("Walk", ActionValueType::Axis2D,
        *ParseAxisBinding(ActionValueType::Axis2D, "Gamepad", "LeftStick", "", {0.25f})));
    RawInputFrame raw;
    raw.gamepadAxes = {{4, GamepadAxis::LeftX, 0.125f, 100}, {4, GamepadAxis::LeftX, 0.625f, 101}};
    InputDebugger trace;
    InputTraceScope scope(trace, 12, &actions);
    actions.Advance(raw);
    const auto* dead = Find(trace, R::DeadZone);
    ASSERT_TRUE(dead);
    EXPECT_EQ(dead->device, 4u);
    EXPECT_EQ(dead->timestampUs, 100u);
    ASSERT_TRUE(Find(trace, R::Routed));
    EXPECT_FLOAT_EQ(Find(trace, R::Routed)->x, 0.5f);
    ASSERT_TRUE(Find(trace, R::Analog));
    EXPECT_FLOAT_EQ(Find(trace, R::Analog)->x, actions.Axis("Walk")->x);
    raw.Clear();
    raw.gamepadConnections = {{4, false, 200}};
    actions.Advance(raw);
    ASSERT_TRUE(Find(trace, R::Disconnected));
    EXPECT_EQ(Find(trace, R::Disconnected)->device, 4u);
    EXPECT_EQ(actions.Axis("Walk")->x, 0.f);
}

TEST(InputDebuggerTests, InteractionDeadlinesAndBreakpointsFreezeAfterWholePoll)
{
    InputActionSet actions;
    ASSERT_TRUE(actions.Bind("Use", KeyCode::E));
    ASSERT_TRUE(actions.BindInteraction("Tap", InteractionType::Tap, {"Use"}, 200));
    ASSERT_TRUE(actions.BindInteraction("Hold", InteractionType::Hold, {"Use"}, 200));
    InputDebugger trace;
    trace.BreakOn(TraceBreak::ActionPress, 3);
    RawInputFrame raw;
    raw.keys = {{KeyCode::E, true, false, {}, 100}};
    {
        InputTraceScope scope(trace, 5, &actions);
        actions.Advance(raw);
    }
    EXPECT_FALSE(trace.Paused());
    ASSERT_TRUE(Find(trace, R::Waiting));
    raw.keys = {{KeyCode::E, false, false, {}, 200100}};
    {
        InputTraceScope scope(trace, 6, &actions);
        actions.Advance(raw);
        EXPECT_FALSE(trace.Paused());
    }
    EXPECT_TRUE(trace.Paused());
    ASSERT_TRUE(trace.Find(trace.TriggerSerial()));
    EXPECT_STREQ(trace.Find(trace.TriggerSerial())->name.data(), "Hold");
    ASSERT_TRUE(Find(trace, R::Expired));
    ASSERT_TRUE(Find(trace, R::Performed));
    EXPECT_FLOAT_EQ(Find(trace, R::Performed)->x, 200.f);
    EXPECT_FLOAT_EQ(Find(trace, R::Expired)->y, 200.f);
    EXPECT_EQ(trace.At(trace.Size() - 1)->reason, R::Released);
    const auto count = trace.Size();
    {
        InputTraceScope scope(trace, 7, &actions);
        actions.Advance(raw);
    }
    EXPECT_EQ(trace.Size(), count);
    trace.Step();
    {
        InputTraceScope scope(trace, 8, &actions);
        actions.Advance(raw);
    }
    EXPECT_TRUE(trace.Paused());
    EXPECT_GT(trace.Size(), count);
}

TEST(InputDebuggerTests, ReplayRetriesAndAcksPreserveWireBytesAndUseFreshSequence)
{
    InputActionSet actions;
    ASSERT_TRUE(actions.Bind("Jump", KeyCode::Space));
    InputCommandStream stream;
    ASSERT_TRUE(stream.Configure(actions, {"", "", {{"Jump", kButtonJump}}}));
    InputReplay tape;
    ASSERT_EQ(tape.Record(stream, 60), ReplayResult::Ok);
    InputDebugger trace;
    InputTraceScope scope(trace, 7, &actions);
    RawInputFrame raw;
    raw.keys = {{KeyCode::Space, true}, {KeyCode::Space, false}};
    actions.Advance(raw);
    stream.Sample(actions);
    ASSERT_EQ(tape.QueueTick(stream, 7, 123, 60), QueueInputResult::Queued);
    tape.Stop();
    EXPECT_EQ(stream.Flush([](const auto&) { return false; }), 0u);
    ASSERT_EQ(stream.Flush([](const auto&) { return true; }), 1u);
    EXPECT_FALSE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(2, 7)));
    ASSERT_TRUE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(1, 7)));
    ASSERT_TRUE(Find(trace, R::Queued));
    ASSERT_TRUE(Find(trace, R::Retry));
    ASSERT_TRUE(Find(trace, R::Sent));
    ASSERT_TRUE(Find(trace, R::RejectedAck));
    ASSERT_TRUE(Find(trace, R::Acknowledged));
    EXPECT_EQ(+Find(trace, R::Acknowledged)->command.sequence, 1u);
    EXPECT_EQ(ZoneInputFrames::Encode(Find(trace, R::Retry)->command), ZoneInputFrames::Encode(tape.Commands()[0]));
    EXPECT_EQ(ZoneInputFrames::Encode(Find(trace, R::Sent)->command), ZoneInputFrames::Encode(tape.Commands()[0]));
    ASSERT_EQ(tape.Play(stream, 60), ReplayResult::Ok);
    ASSERT_EQ(tape.QueueTick(stream, 8, 200, 60), QueueInputResult::Queued);
    ASSERT_TRUE(Find(trace, R::Replay));
    EXPECT_EQ(+Find(trace, R::Replay)->command.sequence, 2u);
    EXPECT_EQ(+Find(trace, R::Replay)->command.buttons, kButtonJump);
    EXPECT_EQ(tape.QueueTick(stream, 9, 300, 30), QueueInputResult::IncompatibleReplay);
    EXPECT_TRUE(Find(trace, R::Incompatible));
}

TEST(InputDebuggerTests, TracingIsObservationalAcrossMixedInputContextChangesAndWindowWraps)
{
    InputActionSet live, observed;
    InputCommandStream first, second;
    const auto configure = [](InputActionSet& actions, InputCommandStream& stream) {
        const auto move = ParseAxisBinding(ActionValueType::Axis2D, "Gamepad", "LeftStick", "", {0.2f});
        return move && actions.DefineContext("Menu", 40) &&
            actions.Bind("Use", KeyCode::E) && actions.Bind("Confirm", KeyCode::E, "Menu") &&
            actions.Bind("Use", GamepadButton::South) &&
            actions.BindInteraction("Hold", InteractionType::Hold, {"Use"}, 50) &&
            actions.BindInteraction("Tap", InteractionType::Tap, {"Use"}, 50) &&
            actions.BindAxis("Move", ActionValueType::Axis2D, *move) &&
            stream.Configure(actions, {"Move", "", {{"Tap", kButtonJump}, {"Hold", kButtonInteract, CommandTrigger::Hold}}});
    };
    ASSERT_TRUE(configure(live, first));
    ASSERT_TRUE(configure(observed, second));
    std::mt19937 rng(7181);
    InputDebugger trace(17);
    for (uint32_t tick = 1; tick <= 2048; ++tick)
    {
        const auto time = uint64_t{tick} * 16667;
        RawInputFrame raw;
        raw.frameIndex = tick;
        raw.frameTimestampUs = time + 4;
        const auto bits = rng();
        if (bits & 1) raw.keys = {{KeyCode::E, bool(bits & 2), bool(bits & 4), {}, time}};
        if (bits & 8) raw.gamepadButtons = {{1, GamepadButton::South, bool(bits & 16), time + 1}};
        if (bits & 32) raw.gamepadConnections = {{1, false, time + 2}};
        const float x = static_cast<float>(static_cast<int>(bits % 201) - 100) / 100.f;
        raw.gamepadAxes = {{2, GamepadAxis::LeftX, x, time + 3}};
        if (tick % 23 == 0)
        {
            ASSERT_TRUE(live.PushContext("Menu"));
            ASSERT_TRUE(observed.PushContext("Menu"));
        }
        if (tick % 23 == 7)
        {
            ASSERT_TRUE(live.PopContext("Menu"));
            ASSERT_TRUE(observed.PopContext("Menu"));
        }
        const bool mute = tick % 13 == 0;
        live.Advance(raw, mute);
        first.Sample(live);
        ASSERT_EQ(first.QueueTick(tick, time), QueueInputResult::Queued);
        ZoneInputFrames::Command expected{};
        ASSERT_EQ(first.Flush([&](const auto& cmd) { expected = ZoneInputFrames::Encode(cmd); return true; }), 1u);
        const auto ack = ZoneInputFrames::Acknowledge(tick, tick);
        ASSERT_TRUE(first.ReceiveZoneAck(ack));

        InputTraceScope scope(trace, tick, &observed);
        observed.Advance(raw, mute);
        ASSERT_EQ(observed.Presses(), live.Presses()) << tick;
        ASSERT_EQ(observed.Released(), live.Released()) << tick;
        ASSERT_EQ(observed.Held(), live.Held()) << tick;
        ASSERT_EQ(observed.PreferredDevice(), live.PreferredDevice()) << tick;
        second.Sample(observed);
        ASSERT_EQ(second.QueueTick(tick, time), QueueInputResult::Queued);
        ASSERT_EQ(second.Flush([&](const auto& cmd) { return ZoneInputFrames::Encode(cmd) == expected; }), 1u) << tick;
        ASSERT_TRUE(second.ReceiveZoneAck(ack));
    }
    EXPECT_GT(trace.Overwritten(), 2048u);
    EXPECT_EQ(trace.Count(S::Command), 2048u);
}

TEST(InputDebuggerTests, BackpressureBreakDoesNotConsumeOrDelayPendingPress)
{
    InputActionSet actions;
    ASSERT_TRUE(actions.Bind("Jump", KeyCode::Space));
    InputCommandStream stream;
    InputDebugger trace;
    trace.BreakOn(TraceBreak::QueueFull);
    {
        InputTraceScope scope(trace, 1);
        EXPECT_EQ(stream.QueueTick(1, 0), QueueInputResult::Unconfigured);
        EXPECT_TRUE(Find(trace, R::NotConfigured));
        ASSERT_TRUE(stream.Configure(actions, {"", "", {{"Jump", kButtonJump}}}));
        for (uint32_t tick = 1; tick <= kMaxUnackedCommands; ++tick)
            ASSERT_EQ(stream.QueueTick(tick, tick), QueueInputResult::Queued);
        RawInputFrame raw;
        raw.keys = {{KeyCode::Space, true}, {KeyCode::Space, false}};
        actions.Advance(raw);
        stream.Sample(actions);
        EXPECT_EQ(stream.QueueTick(256, 0), QueueInputResult::StaleTick);
        EXPECT_EQ(stream.QueueTick(257, 0), QueueInputResult::Full);
    }
    ASSERT_TRUE(trace.Paused());
    ASSERT_TRUE(trace.Find(trace.TriggerSerial()));
    EXPECT_EQ(trace.Find(trace.TriggerSerial())->reason, R::Full);
    EXPECT_EQ(+trace.Find(trace.TriggerSerial())->command.buttons, kButtonJump);
    ASSERT_EQ(stream.Flush([](const auto&) { return true; }), kMaxUnackedCommands);
    ASSERT_TRUE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(1, 257)));
    EXPECT_EQ(stream.QueueTick(258, 0), QueueInputResult::Queued);
    const auto next = stream.History().FindByTick(258);
    ASSERT_TRUE(next);
    EXPECT_EQ(+next->buttons, kButtonJump);
}
} // namespace
