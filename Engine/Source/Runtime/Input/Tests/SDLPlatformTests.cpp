// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Input/Backends/IPlatformInputBackend.h>
#include <SagaEngine/Input/Haptics/HapticMixer.h>
#include <SagaEngine/Input/Core/InputManager.h>
#include <SagaEngine/Platform/IWindow.h>
#include <SagaEngine/Platform/PlatformFactory.h>

#include <SagaEngine/Input/Mapping/DigitalActionMap.h>
#include <SDL2/SDL.h>
#include <gtest/gtest.h>

namespace
{
namespace Input = SagaEngine::Input;

class SDLPlatformTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        SDL_SetMainReady();
        ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_VIDEODRIVER, "dummy", SDL_HINT_OVERRIDE));
        window = Saga::CreateSDLPlatformFactory()->CreateWindow();
        ASSERT_TRUE(window->Init({})) << SDL_GetError();
        window->PollEvents();
        input = SagaEngine::Platform::CreateSDLInputBackend(window->GetNativeHandle());
        ASSERT_TRUE(input->Initialize());
        input->PollRawEvents(frame);
    }

    void TearDown() override
    {
        if (input) input->Shutdown();
        if (window) window->Shutdown();
        SDL_ResetHint(SDL_HINT_VIDEODRIVER);
    }

    std::unique_ptr<Saga::IWindow> window;
    std::unique_ptr<SagaEngine::Platform::IPlatformInputBackend> input;
    Input::RawInputFrame frame;
};

TEST_F(SDLPlatformTests, SecondaryCloseAndInputStayWithTheirWindow)
{
    auto other = Saga::CreateSDLPlatformFactory()->CreateWindow();
    ASSERT_TRUE(other->Init({})) << SDL_GetError();
    auto* native = static_cast<SDL_Window*>(other->GetNativeHandle());
    const auto id = SDL_GetWindowID(native);
    ASSERT_NE(id, 0u);
    window->PollEvents();
    input->PollRawEvents(frame);

    SDL_Event click{};
    click.type = SDL_MOUSEBUTTONDOWN;
    click.button.windowID = id;
    click.button.button = SDL_BUTTON_LEFT;
    ASSERT_EQ(SDL_PushEvent(&click), 1);
    SDL_Event close{};
    close.type = SDL_WINDOWEVENT;
    close.window.windowID = id;
    close.window.event = SDL_WINDOWEVENT_CLOSE;
    ASSERT_EQ(SDL_PushEvent(&close), 1);
    window->PollEvents();
    input->PollRawEvents(frame);
    EXPECT_TRUE(frame.mouseButtons.empty());
    EXPECT_TRUE(other->ShouldClose());
    EXPECT_FALSE(window->ShouldClose());

    other->Shutdown();
    ASSERT_TRUE(window->SetSize(480, 320));
    EXPECT_TRUE(window->GetMetrics().Drawable());
    ASSERT_EQ(SDL_PushEvent(&close), 1);
    window->PollEvents();
    EXPECT_FALSE(window->ShouldClose());
}

TEST_F(SDLPlatformTests, MetricsFollowActualDrawableAndClientAfterResize)
{
    ASSERT_TRUE(window->SetSize(971, 541));
    window->PollEvents();
    const auto metrics = window->GetMetrics();
    ASSERT_TRUE(metrics.Drawable());
    EXPECT_EQ(metrics.width, window->GetWidth());
    EXPECT_EQ(metrics.height, window->GetHeight());
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(static_cast<SDL_Window*>(window->GetNativeHandle()), &w, &h);
    EXPECT_EQ(metrics.pixelWidth, static_cast<unsigned>(w));
    EXPECT_EQ(metrics.pixelHeight, static_cast<unsigned>(h));
    EXPECT_FLOAT_EQ(metrics.ScaleX(), static_cast<float>(w) / 971);
    EXPECT_FLOAT_EQ(metrics.ScaleY(), static_cast<float>(h) / 541);
    EXPECT_FALSE((Saga::WindowMetrics{971, 541, 0, 0}).Drawable());
}

TEST_F(SDLPlatformTests, PreservesNativeFingerOrderAndIgnoresEmulatedPointerMirrors)
{
    using Type = Input::RawInputFrame::DesktopEvent::Type;
    frame.desktopOrder.emplace();
    SDL_Event event{};
    event.type = SDL_FINGERDOWN;
    event.tfinger.touchId = 0x100000002LL;
    event.tfinger.fingerId = 0x200000003LL;
    event.tfinger.x = .2f;
    event.tfinger.y = .7f;
    event.tfinger.pressure = .75f;
    ASSERT_EQ(SDL_PushEvent(&event), 1);
    SDL_Event mouse{};
    mouse.type = SDL_MOUSEBUTTONDOWN;
    mouse.button.button = SDL_BUTTON_LEFT;
    mouse.button.which = SDL_TOUCH_MOUSEID;
    ASSERT_EQ(SDL_PushEvent(&mouse), 1);
    mouse.button.which = 2;
    ASSERT_EQ(SDL_PushEvent(&mouse), 1);
    event.type = SDL_FINGERMOTION;
    event.tfinger.x = .3f;
    ASSERT_EQ(SDL_PushEvent(&event), 1);
    event.type = SDL_FINGERUP;
    ASSERT_EQ(SDL_PushEvent(&event), 1);
    event.type = SDL_FINGERDOWN;
    event.tfinger.touchId = SDL_MOUSE_TOUCHID;
    ASSERT_EQ(SDL_PushEvent(&event), 1);
    window->PollEvents();
    input->PollRawEvents(frame);
    ASSERT_EQ(frame.touches.size(), 3u);
    ASSERT_EQ(frame.mouseButtons.size(), 1u);
    ASSERT_EQ(frame.desktopOrder->size(), 4u);
    EXPECT_EQ(frame.desktopOrder->at(0).type, Type::Touch);
    EXPECT_EQ(frame.desktopOrder->at(1).type, Type::MouseButton);
    EXPECT_EQ(frame.touches[0].surface, 0x100000002ull);
    EXPECT_EQ(frame.touches[0].finger, 0x200000003ull);
    EXPECT_FLOAT_EQ(frame.touches[0].pressure, .75f);
    EXPECT_GT(frame.touches[0].windowWidth, 0);
    EXPECT_EQ(frame.touches[1].phase, Input::TouchPhase::Move);
    EXPECT_EQ(frame.touches[2].phase, Input::TouchPhase::Up);
    input->PollRawEvents(frame);
    EXPECT_TRUE(frame.touches.empty());
}

TEST_F(SDLPlatformTests, QueuedKeyEdgesRetainEventTimeInsideOnePoll)
{
    Input::InputActionSet map;
    ASSERT_TRUE(map.Bind("Use", Input::KeyCode::E));
    ASSERT_TRUE(map.BindInteraction("Hold", Input::InteractionType::Hold, {"Use"}, 2));
    // SDL_PushEvent rewrites timestamps. Queue two explicitly dated events instead.
    if (SDL_GetTicks() < 4) SDL_Delay(4);
    SDL_Event keys[2]{};
    keys[0].type = SDL_KEYDOWN;
    keys[0].key.keysym.scancode = SDL_SCANCODE_E;
    keys[0].key.timestamp = 1;
    keys[1] = keys[0];
    keys[1].type = SDL_KEYUP;
    keys[1].key.timestamp = 3;
    ASSERT_EQ(SDL_PeepEvents(keys, 2, SDL_ADDEVENT, 0, 0), 2);
    input->PollRawEvents(frame);
    ASSERT_EQ(frame.keys.size(), 2U);
    EXPECT_EQ(frame.keys[1].timestampUs - frame.keys[0].timestampUs, 2000U);
    map.Advance(frame);
    EXPECT_TRUE(map.Released().contains("Hold"));
}

TEST_F(SDLPlatformTests, LogicalActionSurvivesKeyboardToMouseHandoffWithinOnePoll)
{
    Input::DigitalActionMap map;
    ASSERT_TRUE(map.Bind("Interact", Input::KeyCode::E));
    ASSERT_TRUE(map.Bind("Interact", Input::MouseButton::Left));
    frame.desktopOrder.emplace();
    SDL_Event key{};
    key.type = SDL_KEYDOWN;
    key.key.keysym.scancode = SDL_SCANCODE_E;
    ASSERT_EQ(SDL_PushEvent(&key), 1);
    SDL_Event click{};
    click.type = SDL_MOUSEBUTTONDOWN;
    click.button.button = SDL_BUTTON_LEFT;
    ASSERT_EQ(SDL_PushEvent(&click), 1);
    key.type = SDL_KEYUP;
    ASSERT_EQ(SDL_PushEvent(&key), 1);
    input->PollRawEvents(frame);
    map.Advance(frame);
    EXPECT_EQ(map.Presses().size(), 1U);
    EXPECT_TRUE(map.Released().empty());
    EXPECT_TRUE(map.Held().contains("Interact"));
    EXPECT_EQ(map.PreferredDevice(), "Mouse");
    click.type = SDL_MOUSEBUTTONUP;
    ASSERT_EQ(SDL_PushEvent(&click), 1);
    input->PollRawEvents(frame);
    map.Advance(frame);
    EXPECT_TRUE(map.Released().contains("Interact"));
    EXPECT_TRUE(map.Held().empty());
}

#if SDL_VERSION_ATLEAST(2, 0, 14)
TEST_F(SDLPlatformTests, UnpluggingSecondVirtualControllerLeavesFirstRoutable)
{
    struct VirtualController
    {
        int index = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
            SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0);
        ~VirtualController() { if (index >= 0) SDL_JoystickDetachVirtual(index); }
    };
    VirtualController first;
    ASSERT_GE(first.index, 0) << SDL_GetError();
    VirtualController second;
    ASSERT_GE(second.index, 0) << SDL_GetError();
    frame.desktopOrder.emplace();
    input->PollRawEvents(frame);
    ASSERT_GE(frame.gamepadConnections.size(), 2U);
    const auto pushSouth = [&](int index)
    {
        SDL_Event event{};
        event.type = SDL_CONTROLLERBUTTONDOWN;
        event.cbutton.which = SDL_JoystickGetDeviceInstanceID(index);
        event.cbutton.button = SDL_CONTROLLER_BUTTON_A;
        ASSERT_EQ(SDL_PushEvent(&event), 1);
    };
    pushSouth(first.index);
    pushSouth(second.index);
    input->PollRawEvents(frame);
    ASSERT_EQ(frame.gamepadButtons.size(), 2U);
    const auto a = frame.gamepadButtons[0].deviceId;
    const auto b = frame.gamepadButtons[1].deviceId;
    ASSERT_NE(a, b);
    Input::DigitalActionMap map;
    ASSERT_TRUE(map.Bind("Use", Input::GamepadButton::South));
    map.Advance(frame);
    ASSERT_EQ(SDL_JoystickDetachVirtual(second.index), 0);
    second.index = -1;
    input->PollRawEvents(frame);
    ASSERT_EQ(frame.gamepadConnections.size(), 1U);
    EXPECT_EQ(frame.gamepadConnections[0].deviceId, b);
    map.Advance(frame);
    EXPECT_TRUE(map.Held().contains("Use"));
    EXPECT_TRUE(map.Released().empty());
    pushSouth(first.index);
    input->PollRawEvents(frame);
    ASSERT_EQ(frame.gamepadButtons.size(), 1U);
    EXPECT_EQ(frame.gamepadButtons.front().deviceId, a);
}
#endif

#if SDL_VERSION_ATLEAST(2, 24, 0)
struct VirtualFeedbackPad
{
    uint16_t low = 0, high = 0, left = 0, right = 0;
    int index = -1;
    static int SDLCALL Body(void* data, Uint16 low, Uint16 high)
    {
        auto& pad = *static_cast<VirtualFeedbackPad*>(data);
        pad.low = low;
        pad.high = high;
        return 0;
    }
    static int SDLCALL Triggers(void* data, Uint16 left, Uint16 right)
    {
        auto& pad = *static_cast<VirtualFeedbackPad*>(data);
        pad.left = left;
        pad.right = right;
        return 0;
    }
    bool Attach()
    {
        SDL_VirtualJoystickDesc desc{};
        desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
        desc.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
        desc.naxes = SDL_CONTROLLER_AXIS_MAX;
        desc.nbuttons = SDL_CONTROLLER_BUTTON_MAX;
        desc.userdata = this;
        desc.Rumble = Body;
        desc.RumbleTriggers = Triggers;
        index = SDL_JoystickAttachVirtualEx(&desc);
        return index >= 0;
    }
    ~VirtualFeedbackPad() { if (index >= 0) SDL_JoystickDetachVirtual(index); }
};

TEST_F(SDLPlatformTests, GameplayPressCanDriveFeedbackOnItsAssignedPad)
{
    VirtualFeedbackPad pad;
    Input::InputManager manager;
    EXPECT_EQ(manager.Haptics(), nullptr);
    manager.SetBackend(std::move(input));
    ASSERT_TRUE(manager.Initialize());
    constexpr Input::InputActionId jump = 1;
    auto map = std::make_shared<Input::InputActionMap>("Gameplay");
    map->Bind(jump, Input::GamepadButtonChord{Input::GamepadButton::South});
    manager.PushActionMap(std::move(map));
    ASSERT_TRUE(pad.Attach()) << SDL_GetError();
    manager.Update(1);
    const auto id = manager.GetMergedState().gamepad.deviceId;
    ASSERT_NE(id, Input::kInvalidDeviceId);
    ASSERT_NE(manager.Haptics(), nullptr);
    ASSERT_NE(manager.Haptics()->Device(id), nullptr);
    SDL_Event press{};
    press.type = SDL_CONTROLLERBUTTONDOWN;
    press.cbutton.which = SDL_JoystickGetDeviceInstanceID(pad.index);
    press.cbutton.button = SDL_CONTROLLER_BUTTON_A;
    ASSERT_EQ(SDL_PushEvent(&press), 1);
    manager.Update(2);
    ASSERT_TRUE(manager.GetCurrentFrame().WasPressed(jump));
    ASSERT_TRUE(manager.Haptics()->Play(id, {{.5f, 1.f}, 100}));
    EXPECT_EQ(pad.low, 32768);
    EXPECT_EQ(pad.high, 65535);
    manager.Update(3);
    EXPECT_FALSE(manager.GetCurrentFrame().WasPressed(jump));
    manager.Haptics()->SetFocused(false);
    EXPECT_EQ(pad.low | pad.high, 0);
    manager.Shutdown();
    EXPECT_EQ(manager.Haptics(), nullptr);
}

TEST_F(SDLPlatformTests, VirtualControllerReceivesBothMotorBanksAndStopsBeforeShutdown)
{
    VirtualFeedbackPad pad;
    ASSERT_TRUE(pad.Attach()) << SDL_GetError();
    input->PollRawEvents(frame);
    ASSERT_EQ(frame.gamepadConnections.size(), 1u);
    const auto id = frame.gamepadConnections.front().deviceId;
    auto* mixer = input->Haptics();
    ASSERT_NE(mixer, nullptr);
    ASSERT_NE(mixer->Device(id), nullptr);
    EXPECT_TRUE(mixer->Device(id)->rumble);
    EXPECT_TRUE(mixer->Device(id)->triggers);
    const Input::HapticEffect effect{{1.f, .5f, .25f, .75f}, 1000};
    const auto first = mixer->Play(id, effect);
    ASSERT_NE(first, 0u);
    EXPECT_EQ(pad.low, 65535);
    EXPECT_EQ(pad.high, 32768);
    EXPECT_EQ(pad.left, 16384);
    EXPECT_EQ(pad.right, 49151);
    ASSERT_EQ(SDL_JoystickDetachVirtual(pad.index), 0);
    pad.index = -1;
    input->PollRawEvents(frame);
    EXPECT_EQ(mixer->Device(id), nullptr);
    EXPECT_FALSE(mixer->Stop(first));
    ASSERT_TRUE(pad.Attach()) << SDL_GetError();
    input->PollRawEvents(frame);
    ASSERT_EQ(frame.gamepadConnections.size(), 1u);
    const auto replacement = frame.gamepadConnections.front().deviceId;
    ASSERT_NE(replacement, id);
    EXPECT_FALSE(mixer->Play(id, effect));
    ASSERT_TRUE(mixer->Play(replacement, effect));
    input->Shutdown();
    EXPECT_EQ(input->Haptics(), nullptr);
    EXPECT_EQ(pad.low | pad.high | pad.left | pad.right, 0);
}
#endif

TEST_F(SDLPlatformTests, PreservesClickTextKeyOrderAndUtf8AcrossPolls)
{
    using Type = Input::RawInputFrame::DesktopEvent::Type;
    EXPECT_FALSE(frame.desktopOrder);
    frame.desktopOrder.emplace();
    input->SetTextInputEnabled(true);
    SDL_Event click{};
    click.type = SDL_MOUSEBUTTONDOWN;
    click.button.button = SDL_BUTTON_LEFT;
    click.button.x = 42;
    ASSERT_EQ(SDL_PushEvent(&click), 1);
    SDL_Event text{};
    text.type = SDL_TEXTINPUT;
    SDL_strlcpy(text.text.text, "a\xc4\x9f\xf0\x9f\x8e\xae", sizeof(text.text.text));
    ASSERT_EQ(SDL_PushEvent(&text), 1);
    SDL_Event key{};
    key.type = SDL_KEYDOWN;
    key.key.keysym.scancode = SDL_SCANCODE_TAB;
    key.key.keysym.mod = KMOD_LSHIFT;
    key.key.repeat = 1;
    ASSERT_EQ(SDL_PushEvent(&key), 1);
    click.type = SDL_MOUSEBUTTONUP;
    ASSERT_EQ(SDL_PushEvent(&click), 1);

    input->PollRawEvents(frame);
    const auto& order = *frame.desktopOrder;
    ASSERT_EQ(order.size(), 6U);
    EXPECT_EQ(order[0].type, Type::MouseButton);
    ASSERT_EQ(frame.mouseButtons.size(), 2U);
    EXPECT_EQ(frame.mouseButtons.at(order[0].index).x, 42);
    EXPECT_TRUE(frame.mouseButtons.at(order[0].index).pressed);
    ASSERT_EQ(frame.text.size(), 3U);
    for (std::size_t i = 0; i < frame.text.size(); ++i)
    {
        EXPECT_EQ(order[i + 1].type, Type::Text);
        EXPECT_EQ(order[i + 1].index, i);
    }
    EXPECT_STREQ(frame.text[0].utf8, "a");
    EXPECT_STREQ(frame.text[1].utf8, "\xc4\x9f");
    EXPECT_STREQ(frame.text[2].utf8, "\xf0\x9f\x8e\xae");
    EXPECT_EQ(order[4].type, Type::Key);
    const auto& tab = frame.keys.at(order[4].index);
    EXPECT_EQ(tab.code, Input::KeyCode::Tab);
    EXPECT_EQ(tab.modifiers, Input::ModifierFlags::Shift);
    EXPECT_TRUE(tab.repeat);
    EXPECT_EQ(order[5].type, Type::MouseButton);
    EXPECT_FALSE(frame.mouseButtons.at(order[5].index).pressed);

    input->PollRawEvents(frame);
    EXPECT_TRUE(frame.IsEmpty());
    ASSERT_TRUE(frame.desktopOrder);
    EXPECT_TRUE(frame.desktopOrder->empty());
}

TEST_F(SDLPlatformTests, ReleasesOnlyTextInputStartedByThisBackend)
{
    SDL_StartTextInput();
    input->SetTextInputEnabled(true);
    input->SetTextInputEnabled(false);
    EXPECT_TRUE(SDL_IsTextInputActive());
    SDL_StopTextInput();
    input->SetTextInputEnabled(true);
    EXPECT_TRUE(SDL_IsTextInputActive());
    input->Shutdown();
    EXPECT_FALSE(SDL_IsTextInputActive());
}

TEST_F(SDLPlatformTests, InputPollingLeavesCloseForWindow)
{
    SDL_Event quit{};
    quit.type = SDL_QUIT;
    ASSERT_EQ(SDL_PushEvent(&quit), 1);
    input->PollRawEvents(frame);
    EXPECT_FALSE(window->ShouldClose());
    window->PollEvents();
    EXPECT_TRUE(window->ShouldClose());
}

TEST_F(SDLPlatformTests, ResizeRespectsPlatformLimits)
{
    SDL_SetWindowMinimumSize(static_cast<SDL_Window*>(window->GetNativeHandle()), 400, 300);
    EXPECT_FALSE(window->SetSize(200, 100));
    window->PollEvents();
    EXPECT_EQ(window->GetWidth(), 400U);
    EXPECT_EQ(window->GetHeight(), 300U);
}

TEST_F(SDLPlatformTests, ResizeReportsActualDimensionsOnlyOnce)
{
    unsigned notifications = 0;
    window->SetOnResize([&](uint32_t width, uint32_t height)
    {
        ++notifications;
        EXPECT_EQ(width, 1024U);
        EXPECT_EQ(height, 640U);
    });
    EXPECT_FALSE(window->SetSize(0, 640));
    EXPECT_FALSE(window->SetSize(1024, 0));
    EXPECT_FALSE(window->SetSize(UINT32_MAX, 640));
    EXPECT_EQ(notifications, 0U);
    ASSERT_TRUE(window->SetSize(1024, 640));
    window->PollEvents();
    EXPECT_TRUE(window->SetSize(1024, 640));
    window->PollEvents();
    EXPECT_EQ(window->GetWidth(), 1024U);
    EXPECT_EQ(window->GetHeight(), 640U);
    EXPECT_EQ(notifications, 1U);
    window->SetOnResize({});
}
} // namespace
