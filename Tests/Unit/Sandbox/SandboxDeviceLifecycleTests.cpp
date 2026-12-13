// SPDX-License-Identifier: MPL-2.0
#include <SagaSandbox/Core/SandboxInput.h>
#include <SagaEngine/Input/Core/InputManager.h>
#include <gtest/gtest.h>

namespace
{
using namespace SagaEngine::Input;
class Backend final : public SagaEngine::Platform::IPlatformInputBackend
{
public:
    RawInputFrame next;
    bool Initialize() override { return true; }
    void Shutdown() override {}
    void SetTextInputEnabled(bool) override {}
    void PollRawEvents(RawInputFrame& raw) override
    {
        raw = std::move(next);
        raw.desktopOrder.emplace();
        next = {};
    }
    std::string_view GetBackendName() const noexcept override { return "Test"; }
};

class SandboxDeviceLifecycleTests : public testing::Test
{
protected:
    SagaSandbox::SandboxInput input;
    Backend* backend = nullptr;
    InputManager manager;
    void SetUp() override
    {
        auto source = std::make_unique<Backend>();
        backend = source.get();
        input.platform = std::move(source);
        ASSERT_TRUE(input.InitializeGameplay(manager));
        auto map = std::make_shared<InputActionMap>("Game");
        map->Bind(1, GamepadButtonChord{GamepadButton::South});
        map->Bind(2, TouchButtonChord{TouchButton::LongPress});
        manager.PushActionMap(std::move(map));
        auto& raw = backend->next;
        raw.frameTimestampUs = 10000;
        raw.gamepadConnections = {{7, true, 5000}};
        raw.gamepadAxes = {{7, GamepadAxis::LeftX, .85f, 6000}};
        raw.gamepadButtons = {{7, GamepadButton::South, true, 7000}};
        raw.touches = {{1, 1, TouchPhase::Down, .2f, .3f, 1.f, 8000}};
        input.Poll(1);
        input.ConsumeGameplay(manager);
        ASSERT_TRUE(manager.GetCurrentFrame().WasPressed(1));
        ASSERT_GT(manager.GetCurrentFrame().move.x, .7f);
    }
};

TEST_F(SandboxDeviceLifecycleTests, InactivePollCancelsContactsButtonsAndAxesUntilFreshInput)
{
    backend->next.frameTimestampUs = 900000;
    backend->next.gamepadButtons = {{7, GamepadButton::South, false, 30000}};
    input.Poll(2, false);
    input.ConsumeGameplay(manager);
    EXPECT_FLOAT_EQ(manager.GetCurrentFrame().move.x, 0.f);
    EXPECT_FALSE(manager.GetCurrentFrame().IsHeld(1));
    EXPECT_FALSE(manager.GetCurrentFrame().WasPressed(2));
    backend->next.frameTimestampUs = 920000;
    input.Poll(3);
    input.ConsumeGameplay(manager);
    EXPECT_TRUE(manager.GetMergedState().gamepad.connected);
    EXPECT_FLOAT_EQ(manager.GetCurrentFrame().move.x, 0.f);
    EXPECT_FALSE(manager.GetCurrentFrame().IsHeld(1));
    backend->next.gamepadAxes = {{7, GamepadAxis::LeftX, .6f, 930000}};
    input.Poll(4);
    input.ConsumeGameplay(manager);
    EXPECT_FLOAT_EQ(manager.GetCurrentFrame().move.x, .6f);
}

TEST_F(SandboxDeviceLifecycleTests, NewScenarioInheritsDevicesButNotTheirHeldState)
{
    manager.Shutdown();
    InputManager next;
    ASSERT_TRUE(input.InitializeGameplay(next));
    EXPECT_TRUE(next.GetMergedState().gamepad.connected);
    EXPECT_FLOAT_EQ(next.GetCurrentFrame().move.x, 0.f);
    backend->next.gamepadAxes = {{7, GamepadAxis::LeftX, .75f, 11000}};
    input.Poll(2);
    input.ConsumeGameplay(next);
    EXPECT_FLOAT_EQ(next.GetCurrentFrame().move.x, .75f);
}

TEST_F(SandboxDeviceLifecycleTests, HotplugWhileInactiveAndUnplugOnResumeDoNotLeavePhantomPads)
{
    backend->next.gamepadConnections = {{7, false, 15000}, {8, true, 16000}};
    input.Poll(2, false);
    input.ConsumeGameplay(manager);
    backend->next.gamepadConnections = {{8, false, 18000}};
    input.Poll(3);
    input.ConsumeGameplay(manager);
    EXPECT_FALSE(manager.GetMergedState().gamepad.connected);
}
} // namespace
