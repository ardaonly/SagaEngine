// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Input/Diagnostics/InputDebugger.h"
#include "SagaEngine/Input/Frames/OrderedInputEvents.h"
#include "SagaEngine/Input/Mapping/DigitalActionMap.h"

#include <gtest/gtest.h>
#include <limits>

namespace
{
using namespace SagaEngine::Input;
using P = TouchPhase;
using B = TouchButton;
using A = TouchAxis;

RawTouchEvent Sample(P phase, float x, float y, uint64_t time, uint64_t finger = 0, uint64_t surface = 1)
{
    return {surface, finger, phase, x, y, .8f, time};
}

void Poll(InputActionSet& actions, std::initializer_list<RawTouchEvent> samples, uint64_t time = 0)
{
    RawInputFrame frame;
    frame.touches = samples;
    frame.frameTimestampUs = time;
    actions.Advance(frame);
}

TEST(TouchInputTests, OrderedFallbackMergesTouchWithDesktopAndClearsWithoutReplayingPartialOrder)
{
    using Type = RawInputFrame::DesktopEvent::Type;
    RawInputFrame raw;
    raw.touches = {Sample(P::Down, .1f, .1f, 10), Sample(P::Up, .1f, .1f, 30)};
    raw.keys = {{KeyCode::E, true, false, {}, 20}};
    raw.desktopOrder.emplace();
    raw.desktopOrder->push_back({Type::Key, 0});
    std::vector<Type> order;
    VisitOrderedInputEvents(raw, [&](Type type, size_t) { order.push_back(type); });
    EXPECT_EQ(order, (std::vector<Type>{Type::Touch, Type::Key, Type::Touch}));
    raw.Clear();
    EXPECT_TRUE(raw.IsEmpty());
    EXPECT_TRUE(raw.desktopOrder->empty());
    raw.touches.push_back(Sample(P::Down, 0, 0, 1));
    EXPECT_FALSE(raw.IsEmpty());
}

TEST(TouchInputTests, TapIsImmediateAndOnlySecondReleaseProducesDoubleTap)
{
    InputActionSet actions;
    ASSERT_TRUE(actions.Bind("Tap", B::Tap));
    ASSERT_TRUE(actions.Bind("Double", B::DoubleTap));
    Poll(actions, {Sample(P::Down, .2f, .3f, 0), Sample(P::Up, .2f, .3f, 220000),
        Sample(P::Down, .21f, .31f, 280000, 3), Sample(P::Up, .21f, .31f, 320000, 3)});
    EXPECT_EQ(actions.Presses(), (std::vector<std::string>{"Tap", "Double"}));
    EXPECT_TRUE(actions.Held().empty());
    EXPECT_EQ(actions.PreferredDevice(), "Touch");
    Poll(actions, {Sample(P::Down, .2f, .3f, 330000), Sample(P::Up, .2f, .3f, 340000),
        Sample(P::Down, .8f, .7f, 350000), Sample(P::Up, .8f, .7f, 360000)});
    EXPECT_EQ(actions.Presses(), (std::vector<std::string>{"Tap", "Tap"}));
}

TEST(TouchInputTests, RapidTapsSurviveWithoutDoubleBindingOrWhenItIsHiddenByModal)
{
    InputActionSet actions;
    ASSERT_TRUE(actions.Bind("Jump", B::Tap));
    ASSERT_TRUE(actions.DefineContext("Hidden", -10, false, true));
    ASSERT_TRUE(actions.Bind("Double", B::DoubleTap, "Hidden"));
    ASSERT_TRUE(actions.DefineContext("Modal", 10, true));
    ASSERT_TRUE(actions.Bind("Select", B::Tap, "Modal"));
    const auto twice = [&] {
        Poll(actions, {Sample(P::Down, .2f, .3f, 0), Sample(P::Up, .2f, .3f, 100),
            Sample(P::Down, .2f, .3f, 200), Sample(P::Up, .2f, .3f, 300)});
    };
    ASSERT_TRUE(actions.PopContext("Hidden"));
    twice();
    EXPECT_EQ(actions.Presses(), (std::vector<std::string>{"Jump", "Jump"}));
    ASSERT_TRUE(actions.PushContext("Hidden"));
    ASSERT_TRUE(actions.PushContext("Modal"));
    twice();
    EXPECT_EQ(actions.Presses(), (std::vector<std::string>{"Select", "Select"}));
}

TEST(TouchInputTests, HoldUsesFrameTimeAndSlowPollEmitsBothEdges)
{
    InputActionSet actions;
    ASSERT_TRUE(actions.Bind("Hold", B::LongPress));
    ASSERT_TRUE(actions.Bind("Tap", B::Tap));
    Poll(actions, {Sample(P::Down, .5f, .5f, 100)}, 500099);
    EXPECT_TRUE(actions.Presses().empty());
    Poll(actions, {}, 500100);
    EXPECT_EQ(actions.Presses(), std::vector<std::string>{"Hold"});
    Poll(actions, {}, 700000);
    EXPECT_TRUE(actions.Held().contains("Hold"));
    EXPECT_TRUE(actions.Presses().empty());
    Poll(actions, {Sample(P::Up, .5f, .5f, 800000)});
    EXPECT_TRUE(actions.Released().contains("Hold"));
    Poll(actions, {Sample(P::Down, .5f, .5f, 900000), Sample(P::Up, .5f, .5f, 1400000)});
    EXPECT_EQ(actions.Presses(), std::vector<std::string>{"Hold"});
    EXPECT_TRUE(actions.Held().empty());
}

TEST(TouchInputTests, DriftOutAndBackCannotBecomeTapAndCancellationCannotCompleteAnOverdueHold)
{
    InputActionSet actions;
    ASSERT_TRUE(actions.Bind("Tap", B::Tap));
    ASSERT_TRUE(actions.Bind("Hold", B::LongPress));
    ASSERT_TRUE(actions.Bind("Down", B::Contact));
    ASSERT_TRUE(actions.BindInteraction("Short", InteractionType::Tap, {"Down"}, 250));
    Poll(actions, {Sample(P::Down, .1f, .1f, 50), Sample(P::Move, .4f, .1f, 60),
        Sample(P::Up, .1f, .1f, 70)});
    EXPECT_FALSE(actions.Released().contains("Tap"));
    Poll(actions, {Sample(P::Down, .1f, .1f, 100), Sample(P::Cancel, 0, 0, 600000)}, 600000);
    EXPECT_EQ(actions.Presses(), std::vector<std::string>{"Down"});
    EXPECT_EQ(actions.Touch().ContactCount(), 0u);
    Poll(actions, {Sample(P::Down, .1f, .1f, 700000), Sample(P::CancelAll, 0, 0, 700100)});
    EXPECT_EQ(actions.Presses(), std::vector<std::string>{"Down"});
}

TEST(TouchInputTests, DirectionAndSpeedAreMeasuredInShortEdgeUnits)
{
    TouchGestures gestures;
    const auto swipe = [&](float x, float y, uint64_t end) {
        gestures.Cancel();
        auto down = Sample(P::Down, .5f, .5f, 0);
        down.windowWidth = 2000;
        down.windowHeight = 1000;
        EXPECT_TRUE(gestures.Process(down).accepted);
        return gestures.Process(Sample(P::Up, x, y, end)).pulse;
    };
    EXPECT_EQ(swipe(.57f, .6f, 450000), B::SwipeRight);
    EXPECT_EQ(swipe(.43f, .5f, 1), B::SwipeLeft);
    EXPECT_EQ(swipe(.5f, .3f, 1), B::SwipeUp);
    EXPECT_EQ(swipe(.5f, .8f, 1), B::SwipeDown);
    EXPECT_EQ(swipe(.1f, .5f, 450001), B::Unknown);
}

TEST(TouchInputTests, PairUsesStableIdsAndSuppressesResidualDragTapAndThirdFinger)
{
    InputActionSet actions;
    for (const auto name : {"Drag", "Pan", "Pinch", "Rotate"})
    {
        const auto type = std::string_view(name) == "Drag" || std::string_view(name) == "Pan" ?
            ActionValueType::Axis2D : ActionValueType::Axis1D;
        const auto binding = ParseAxisBinding(type, "Touch", name, "", {0.f});
        ASSERT_TRUE(binding);
        ASSERT_TRUE(actions.BindAxis(name, type, *binding));
    }
    ASSERT_TRUE(actions.Bind("Tap", B::Tap));
    Poll(actions, {Sample(P::Down, .15f, .5f, 10, 9), Sample(P::Move, .25f, .5f, 20, 9)});
    EXPECT_NEAR(actions.Axis("Drag")->x, .5f, .0001f);
    Poll(actions, {Sample(P::Down, .75f, .5f, 30, 3)});
    EXPECT_EQ(actions.Axis("Drag")->x, 0.f);
    EXPECT_EQ(actions.Axis("Pinch")->x, 0.f);
    Poll(actions, {Sample(P::Move, .5f, .625f, 40, 3), Sample(P::Move, .5f, .375f, 50, 9)});
    EXPECT_NEAR(actions.Axis("Pinch")->x, -.5f, .0001f);
    EXPECT_NEAR(actions.Axis("Rotate")->x, .5f, .0001f);
    EXPECT_FLOAT_EQ(actions.Axis("Pan")->x, 0.f);
    Poll(actions, {Sample(P::Move, .6f, .625f, 60, 3), Sample(P::Move, .6f, .375f, 70, 9)});
    EXPECT_NEAR(actions.Axis("Pan")->x, .5f, .0001f);
    Poll(actions, {Sample(P::Down, 0, 0, 80, 4), Sample(P::Up, 0, 0, 90, 4)});
    EXPECT_EQ(actions.Axis("Pan")->x, 0.f);
    Poll(actions, {Sample(P::Up, .6f, .375f, 100, 9), Sample(P::Move, .1f, .1f, 110, 3)});
    EXPECT_EQ(actions.Axis("Drag")->x, 0.f);
    Poll(actions, {Sample(P::Up, .1f, .1f, 120, 3)});
    EXPECT_TRUE(actions.Presses().empty());
    EXPECT_EQ(actions.Touch().ContactCount(), 0u);
}

TEST(TouchInputTests, DifferentSurfacesNeverPairAndAContactReleaseCannotReleaseKeyboard)
{
    InputActionSet actions;
    ASSERT_TRUE(actions.Bind("Use", B::Contact));
    ASSERT_TRUE(actions.Bind("Use", KeyCode::E));
    RawInputFrame frame;
    frame.keys = {{KeyCode::E, true}};
    frame.touches = {Sample(P::Down, .1f, .1f, 1, 0, 1), Sample(P::Down, .5f, .5f, 2, 0, 2)};
    actions.Advance(frame);
    ASSERT_EQ(actions.Touch().ContactCount(), 2u);
    EXPECT_EQ(actions.Touch().Axis(A::Pinch).x, 0.f);
    Poll(actions, {Sample(P::Up, .1f, .1f, 3, 0, 1), Sample(P::Cancel, 0, 0, 4, 0, 2)});
    EXPECT_TRUE(actions.Held().contains("Use"));
    EXPECT_TRUE(actions.Released().empty());
}

TEST(TouchInputTests, ContextClaimAndRebindCancelInFlightGestureWithoutLeakingRelease)
{
    InputActionSet actions;
    ASSERT_TRUE(actions.DefineContext("Menu", 100, false, true));
    ASSERT_TRUE(actions.Bind("Jump", B::Tap));
    ASSERT_TRUE(actions.Bind("Select", B::Tap, "Menu"));
    Poll(actions, {Sample(P::Down, 0, 0, 10), Sample(P::Up, 0, 0, 20)});
    EXPECT_EQ(actions.Presses(), std::vector<std::string>{"Select"});
    Poll(actions, {Sample(P::Down, 0, 0, 40)});
    ASSERT_TRUE(actions.PopContext("Menu"));
    Poll(actions, {Sample(P::Up, 0, 0, 50)});
    EXPECT_TRUE(actions.Presses().empty());
    Poll(actions, {Sample(P::Down, 0, 0, 70), Sample(P::Up, 0, 0, 80)});
    EXPECT_EQ(actions.Presses(), std::vector<std::string>{"Jump"});

    InputActionSet replacement;
    ASSERT_TRUE(replacement.DefineContext("Menu", 100, false, true));
    ASSERT_TRUE(replacement.Bind("Jump", B::SwipeRight));
    ASSERT_TRUE(replacement.Bind("Select", B::Tap, "Menu"));
    Poll(actions, {Sample(P::Down, .1f, .1f, 90)});
    ASSERT_TRUE(actions.ReplaceControls(std::move(replacement)));
    Poll(actions, {Sample(P::Up, .8f, .1f, 100)});
    EXPECT_TRUE(actions.Presses().empty());
    Poll(actions, {Sample(P::Down, .1f, .1f, 110), Sample(P::Up, .8f, .1f, 120)});
    EXPECT_EQ(actions.Presses(), std::vector<std::string>{"Jump"});
    actions.Cancel();
    EXPECT_EQ(actions.Touch().ContactCount(), 0u);
}

TEST(TouchInputTests, InvalidSamplesCapacityAndCoincidentPairRemainBounded)
{
    TouchGestures gestures;
    TouchSettings config;
    config.dragRange = 0;
    EXPECT_FALSE(gestures.Configure(config));
    EXPECT_FALSE(gestures.Process(Sample(P::Up, 0, 0, 0)).accepted);
    auto invalid = Sample(P::Down, std::numeric_limits<float>::quiet_NaN(), 0, 0);
    EXPECT_FALSE(gestures.Process(invalid).accepted);
    ASSERT_TRUE(gestures.Process(Sample(P::Down, .2f, .2f, 1)).accepted);
    EXPECT_FALSE(gestures.Process(Sample(P::Down, .3f, .2f, 2)).accepted);
    EXPECT_FALSE(gestures.Configure({}));
    ASSERT_TRUE(gestures.Process(Sample(P::Down, .2f, .2f, 2, 1)).accepted);
    EXPECT_EQ(gestures.Axis(A::Rotate).x, 0.f);
    EXPECT_EQ(gestures.Axis(A::Pinch).x, 0.f);
    invalid.phase = P::Move;
    EXPECT_TRUE(gestures.Process(invalid).cancelled);
    gestures.Cancel();
    for (size_t surface = 0; surface < TouchGestures::kMaxSurfaces; ++surface)
        for (size_t finger = 0; finger < TouchGestures::kMaxContacts; ++finger)
            ASSERT_TRUE(gestures.Process(Sample(P::Down, 0, 0, 10, finger, surface)).accepted);
    EXPECT_FALSE(gestures.Process(Sample(P::Down, 0, 0, 10, 0, 40)).accepted);
    EXPECT_FALSE(gestures.Process(Sample(P::Down, 0, 0, 10, 11, 0)).accepted);
    EXPECT_EQ(gestures.ContactCount(), 40u);
    gestures.Cancel();
    EXPECT_EQ(gestures.ContactCount(), 0u);
}

TEST(TouchInputTests, TracePreservesFullFingerAndSurfaceAndInvalidBindingShapesFail)
{
    InputActionSet actions;
    ASSERT_TRUE(actions.Bind("Jump", *ParseDigitalControl("Touch", "Tap")));
    EXPECT_FALSE(ParseAxisBinding(ActionValueType::Axis1D, "Touch", "Pan", ""));
    EXPECT_FALSE(ParseAxisBinding(ActionValueType::Axis2D, "Touch", "Pinch", ""));
    EXPECT_FALSE(ParseAxisBinding(ActionValueType::Axis1D, "Touch", "Rotate", "PositiveX"));
    EXPECT_FALSE(ParseDigitalControl("Touch", "Drag"));
    InputDebugger trace;
    InputTraceScope scope(trace, 15, &actions);
    Poll(actions, {Sample(P::Down, .3f, .4f, 12, 0x100000000ull, 0x200000000ull)});
    ASSERT_TRUE(trace.At(0));
    EXPECT_EQ(trace.At(0)->finger, 0x100000000ull);
    EXPECT_EQ(trace.At(0)->surface, 0x200000000ull);
    EXPECT_EQ(trace.At(0)->pressure, .8f);
    EXPECT_EQ(trace.At(0)->timestampUs, 12u);
}
} // namespace
