// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeUiBootstrapperTests.cpp
/// @brief Focused tests for runtime UI bootstrap.

#include <gtest/gtest.h>

#include "SagaEngine/UI/RuntimeUiBootstrapper.h"

#include "SagaEngine/UI/UiBackendFactory.h"
#include "SagaEngine/Input/Mapping/DigitalActionMap.h"

#include <filesystem>
#include <fstream>

namespace
{

namespace SagaUI = ::SagaEngine::UI;

[[nodiscard]] std::filesystem::path TestRoot(const char* name)
{
    return std::filesystem::temp_directory_path() / "SagaRuntimeUiTests" / name;
}

void WriteConnectScreen(const std::filesystem::path& root)
{
    std::filesystem::create_directories(root / "UI");
    std::ofstream document(root / "UI" / "connect_screen.rml");
    document << "<rml/>";
}

[[nodiscard]] SagaUI::UiRuntimeBootstrapRequest MakeRequest(
    std::filesystem::path contentRoot)
{
    SagaUI::UiRuntimeBootstrapRequest request;
    request.backend = std::make_unique<SagaUI::NullUiBackend>();
    request.viewport = SagaUI::UiViewport{640, 360, 1.0f};
    request.contextName = "RuntimeUiBootstrapperTest";
    request.contentRoot = std::move(contentRoot);
    return request;
}

} // namespace

class RuntimeMenuTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        root = TestRoot(::testing::UnitTest::GetInstance()->current_test_info()->name());
        WriteConnectScreen(root);
        for (const char* name : {"pause", "settings"})
        {
            std::ofstream menu(root / "UI" / (std::string(name) + ".rml"));
            menu << "<rml><head/><body style='width:100%;height:100%'>"
                    "<button id='next' style='position:absolute;left:10px;top:10px;"
                    "width:120dp;height:60dp;background-color:#ffffff'>"
                    "</button></body></rml>";
        }
        auto request = MakeRequest(root);
        request.backend = SagaUI::Backends::CreateRmlUiUiBackend();
        ui = SagaUI::BootstrapRuntimeUi(std::move(request)).context;
        ASSERT_TRUE(ui);
        for (const char* name : {"pause", "settings", "missing"})
        {
            SagaUI::UiScreenDescriptor descriptor;
            descriptor.screenId = Id(name);
            descriptor.documentId = SagaUI::UiDocumentId::FromContent(name);
            descriptor.modal = true;
            ASSERT_TRUE(ui->Screens().RegisterScreen(descriptor).Succeeded());
        }
    }

    void TearDown() override
    {
        ui.reset();
        std::filesystem::remove_all(root);
    }

    static SagaUI::UiScreenId Id(const char* name)
    {
        return SagaUI::UiScreenId::FromString(name);
    }

    void Bind(const char* screen, SagaUI::UiActionType type, const char* target)
    {
        SagaUI::UiActionBinding binding;
        binding.screenId = Id(screen);
        binding.elementId = SagaUI::UiElementId::FromString("next");
        binding.actionId = SagaUI::UiActionId::FromString("next");
        binding.actionType = type;
        binding.targetScreenId = Id(target);
        ASSERT_TRUE(ui->RegisterActionBinding(binding).Succeeded());
    }

    void Click()
    {
        ui->Update(0.016);
        SagaUI::UiInputEvent mouse;
        mouse.type = SagaUI::UiInputEventType::MouseMove;
        mouse.x = 40;
        mouse.y = 35;
        EXPECT_TRUE(ui->SubmitInput(mouse).gameplayBlocked);
        mouse.type = SagaUI::UiInputEventType::MouseButton;
        mouse.mouseButton = SagaEngine::Input::MouseButton::Left;
        mouse.pressed = true;
        EXPECT_TRUE(ui->SubmitInput(mouse).gameplayBlocked);
        mouse.pressed = false;
        EXPECT_TRUE(ui->SubmitInput(mouse).gameplayBlocked);
        (void)ui->DispatchUiEvents();
    }

    std::filesystem::path root;
    std::unique_ptr<SagaUI::UiRuntimeContext> ui;
};

namespace
{
namespace Device = SagaEngine::Input;
using Frame = Device::RawInputFrame;
using Key = Device::KeyCode;
using Type = Frame::DesktopEvent::Type;

void KeyEvent(Frame& raw, Key code, bool down, bool repeat = false)
{
    if (!raw.desktopOrder) raw.desktopOrder.emplace();
    raw.desktopOrder->push_back({Type::Key, raw.keys.size()});
    raw.keys.push_back({code, down, repeat, Device::ModifierFlags::None, 10});
}

void ButtonEvent(Frame& raw, bool down, int x = 20, int y = 20)
{
    if (!raw.desktopOrder) raw.desktopOrder.emplace();
    raw.desktopOrder->push_back({Type::MouseButton, raw.mouseButtons.size()});
    raw.mouseButtons.push_back({Device::MouseButton::Left, down, x, y, 1, 10});
}
} // namespace

TEST_F(RuntimeMenuTests, RoutingKeepsExactOrderAndChangesOwnerInsideOnePoll)
{
    Bind("pause", SagaUI::UiActionType::CloseScreen, "pause");
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    ui->Update(0);
    Frame raw;
    KeyEvent(raw, Key::A, true);
    ButtonEvent(raw, true, 6, 6);
    ButtonEvent(raw, false, 6, 6);
    KeyEvent(raw, Key::A, false);
    KeyEvent(raw, Key::Space, true);
    KeyEvent(raw, Key::Space, false);
    SagaUI::UiInputFrameOptions options;
    options.mapping = SagaUI::UiViewportMapping::Fit({640, 360}, 320, 180, 640, 360);
    const auto& routed = ui->RouteInputFrame(raw, options);
    EXPECT_TRUE(ui->Screens().MenuStack().empty());
    EXPECT_EQ(routed.dispatchFailures, 0u);
    EXPECT_EQ(routed.uiEvents, 3u);
    ASSERT_TRUE(routed.lastPointer);
    EXPECT_EQ(routed.lastPointer->pixelX, 12);
    EXPECT_EQ(routed.lastPointer->windowX, 6);
    EXPECT_EQ(raw.mouseButtons[0].x, 6);
    EXPECT_EQ(raw.keys.size(), 4u);
    const auto& game = routed.gameplay;
    ASSERT_EQ(game.keys.size(), 2u);
    EXPECT_EQ(game.keys.front().code, Key::Space);
    EXPECT_TRUE(game.keys.front().pressed);
    EXPECT_FALSE(game.keys.back().pressed);
    EXPECT_TRUE(game.mouseButtons.empty());
    ASSERT_TRUE(game.desktopOrder);
    ASSERT_EQ(game.desktopOrder->size(), 2u);
    EXPECT_EQ(game.desktopOrder->back().index, 1u);
}

TEST_F(RuntimeMenuTests, TouchOwnershipSurvivesMenuCloseWithoutPromotingASecondFinger)
{
    using P = Device::TouchPhase;
    Bind("pause", SagaUI::UiActionType::CloseScreen, "pause");
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    ui->Update(0);
    Frame raw;
    raw.touches = {{1, 0, P::Down, .02f, .04f, 1, 10, 320, 180},
                   {1, 2, P::Down, .5f, .5f, 1, 11, 320, 180},
                   {1, 0, P::Up, .02f, .04f, 0, 12, 320, 180},
                   {1, 2, P::Up, .5f, .5f, 0, 13, 320, 180}};
    SagaUI::UiInputFrameOptions options;
    options.mapping = SagaUI::UiViewportMapping::Fit({640, 360}, 320, 180, 640, 360);
    const auto& routed = ui->RouteInputFrame(raw, options);
    EXPECT_TRUE(ui->Screens().MenuStack().empty());
    ASSERT_TRUE(routed.lastPointer);
    EXPECT_EQ(routed.lastPointer->pixelX, 12);
    EXPECT_EQ(routed.lastPointer->pixelY, 14);
    EXPECT_TRUE(routed.gameplay.IsEmpty());
    EXPECT_EQ(routed.uiEvents, 2u);
}

TEST_F(RuntimeMenuTests, ModalAndFocusLossCancelContactsWithoutCreatingGestures)
{
    using P = Device::TouchPhase;
    Device::InputActionSet actions;
    ASSERT_TRUE(actions.Bind("Down", Device::TouchButton::Contact));
    ASSERT_TRUE(actions.Bind("Use", Device::TouchButton::Tap));
    for (bool modal : {true, false})
    {
        Frame raw;
        raw.touches = {{1, 0, P::Down, .5f, .5f, 1, 10, 640, 360}};
        actions.Advance(ui->RouteInputFrame(raw).gameplay);
        ASSERT_TRUE(actions.Held().contains("Down"));
        raw.Clear();
        SagaUI::UiInputFrameOptions options;
        options.focused = modal;
        if (modal) ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
        actions.Advance(ui->RouteInputFrame(raw, options).gameplay);
        EXPECT_TRUE(actions.Released().contains("Down"));
        EXPECT_TRUE(actions.Presses().empty());
        EXPECT_EQ(actions.Touch().ContactCount(), 0u);
        if (modal) ASSERT_TRUE(ui->NavigateBack());
        raw.touches = {{1, 0, P::Up, .5f, .5f, 0, 20, 640, 360}};
        EXPECT_TRUE(ui->RouteInputFrame(raw).gameplay.IsEmpty());
    }
}

TEST_F(RuntimeMenuTests, ModalReleasesHeldActionOnceAndRequiresNewPress)
{
    Device::InputActionSet actions;
    ASSERT_TRUE(actions.Bind("Jump", Key::Space));
    Frame raw;
    KeyEvent(raw, Key::Space, true);
    actions.Advance(ui->RouteInputFrame(raw).gameplay);
    ASSERT_TRUE(actions.Held().contains("Jump"));
    raw.Clear();
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    actions.Advance(ui->RouteInputFrame(raw).gameplay);
    EXPECT_TRUE(actions.Released().contains("Jump"));
    EXPECT_TRUE(actions.Held().empty());
    actions.Advance(ui->RouteInputFrame(raw).gameplay);
    EXPECT_TRUE(actions.Released().empty());
    ASSERT_TRUE(ui->NavigateBack());
    KeyEvent(raw, Key::Space, true, true);
    KeyEvent(raw, Key::Space, false);
    EXPECT_TRUE(ui->RouteInputFrame(raw).gameplay.IsEmpty());
    raw.Clear();
    KeyEvent(raw, Key::Space, true);
    actions.Advance(ui->RouteInputFrame(raw).gameplay);
    EXPECT_TRUE(actions.Held().contains("Jump"));
}

TEST_F(RuntimeMenuTests, CaptureCancelsTapAndHoldWithoutAffectingOtherDevices)
{
    Device::InputActionSet actions;
    ASSERT_TRUE(actions.Bind("Use", Key::E));
    ASSERT_TRUE(actions.Bind("Fire", Device::MouseButton::Left));
    ASSERT_TRUE(actions.Bind("Move", Device::GamepadButton::South));
    ASSERT_TRUE(actions.BindInteraction("Quick", Device::InteractionType::Tap, {"Use"}, 200));
    ASSERT_TRUE(actions.BindInteraction("Click", Device::InteractionType::Tap, {"Fire"}, 200));
    ASSERT_TRUE(actions.BindInteraction("Charge", Device::InteractionType::Hold, {"Use"}, 200));
    Frame raw;
    KeyEvent(raw, Key::E, true);
    ButtonEvent(raw, true);
    raw.gamepadButtons.push_back({1, Device::GamepadButton::South, true, 10});
    raw.desktopOrder->push_back({Type::GamepadButton, 0});
    raw.frameTimestampUs = 10;
    actions.Advance(ui->RouteInputFrame(raw).gameplay);
    ASSERT_EQ(actions.Held().size(), 3u);
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    raw.Clear();
    raw.frameTimestampUs = 50000;
    actions.Advance(ui->RouteInputFrame(raw).gameplay);
    EXPECT_TRUE(actions.Presses().empty());
    EXPECT_TRUE(actions.Released().contains("Use"));
    EXPECT_TRUE(actions.Released().contains("Fire"));
    EXPECT_TRUE(actions.Held().contains("Move"));
    raw.frameTimestampUs = 250000;
    actions.Advance(ui->RouteInputFrame(raw).gameplay);
    EXPECT_TRUE(actions.Presses().empty());
    ASSERT_TRUE(ui->NavigateBack());
    KeyEvent(raw, Key::E, true);
    KeyEvent(raw, Key::E, false);
    actions.Advance(ui->RouteInputFrame(raw).gameplay);
    EXPECT_EQ(actions.Presses(), (std::vector<std::string>{"Use", "Quick"}));
}

TEST_F(RuntimeMenuTests, HostCaptureBeforeLatePollDoesNotFireOverdueHold)
{
    Device::InputActionSet actions;
    ASSERT_TRUE(actions.Bind("Use", Key::E));
    ASSERT_TRUE(actions.BindInteraction("Charge", Device::InteractionType::Hold, {"Use"}, 200));
    Frame raw;
    KeyEvent(raw, Key::E, true);
    actions.Advance(ui->RouteInputFrame(raw).gameplay);
    raw.Clear();
    raw.frameTimestampUs = 500000;
    SagaUI::UiInputFrameOptions options;
    options.hostKeyboard = true;
    actions.Advance(ui->RouteInputFrame(raw, options).gameplay);
    EXPECT_TRUE(actions.Presses().empty());
    EXPECT_TRUE(actions.Held().empty());
    EXPECT_TRUE(actions.Released().contains("Use"));
}

TEST_F(RuntimeMenuTests, HostMouseCancelsDragAndCannotClickThroughOnRelease)
{
    Bind("pause", SagaUI::UiActionType::CloseScreen, "pause");
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    ui->Update(0);
    Frame raw;
    ButtonEvent(raw, true);
    (void)ui->RouteInputFrame(raw);
    raw.Clear();
    SagaUI::UiInputFrameOptions options;
    options.hostMouse = true;
    ButtonEvent(raw, false);
    KeyEvent(raw, Key::A, true);
    const auto& routed = ui->RouteInputFrame(raw, options);
    EXPECT_TRUE(routed.gameplay.IsEmpty());
    EXPECT_EQ(routed.uiEvents, 1u);
    ASSERT_EQ(ui->Screens().MenuStack().size(), 1u);
    raw.Clear();
    ButtonEvent(raw, true);
    ButtonEvent(raw, false);
    (void)ui->RouteInputFrame(raw);
    EXPECT_TRUE(ui->Screens().MenuStack().empty());
}

TEST_F(RuntimeMenuTests, HostKeyboardPrecedesShortcutsAndTextWithoutTakingMouse)
{
    Frame raw;
    KeyEvent(raw, Key::Escape, true);
    raw.text.push_back({"a", 10});
    raw.desktopOrder->push_back({Type::Text, 0});
    ButtonEvent(raw, true);
    SagaUI::UiInputFrameOptions options;
    options.hostKeyboard = true;
    int shortcuts = 0;
    options.shortcut = [&](Key) { ++shortcuts; return true; };
    const auto& routed = ui->RouteInputFrame(raw, options);
    EXPECT_FALSE(routed.wantsTextInput);
    EXPECT_EQ(routed.hostEvents, 2u);
    EXPECT_EQ(shortcuts, 0);
    EXPECT_TRUE(routed.gameplay.text.empty());
    EXPECT_TRUE(routed.gameplay.keys.empty());
    EXPECT_EQ(routed.gameplay.mouseButtons.size(), 1u);
    raw.Clear();
    KeyEvent(raw, Key::Escape, false);
    ButtonEvent(raw, false);
    const auto& next = ui->RouteInputFrame(raw);
    EXPECT_TRUE(next.gameplay.keys.empty());
    EXPECT_EQ(next.gameplay.mouseButtons.size(), 1u);
}

TEST_F(RuntimeMenuTests, LostFocusDiscardsMixedPollAndResetsManualCapture)
{
    Frame raw;
    KeyEvent(raw, Key::A, true);
    ButtonEvent(raw, true);
    (void)ui->RouteInputFrame(raw);
    raw.Clear();
    ui->InputRouter().SetCaptureState({true, true, true, {}});
    KeyEvent(raw, Key::Space, true);
    raw.text.push_back({"x", 10});
    SagaUI::UiInputFrameOptions options;
    options.focused = false;
    const auto& routed = ui->RouteInputFrame(raw, options);
    EXPECT_FALSE(routed.wantsTextInput);
    EXPECT_FALSE(ui->InputRouter().CaptureState().HasAnyCapture());
    ASSERT_EQ(routed.gameplay.keys.size(), 1u);
    EXPECT_EQ(routed.gameplay.keys.front().code, Key::A);
    EXPECT_FALSE(routed.gameplay.keys.front().pressed);
    ASSERT_EQ(routed.gameplay.mouseButtons.size(), 1u);
    EXPECT_FALSE(routed.gameplay.mouseButtons.front().pressed);
    EXPECT_TRUE(routed.gameplay.text.empty());
    raw.Clear();
    KeyEvent(raw, Key::Space, true, true);
    ButtonEvent(raw, false);
    EXPECT_TRUE(ui->RouteInputFrame(raw).gameplay.IsEmpty());
}

TEST_F(RuntimeMenuTests, TextCompositionTracksEditableFocusInsteadOfModalVisibility)
{
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    ui->Update(0);
    Frame raw;
    raw.text.push_back({"x", 10});
    const auto& button = ui->RouteInputFrame(raw);
    EXPECT_FALSE(button.wantsTextInput);
    EXPECT_TRUE(button.gameplay.text.empty());
    std::ofstream(root / "UI/settings.rml") <<
        "<rml><head/><body><input id='name' type='text' autofocus='autofocus'/></body></rml>";
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("settings")).Succeeded());
    ui->Update(0);
    raw.Clear();
    EXPECT_TRUE(ui->RouteInputFrame(raw).wantsTextInput);
    SagaUI::UiInputFrameOptions options;
    options.hostKeyboard = true;
    EXPECT_FALSE(ui->RouteInputFrame(raw, options).wantsTextInput);
    options.hostKeyboard = false;
    options.focused = false;
    EXPECT_FALSE(ui->RouteInputFrame(raw, options).wantsTextInput);
    EXPECT_TRUE(ui->RouteInputFrame(raw).wantsTextInput);
    ASSERT_TRUE(ui->NavigateBack());
    ui->Update(0);
    EXPECT_FALSE(ui->RouteInputFrame(raw).wantsTextInput);
}

namespace
{
using PadButton = Device::GamepadButton;
using PadAxis = Device::GamepadAxis;

void PressPad(Frame& raw, PadButton button, Device::DeviceId id = 1)
{
    if (!raw.desktopOrder) raw.desktopOrder.emplace();
    for (bool down : {true, false})
    {
        raw.desktopOrder->push_back({Type::GamepadButton, raw.gamepadButtons.size()});
        raw.gamepadButtons.push_back({id, button, down, 10});
    }
}

SagaUI::UiInputFrameOptions WithPad()
{
    SagaUI::UiInputFrameOptions options;
    options.gamepadNavigation = true;
    return options;
}
}

TEST_F(RuntimeMenuTests, OneDirectionPressMovesOnlyOneRowEvenWithBackendNavigation)
{
    std::ofstream(root / "UI/pause.rml") <<
        "<rml><head/><body style='width:100%;height:100%'>"
        "<button id='start' autofocus='autofocus' style='display:block;width:60px;height:30px;tab-index:auto'/>"
        "<button id='next' style='display:block;width:60px;height:30px;tab-index:auto'/>"
        "<button id='last' style='display:block;width:60px;height:30px;tab-index:auto'/>"
        "</body></rml>";
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    ui->Update(0);
    ASSERT_EQ(ui->Interaction().focusedId, "start");
    Frame raw;
    KeyEvent(raw, Key::Down, true);
    KeyEvent(raw, Key::Down, true, true);
    KeyEvent(raw, Key::Down, false);
    EXPECT_TRUE(ui->RouteInputFrame(raw, WithPad()).gameplay.IsEmpty());
    ui->Update(0);
    EXPECT_EQ(ui->Interaction().focusedId, "next");
    raw.Clear();
    PressPad(raw, PadButton::DPadDown);
    EXPECT_TRUE(ui->RouteInputFrame(raw, WithPad()).gameplay.IsEmpty());
    ui->Update(0);
    EXPECT_EQ(ui->Interaction().focusedId, "last");
}

TEST_F(RuntimeMenuTests, DirectionalFocusUsesLayoutAndSkipsDisabledHiddenAndNonTabStops)
{
    std::ofstream(root / "UI/pause.rml") <<
        "<rml><head/><body style='width:100%;height:100%'>"
        "<button id='start' autofocus='autofocus' style='position:absolute;left:0;top:0;width:60px;height:30px;tab-index:auto'/>"
        "<button id='next' style='position:absolute;left:0;top:90px;width:60px;height:30px;tab-index:auto'/>"
        "<button id='disabled' disabled='disabled' style='position:absolute;top:40px;width:60px;height:30px;tab-index:auto'/>"
        "<button id='hidden' style='display:none;tab-index:auto'/>"
        "<button id='inert' style='position:absolute;top:45px;width:60px;height:30px;tab-index:none'/>"
        "<button id='right' style='position:absolute;left:110px;top:0;width:60px;height:30px;tab-index:auto'/>"
        "</body></rml>";
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    ui->Update(0);
    ASSERT_EQ(ui->Interaction().focusedId, "start");
    Frame raw;
    PressPad(raw, PadButton::DPadRight);
    EXPECT_TRUE(ui->RouteInputFrame(raw, WithPad()).gamepadActive);
    EXPECT_EQ(ui->Interaction().focusedId, "right");
    raw.Clear();
    KeyEvent(raw, Key::Left, true);
    KeyEvent(raw, Key::Left, false);
    EXPECT_FALSE(ui->RouteInputFrame(raw, WithPad()).gamepadActive);
    EXPECT_EQ(ui->Interaction().focusedId, "start");
    raw.Clear();
    KeyEvent(raw, Key::Down, true);
    KeyEvent(raw, Key::Down, false);
    EXPECT_TRUE(ui->RouteInputFrame(raw, WithPad()).gameplay.IsEmpty());
    EXPECT_EQ(ui->Interaction().focusedId, "next");
    raw.Clear();
    PressPad(raw, PadButton::DPadUp);
    EXPECT_TRUE(ui->RouteInputFrame(raw, WithPad()).gameplay.IsEmpty());
    EXPECT_EQ(ui->Interaction().focusedId, "start");
}

TEST_F(RuntimeMenuTests, ConfirmBackAndGameplayRespectSamePollOrder)
{
    std::ofstream(root / "UI/pause.rml") <<
        "<rml><head/><body><button id='next' autofocus='autofocus' "
        "style='width:80px;height:40px;display:block;tab-index:auto'/></body></rml>";
    Bind("pause", SagaUI::UiActionType::OpenScreen, "settings");
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    ui->Update(0);
    Frame raw;
    PressPad(raw, PadButton::South);
    const auto& first = ui->RouteInputFrame(raw, WithPad());
    EXPECT_EQ(first.dispatchFailures, 0u);
    EXPECT_TRUE(first.gameplay.IsEmpty());
    ASSERT_EQ(ui->Screens().MenuStack().size(), 2u);
    raw.Clear();
    PressPad(raw, PadButton::East);
    KeyEvent(raw, Key::Enter, true);
    KeyEvent(raw, Key::Enter, false);
    EXPECT_TRUE(ui->RouteInputFrame(raw, WithPad()).gameplay.IsEmpty());
    EXPECT_EQ(ui->Screens().MenuStack().size(), 2u);
    raw.Clear();
    PressPad(raw, PadButton::East);
    PressPad(raw, PadButton::East);
    PressPad(raw, PadButton::South);
    const auto& game = ui->RouteInputFrame(raw, WithPad()).gameplay;
    EXPECT_TRUE(ui->Screens().MenuStack().empty());
    ASSERT_EQ(game.gamepadButtons.size(), 2u);
    EXPECT_EQ(game.gamepadButtons.front().button, PadButton::South);
    EXPECT_TRUE(game.gamepadButtons.front().pressed);
    EXPECT_FALSE(game.gamepadButtons.back().pressed);
}

TEST_F(RuntimeMenuTests, ModalRevokesEachPadWithoutCompletingTapOrHold)
{
    Device::InputActionSet actions;
    ASSERT_TRUE(actions.Bind("Use", PadButton::South));
    ASSERT_TRUE(actions.BindInteraction("Tap", Device::InteractionType::Tap, {"Use"}, 200));
    ASSERT_TRUE(actions.BindInteraction("Hold", Device::InteractionType::Hold, {"Use"}, 200));
    Frame raw;
    raw.gamepadButtons = {{1, PadButton::South, true, 10}, {2, PadButton::South, true, 10}};
    raw.gamepadAxes = {{1, PadAxis::LeftX, 0.9f, 11}};
    raw.frameTimestampUs = 12;
    actions.Advance(ui->RouteInputFrame(raw, WithPad()).gameplay);
    ASSERT_TRUE(actions.Held().contains("Use"));
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    raw.Clear();
    raw.frameTimestampUs = 300000;
    const auto& canceled = ui->RouteInputFrame(raw, WithPad()).gameplay;
    ASSERT_EQ(canceled.gamepadButtons.size(), 2u);
    EXPECT_TRUE(canceled.gamepadButtons.front().cancelled);
    EXPECT_TRUE(canceled.gamepadButtons.back().cancelled);
    ASSERT_EQ(canceled.gamepadAxes.size(), 1u);
    EXPECT_FLOAT_EQ(canceled.gamepadAxes.front().value, 0.f);
    actions.Advance(canceled);
    EXPECT_TRUE(actions.Held().empty());
    EXPECT_TRUE(actions.Released().contains("Use"));
    EXPECT_TRUE(actions.ReleaseEdges().empty());
    EXPECT_TRUE(actions.Presses().empty());
    EXPECT_TRUE(ui->RouteInputFrame(raw, WithPad()).gameplay.IsEmpty());
    ASSERT_TRUE(ui->NavigateBack());
    raw.gamepadButtons = {{1, PadButton::South, false, 300001}, {2, PadButton::South, false, 300002}};
    raw.gamepadAxes = {{1, PadAxis::LeftX, .95f, 300002}, {1, PadAxis::LeftX, 0.f, 300003}};
    EXPECT_TRUE(ui->RouteInputFrame(raw, WithPad()).gameplay.IsEmpty());
    raw.Clear();
    PressPad(raw, PadButton::South);
    EXPECT_EQ(ui->RouteInputFrame(raw, WithPad()).gameplay.gamepadButtons.size(), 2u);
}

TEST_F(RuntimeMenuTests, StickNeedsNeutralAndHoldsDoNotFollowFocus)
{
    std::ofstream(root / "UI/pause.rml") <<
        "<rml><head/><body>"
        "<button id='one' autofocus='autofocus' style='display:block;width:60px;height:30px;tab-index:auto'/>"
        "<button id='two' style='display:block;width:60px;height:30px;tab-index:auto'/>"
        "<button id='three' style='display:block;width:60px;height:30px;tab-index:auto'/>"
        "</body></rml>";
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    ui->Update(0);
    Frame raw;
    raw.gamepadAxes = {{1, PadAxis::LeftY, .08f, 1}};
    EXPECT_FALSE(ui->RouteInputFrame(raw, WithPad()).gamepadActive);
    raw.gamepadAxes = {{1, PadAxis::LeftY, .7f, 2}, {1, PadAxis::LeftY, .45f, 3},
                       {1, PadAxis::LeftY, .9f, 4}};
    EXPECT_TRUE(ui->RouteInputFrame(raw, WithPad()).gamepadActive);
    EXPECT_EQ(ui->Interaction().focusedId, "two");
    raw.gamepadAxes = {{1, PadAxis::LeftY, .1f, 5}, {1, PadAxis::LeftY, .8f, 6}};
    EXPECT_TRUE(ui->RouteInputFrame(raw, WithPad()).gameplay.IsEmpty());
    EXPECT_EQ(ui->Interaction().focusedId, "three");
    raw.Clear();
    raw.gamepadConnections = {{1, false, 7}};
    const auto& unplug = ui->RouteInputFrame(raw, WithPad());
    EXPECT_FALSE(unplug.gamepadActive);
    ASSERT_EQ(unplug.gameplay.gamepadConnections.size(), 1u);
    raw.Clear();
    raw.gamepadAxes = {{1, PadAxis::LeftY, -.7f, 8}};
    EXPECT_TRUE(ui->RouteInputFrame(raw, WithPad()).gamepadActive);
    EXPECT_EQ(ui->Interaction().focusedId, "two");
}

TEST_F(RuntimeMenuTests, ReleaseWhileInactiveRearmsPadWithoutTriggeringShortcut)
{
    auto options = WithPad();
    Frame raw;
    raw.gamepadButtons = {{1, PadButton::South, true, 1}};
    raw.gamepadAxes = {{1, PadAxis::LeftY, .05f, 1}};
    ASSERT_EQ(ui->RouteInputFrame(raw, options).gameplay.gamepadButtons.size(), 1u);
    options.focused = false;
    int shortcuts = 0;
    options.gamepadShortcut = [&](PadButton) { ++shortcuts; return false; };
    raw.Clear();
    raw.gamepadButtons = {{1, PadButton::South, false, 2}, {1, PadButton::Start, true, 2}};
    const auto& lost = ui->RouteInputFrame(raw, options);
    EXPECT_EQ(shortcuts, 0);
    ASSERT_EQ(lost.gameplay.gamepadButtons.size(), 1u);
    EXPECT_TRUE(lost.gameplay.gamepadButtons.front().cancelled);
    options.focused = true;
    raw.Clear();
    raw.gamepadButtons = {{1, PadButton::South, true, 4}, {1, PadButton::Start, false, 4}};
    raw.gamepadAxes = {{1, PadAxis::LeftY, .9f, 4}};
    const auto& resumed = ui->RouteInputFrame(raw, options);
    EXPECT_EQ(shortcuts, 1);
    EXPECT_EQ(resumed.gameplay.gamepadButtons.size(), 1u);
    EXPECT_EQ(resumed.gameplay.gamepadAxes.size(), 1u);
}

TEST_F(RuntimeMenuTests, HostCaptureHasPriorityAndShortcutNeverLeaksItsRelease)
{
    auto options = WithPad();
    int calls = 0;
    options.gamepadShortcut = [&](PadButton button) {
        if (button != PadButton::Start) return false;
        ++calls;
        return ui->Screens().ShowScreen(Id("pause")).Succeeded();
    };
    Frame raw;
    PressPad(raw, PadButton::Start);
    options.hostGamepad = true;
    EXPECT_TRUE(ui->RouteInputFrame(raw, options).gameplay.IsEmpty());
    EXPECT_EQ(calls, 0);
    options.hostGamepad = false;
    PressPad(raw, PadButton::East);
    EXPECT_TRUE(ui->RouteInputFrame(raw, options).gameplay.IsEmpty());
    EXPECT_TRUE(ui->Screens().MenuStack().empty());
    EXPECT_EQ(calls, 1);
}

TEST_F(RuntimeMenuTests, PartialOrderKeepsControllerEventsAndOriginalGameplayCoordinates)
{
    Frame raw;
    raw.frameIndex = 34;
    raw.frameTimestampUs = 440;
    KeyEvent(raw, Key::A, true);
    raw.mouseMoves.push_back({17, 23, 2, 1, 9});
    raw.gamepadButtons.push_back({1, Device::GamepadButton::South, true, 11});
    raw.mouseScrolls.push_back({1, -2, true, 12});
    raw.desktopOrder->push_back({Type::Key, 99});
    SagaUI::UiInputFrameOptions options;
    options.mapping = SagaUI::UiViewportMapping::Fit({640, 360}, 320, 180, 640, 360);
    const auto& game = ui->RouteInputFrame(raw, options).gameplay;
    EXPECT_EQ(game.frameIndex, 34u);
    EXPECT_EQ(game.frameTimestampUs, 440u);
    ASSERT_TRUE(game.desktopOrder);
    ASSERT_EQ(game.desktopOrder->size(), 4u);
    EXPECT_EQ(game.desktopOrder->front().type, Type::MouseMove);
    EXPECT_EQ((*game.desktopOrder)[2].type, Type::GamepadButton);
    ASSERT_EQ(game.gamepadButtons.size(), 1u);
    ASSERT_EQ(game.mouseMoves.size(), 1u);
    EXPECT_EQ(game.mouseMoves.front().absX, 17);
    EXPECT_EQ(game.mouseMoves.front().relY, 1);
    ASSERT_EQ(game.mouseScrolls.size(), 1u);
    EXPECT_FLOAT_EQ(game.mouseScrolls.front().deltaY, -2);
}

TEST_F(RuntimeMenuTests, ClosingMenuDoesNotRestoreAnUnloadedCaptureOwner)
{
    const auto hud = Id("connect_screen");
    SagaUI::UiInputCaptureState previous;
    previous.mouseCaptured = true;
    previous.focusedSurface.screenId = hud;
    ui->InputRouter().SetCaptureState(previous);
    ASSERT_TRUE(ui->InputRouter().CaptureState().mouseCaptured);
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    ASSERT_TRUE(ui->Screens().UnloadScreen(hud).Succeeded());
    ASSERT_TRUE(ui->Screens().ShowScreen(hud).Succeeded());
    ASSERT_TRUE(ui->NavigateBack());
    EXPECT_FALSE(ui->InputRouter().CaptureState().HasAnyCapture());
    EXPECT_FALSE(ui->InputRouter().CaptureState().focusedSurface.IsSet());
}

TEST_F(RuntimeMenuTests, DensityChangeRelayoutsWithoutResizeAndMappedClickHitsOnce)
{
    Bind("pause", SagaUI::UiActionType::OpenScreen, "settings");
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    ui->Update(0.016);
    const auto initial = ui->ElementBounds(Id("pause"), "next");
    ASSERT_TRUE(initial);
    SagaUI::UiViewport viewport{640, 360, 1.5f};
    ui->SetViewport(viewport);
    ui->Update(0.016);
    const auto scaled = ui->ElementBounds(Id("pause"), "next");
    ASSERT_TRUE(scaled);
    EXPECT_NEAR(scaled->width - initial->width, 60, 1);
    EXPECT_FLOAT_EQ(scaled->x, initial->x); // px stays physical.
    viewport.scaling.userScale = 4.0f / 3.0f;
    ui->SetViewport(viewport);
    ui->Update(0.016);
    const auto zoomed = ui->ElementBounds(Id("pause"), "next");
    ASSERT_TRUE(zoomed);
    EXPECT_NEAR(zoomed->width - initial->width, 120, 1);

    const auto mapping = SagaUI::UiViewportMapping::Fit(viewport, 320, 180, 640, 360);
    SagaUI::UiInputEvent mouse;
    mouse.type = SagaUI::UiInputEventType::MouseMove;
    mouse.x = 110; // Inside only after zoom.
    mouse.y = 30;
    ASSERT_TRUE(mapping.MapPointer(mouse.x, mouse.y));
    ASSERT_TRUE(ui->SubmitInput(mouse).gameplayBlocked);
    EXPECT_EQ(ui->Interaction().hoveredId, "next");
    mouse.type = SagaUI::UiInputEventType::MouseButton;
    mouse.mouseButton = SagaEngine::Input::MouseButton::Left;
    for (bool pressed : {true, false})
    {
        mouse.pressed = pressed;
        ASSERT_TRUE(ui->SubmitInput(mouse).gameplayBlocked);
    }
    (void)ui->DispatchUiEvents();
    ASSERT_EQ(ui->Screens().MenuStack().size(), 2u);
    EXPECT_EQ(ui->Screens().MenuStack().back(), Id("settings"));
}

TEST_F(RuntimeMenuTests, ColorSchemeRestylesExistingAndLazyDocumentsWithoutReopening)
{
    for (const char* name : {"pause", "settings"})
    {
        std::ofstream menu(root / "UI" / (std::string(name) + ".rml"));
        menu << "<rml><head><style type='text/rcss'>body {width:100%;height:100%;}"
                "button {position:absolute;left:10px;top:10px;width:120dp;height:60dp;} .saga-dark button {width:180dp;}"
                "</style></head><body><button id='next'></button></body></rml>";
    }
    Bind("pause", SagaUI::UiActionType::OpenScreen, "settings");
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    const auto original = ui->Screens().LoadedDocument(Id("pause"));
    ui->Update(0);
    const auto light = ui->ElementBounds(Id("pause"), "next");
    ASSERT_TRUE(light);
    ASSERT_TRUE(ui->SetColorScheme(SagaUI::UiColorScheme::Dark));
    ui->Update(0);
    const auto dark = ui->ElementBounds(Id("pause"), "next");
    ASSERT_TRUE(dark);
    EXPECT_NEAR(dark->width - light->width, 60, 1);
    EXPECT_EQ(ui->Screens().LoadedDocument(Id("pause")), original);
    Click();
    ASSERT_EQ(ui->Screens().MenuStack().size(), 2u);
    ui->Update(0);
    const auto lazy = ui->ElementBounds(Id("settings"), "next");
    ASSERT_TRUE(lazy);
    EXPECT_FLOAT_EQ(lazy->width, dark->width);
    ASSERT_TRUE(ui->SetColorScheme(SagaUI::UiColorScheme::Light));
    ui->Update(0);
    const auto restored = ui->ElementBounds(Id("settings"), "next");
    ASSERT_TRUE(restored);
    EXPECT_FLOAT_EQ(restored->width, light->width);
    EXPECT_TRUE(ui->NavigateBack());
    EXPECT_EQ(ui->Screens().LoadedDocument(Id("pause")), original);
    ui->Shutdown();
    EXPECT_FALSE(ui->SetColorScheme(SagaUI::UiColorScheme::Dark));
}

TEST_F(RuntimeMenuTests, RealPointerClickOpensChildAndBackReturnsToParent)
{
    Bind("pause", SagaUI::UiActionType::OpenScreen, "settings");
    Bind("settings", SagaUI::UiActionType::CloseScreen, "settings");
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    Click();
    ASSERT_EQ(ui->Screens().MenuStack().size(), 2u);
    EXPECT_EQ(ui->Screens().MenuStack().back(), Id("settings"));
    Click();
    ASSERT_EQ(ui->Screens().MenuStack().size(), 1u);
    EXPECT_EQ(ui->Screens().MenuStack().back(), Id("pause"));
    EXPECT_TRUE(ui->NavigateBack());
    EXPECT_FALSE(ui->NavigateBack());
    EXPECT_FALSE(ui->InputRouter().CaptureState().HasAnyCapture());
}

TEST_F(RuntimeMenuTests, NestedMenuPreservesHudAndRestoresPreviousInputOwner)
{
    SagaUI::UiInputCaptureState previous;
    previous.mouseCaptured = true;
    previous.focusedSurface.screenId = Id("connect_screen");
    ui->InputRouter().SetCaptureState(previous);
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    const auto pause = ui->Screens().ActiveMenuDocument();
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("settings")).Succeeded());
    EXPECT_FALSE(ui->Screens().UnloadScreen(Id("pause")).Succeeded());
    EXPECT_FALSE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    EXPECT_TRUE(ui->Screens().ShowScreen(Id("settings")).Succeeded());
    EXPECT_EQ(ui->Screens().MenuStack().size(), 2u);
    const auto snapshot = ui->Snapshot();
    EXPECT_TRUE(snapshot.screens.front().visible);
    for (auto type : {SagaUI::UiInputEventType::Key, SagaUI::UiInputEventType::Text,
                      SagaUI::UiInputEventType::MouseWheel})
    {
        SagaUI::UiInputEvent event;
        event.type = type;
        auto routed = ui->InputRouter().RouteInput(event);
        EXPECT_TRUE(routed.gameplayBlocked);
        EXPECT_EQ(routed.captureState.focusedSurface.screenId, Id("settings"));
    }
    ASSERT_TRUE(ui->NavigateBack());
    EXPECT_EQ(ui->InputRouter().CaptureState().focusedSurface.document, pause);
    ASSERT_TRUE(ui->NavigateBack());
    EXPECT_TRUE(ui->InputRouter().CaptureState().mouseCaptured);
    EXPECT_FALSE(ui->InputRouter().CaptureState().keyboardCaptured);
}

TEST_F(RuntimeMenuTests, MissingResourceKeepsActiveMenuAndCapture)
{
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    EXPECT_FALSE(ui->Screens().ShowScreen(Id("missing")).Succeeded());
    ASSERT_EQ(ui->Screens().MenuStack().size(), 1u);
    EXPECT_EQ(ui->InputRouter().CaptureState().focusedSurface.screenId, Id("pause"));
}

TEST_F(RuntimeMenuTests, QueuedClickCannotActivateDismissedOrReopenedMenu)
{
    Bind("pause", SagaUI::UiActionType::EmitNamedAction, "");
    const auto opened = ui->Screens().ShowScreen(Id("pause"));
    ASSERT_TRUE(opened.Succeeded());
    SagaUI::UiEvent click;
    click.screenId = Id("pause");
    click.elementId = SagaUI::UiElementId::FromString("next");
    click.document = opened.document;
    ASSERT_TRUE(ui->NavigateBack());
    EXPECT_EQ(ui->ActionDispatcher().DispatchEvent(click).code,
              SagaUI::UiActionDiagnosticCode::InactiveMenuEvent);
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    EXPECT_EQ(ui->ActionDispatcher().DispatchEvent(click).code,
              SagaUI::UiActionDiagnosticCode::InactiveMenuEvent);
    EXPECT_TRUE(ui->DrainNamedActions().empty());
    ui->Screens().UnloadAll();
    EXPECT_FALSE(ui->InputRouter().CaptureState().HasAnyCapture());
}

TEST(RuntimeUiBootstrapperTests, BootsConnectScreenThroughScreenManager)
{
    const std::filesystem::path root = TestRoot("BootsConnectScreen");
    std::filesystem::remove_all(root);
    WriteConnectScreen(root);

    SagaUI::UiRuntimeBootstrapResult result =
        SagaUI::BootstrapRuntimeUi(MakeRequest(root));

    ASSERT_TRUE(result.Succeeded());
    ASSERT_NE(result.context, nullptr);
    EXPECT_TRUE(result.diagnostics.empty());

    const SagaUI::UiScreenSnapshot snapshot = result.context->Snapshot();
    ASSERT_EQ(snapshot.screens.size(), 1u);
    EXPECT_EQ(snapshot.screens.front().screenId.value, "connect_screen");
    EXPECT_EQ(snapshot.screens.front().state, SagaUI::UiScreenState::Visible);
    EXPECT_TRUE(snapshot.screens.front().documentHandleValid);

    result.context->Update(1.0 / 60.0);
    EXPECT_TRUE(result.context->Render());
    result.context->Shutdown();

    std::filesystem::remove_all(root);
}

TEST(RuntimeUiBootstrapperTests, DisabledBootstrapSucceedsWithoutContext)
{
    SagaUI::UiRuntimeBootstrapRequest request;
    request.enabled = false;
    request.backend = std::make_unique<SagaUI::NullUiBackend>();

    SagaUI::UiRuntimeBootstrapResult result =
        SagaUI::BootstrapRuntimeUi(std::move(request));

    EXPECT_TRUE(result.Succeeded());
    EXPECT_TRUE(result.disabled);
    EXPECT_EQ(result.context, nullptr);
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics.front().code,
        SagaUI::UiRuntimeBootstrapDiagnosticCode::Disabled);
}

TEST(RuntimeUiBootstrapperTests, MissingDocumentReportsDeterministicDiagnostic)
{
    const std::filesystem::path root = TestRoot("MissingDocument");
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "UI");

    SagaUI::UiRuntimeBootstrapResult result =
        SagaUI::BootstrapRuntimeUi(MakeRequest(root));

    EXPECT_FALSE(result.Succeeded());
    EXPECT_EQ(result.context, nullptr);
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(
        result.diagnostics.back().code,
        SagaUI::UiRuntimeBootstrapDiagnosticCode::ScreenShowFailed);
    EXPECT_EQ(result.diagnostics.back().screenId.value, "connect_screen");
    EXPECT_EQ(result.diagnostics.back().documentId.name, "connect_screen");

    std::filesystem::remove_all(root);
}

TEST(RuntimeUiBootstrapperTests, MissingBackendFailsBeforeMounting)
{
    SagaUI::UiRuntimeBootstrapRequest request;
    request.contentRoot = TestRoot("MissingBackend");

    SagaUI::UiRuntimeBootstrapResult result =
        SagaUI::BootstrapRuntimeUi(std::move(request));

    EXPECT_FALSE(result.Succeeded());
    EXPECT_EQ(result.context, nullptr);
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics.front().code,
        SagaUI::UiRuntimeBootstrapDiagnosticCode::MissingBackend);
}

TEST(RuntimeUiBootstrapperTests, ExplicitScreensSupportHudAndLazyMenuWithoutConnectScreen)
{
    const auto root = TestRoot("ExplicitScreens");
    std::filesystem::create_directories(root / "UI");
    std::ofstream(root / "UI/hud.rml") << "<rml/>";
    std::ofstream(root / "UI/menu.rml") << "<rml/>";
    auto request = MakeRequest(root);
    const auto hud = SagaUI::UiScreenId::FromString("hud");
    const auto menu = SagaUI::UiScreenId::FromString("menu");
    request.screens = {
        {hud, SagaUI::UiDocumentId::FromContent("hud"), SagaUI::UiScreenLoadPolicy::Preload, true},
        {menu, SagaUI::UiDocumentId::FromContent("menu"), SagaUI::UiScreenLoadPolicy::Manual, false, true}
    };
    auto result = SagaUI::BootstrapRuntimeUi(std::move(request));
    ASSERT_TRUE(result.context);
    auto& ui = *result.context;
    ASSERT_EQ(ui.Snapshot().screens.size(), 2U);
    EXPECT_TRUE(ui.SetElementText(hud, "score", "3"));
    EXPECT_FALSE(ui.SetElementText(menu, "title", "Pause"));
    ASSERT_TRUE(ui.Screens().ShowScreen(menu).Succeeded());
    const auto original = ui.Screens().LoadedDocument(menu);
    EXPECT_TRUE(ui.SetElementText(menu, "title", "Pause"));
    ASSERT_TRUE(ui.NavigateBack());
    EXPECT_FALSE(ui.SetElementText(menu, "title", "Old"));
    ASSERT_TRUE(ui.Screens().ShowScreen(menu).Succeeded());
    EXPECT_NE(original, ui.Screens().LoadedDocument(menu));
    EXPECT_TRUE(ui.SetElementText(menu, "title", "New"));
    ui.Update(0.016);
    ASSERT_TRUE(ui.Render());
    EXPECT_EQ(ui.LastRenderStats().frameIndex, 1U);
    ui.Shutdown();
    ui.Shutdown();
    EXPECT_FALSE(ui.SetElementText(hud, "score", "4"));
    EXPECT_FALSE(ui.ElementBounds(hud, "score"));
    EXPECT_EQ(ui.LastRenderStats().frameIndex, 0U);
    std::filesystem::remove_all(root);
}

TEST(RuntimeUiBootstrapperTests, VerifiedIdsResolveExactPathsAndStartHidden)
{
    const auto root = TestRoot("VerifiedDocuments");
    std::filesystem::create_directories(root / "nested");
    const auto path = root / "nested/different-name.rml";
    std::ofstream(path) << "<rml/>";
    const auto id = SagaUI::UiScreenId::FromString("arena.hud");
    auto request = MakeRequest({});
    request.verifiedDocuments.emplace("arena.hud.document", path);
    request.verifiedResourcePaths = {path};
    request.screens.push_back({id, SagaUI::UiDocumentId::FromContent("arena.hud.document"),
        SagaUI::UiScreenLoadPolicy::Preload, false});
    auto result = SagaUI::BootstrapRuntimeUi(std::move(request));
    ASSERT_TRUE(result.context);
    auto& ui = *result.context;
    const auto snapshot = ui.Snapshot();
    ASSERT_EQ(snapshot.screens.size(), 1U);
    EXPECT_EQ(snapshot.screens.front().state, SagaUI::UiScreenState::LoadedHidden);
    EXPECT_TRUE(ui.SetElementText(id, "score", "4"));
    EXPECT_TRUE(ui.Screens().ShowScreen(id).Succeeded());
    EXPECT_TRUE(ui.Screens().HideScreen(id).Succeeded());
    EXPECT_TRUE(ui.Screens().HideScreen(id).Succeeded());
    EXPECT_EQ(ui.Screens().LoadedDocument(id), snapshot.screens.front().document);
    const auto unknown = SagaUI::UiScreenId::FromString("unknown");
    ASSERT_TRUE(ui.Screens().RegisterScreen(
        {unknown, SagaUI::UiDocumentId::FromContent("nested/different-name")}).Succeeded());
    EXPECT_FALSE(ui.Screens().ShowScreen(unknown).Succeeded());
    ui.Shutdown();
    std::filesystem::remove_all(root);
}

TEST(RuntimeUiBootstrapperTests, RejectsIncompleteDuplicateAndMixedResourceLists)
{
    const auto base = TestRoot("VerifiedBoundary");
    const auto doc = base / "hud.rml";
    const auto font = base / "font.ttf";
    auto reject = [&](auto configure)
    {
        auto request = MakeRequest({});
        request.verifiedDocuments.emplace("hud", doc);
        request.verifiedResourcePaths = {doc, font};
        request.fontPaths = {font};
        configure(request);
        auto result = SagaUI::BootstrapRuntimeUi(std::move(request));
        EXPECT_FALSE(result.context);
        ASSERT_FALSE(result.diagnostics.empty());
        EXPECT_EQ(result.diagnostics.front().code,
            SagaUI::UiRuntimeBootstrapDiagnosticCode::InvalidVerifiedResources);
    };
    reject([&](auto& request) { request.contentRoot = base; });
    reject([&](auto& request) { request.packageMounts.push_back({"other", base}); });
    reject([&](auto& request) { request.verifiedResourcePaths = {doc}; });
    reject([&](auto& request) { request.verifiedResourcePaths = {font}; });
    reject([&](auto& request) { request.verifiedResourcePaths.push_back(doc); });
    reject([](auto& request) { request.verifiedDocuments.clear(); });
    reject([](auto& request) { request.verifiedResourcePaths.clear(); });
}

TEST(RuntimeUiBootstrapperTests, ReportsSecondScreenOnPartialStartupFailure)
{
    const auto root = TestRoot("PartialScreenFailure");
    std::filesystem::create_directories(root / "UI");
    std::ofstream(root / "UI/hud.rml") << "<rml/>";
    auto request = MakeRequest(root);
    for (const char* id : {"hud", "missing"})
        request.screens.push_back({SagaUI::UiScreenId::FromString(id),
            SagaUI::UiDocumentId::FromContent(id), SagaUI::UiScreenLoadPolicy::Preload, true});
    auto result = SagaUI::BootstrapRuntimeUi(std::move(request));
    EXPECT_FALSE(result.context);
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(result.diagnostics.back().screenId.value, "missing");
    EXPECT_EQ(result.diagnostics.back().code, SagaUI::UiRuntimeBootstrapDiagnosticCode::ScreenShowFailed);
    std::filesystem::remove_all(root);
}

TEST_F(RuntimeMenuTests, EscapeUsesTheStackOncePerPressAfterHostCapture)
{
    auto& screens = ui->Screens();
    ASSERT_TRUE(screens.ShowScreen(Id("pause")).Succeeded());
    ASSERT_TRUE(screens.ShowScreen(Id("settings")).Succeeded());
    SagaUI::UiInputFrameOptions options;
    options.mapping = SagaUI::UiViewportMapping::Fit({640, 360}, 640, 360, 640, 360);
    options.navigateBackOnEscape = true;
    Frame key;
    KeyEvent(key, Key::Escape, true);
    KeyEvent(key, Key::Escape, true, true);
    KeyEvent(key, Key::Escape, false);
    options.hostKeyboard = true;
    EXPECT_TRUE(ui->RouteInputFrame(key, options).gameplay.keys.empty());
    EXPECT_EQ(screens.MenuStack().size(), 2u);
    options.hostKeyboard = false;
    options.shortcut = [](Key) { return true; };
    EXPECT_TRUE(ui->RouteInputFrame(key, options).gameplay.keys.empty());
    EXPECT_EQ(screens.MenuStack().size(), 2u);
    options.shortcut = {};
    EXPECT_TRUE(ui->RouteInputFrame(key, options).gameplay.keys.empty());
    ASSERT_EQ(screens.MenuStack().size(), 1u);
    EXPECT_EQ(screens.MenuStack().back(), Id("pause"));
    KeyEvent(key, Key::Space, true);
    const auto& routed = ui->RouteInputFrame(key, options);
    ASSERT_EQ(routed.gameplay.keys.size(), 1u);
    EXPECT_EQ(routed.gameplay.keys.front().code, Key::Space);
    EXPECT_TRUE(screens.MenuStack().empty());
}

TEST_F(RuntimeMenuTests, PassiveOverlayNeverOwnsInputOrStealsEditableFocus)
{
    std::ofstream(root / "UI/edit.rml") <<
        "<rml><head/><body><input id='name' type='text' autofocus='autofocus'/></body></rml>";
    auto& screens = ui->Screens();
    SagaUI::UiScreenDescriptor edit{Id("edit"), SagaUI::UiDocumentId::FromContent("edit")};
    edit.modal = true;
    ASSERT_TRUE(screens.RegisterScreen(edit).Succeeded());
    SagaUI::UiScreenDescriptor badge{Id("badge"), edit.documentId};
    badge.overlay = SagaUI::UiOverlayPolicy::Persistent;
    ASSERT_TRUE(screens.RegisterScreen(badge).Succeeded());
    const auto overlay = screens.ShowScreen(badge.screenId).document;
    ASSERT_TRUE(SagaUI::IsValid(overlay));
    SagaUI::UiInputCaptureState capture;
    capture.mouseCaptured = true;
    capture.focusedSurface.screenId = badge.screenId;
    ui->InputRouter().SetCaptureState(capture);
    EXPECT_FALSE(ui->InputRouter().CaptureState().HasAnyCapture());
    EXPECT_FALSE(screens.AcceptsEvent(badge.screenId, overlay));
    ASSERT_TRUE(screens.HideScreen(badge.screenId).Succeeded());
    ASSERT_TRUE(screens.ShowScreen(edit.screenId).Succeeded());
    ui->Update(0);
    ASSERT_TRUE(ui->InputRouter().CaptureState().textInputActive);
    ASSERT_TRUE(screens.ShowScreen(badge.screenId).Succeeded());
    ui->Update(0);
    EXPECT_TRUE(ui->InputRouter().CaptureState().textInputActive);
    ASSERT_TRUE(screens.ShowScreen(Id("settings")).Succeeded());
    EXPECT_FALSE(ui->InputRouter().CaptureState().textInputActive);
    ASSERT_TRUE(ui->NavigateBack());
    ui->Update(0);
    EXPECT_EQ(ui->Interaction().focusedId, "name");
    EXPECT_TRUE(ui->InputRouter().CaptureState().textInputActive);
    ASSERT_TRUE(ui->NavigateBack());
    EXPECT_TRUE(screens.IsVisible(badge.screenId, overlay));
    EXPECT_FALSE(ui->InputRouter().CaptureState().HasAnyCapture());
}

TEST_F(RuntimeMenuTests, BoundReturnToMenuKeepsTheAncestorAndDiscardsCoveredDocuments)
{
    auto& screens = ui->Screens();
    SagaUI::UiScreenDescriptor help{Id("help"), SagaUI::UiDocumentId::FromContent("pause")};
    help.modal = true;
    ASSERT_TRUE(screens.RegisterScreen(help).Succeeded());
    Bind("help", SagaUI::UiActionType::ReturnToMenu, "pause");
    Bind("pause", SagaUI::UiActionType::NavigateBack, "");
    const auto first = screens.ShowScreen(Id("pause")).document;
    ASSERT_TRUE(screens.ShowScreen(Id("settings")).Succeeded());
    ASSERT_TRUE(screens.ShowScreen(help.screenId).Succeeded());
    Click();
    (void)ui->DispatchUiEvents();
    ASSERT_EQ(screens.MenuStack().size(), 1u);
    EXPECT_EQ(screens.ActiveMenuDocument(), first);
    EXPECT_FALSE(SagaUI::IsValid(screens.LoadedDocument(Id("settings"))));
    Click();
    (void)ui->DispatchUiEvents();
    EXPECT_TRUE(screens.MenuStack().empty());
}
