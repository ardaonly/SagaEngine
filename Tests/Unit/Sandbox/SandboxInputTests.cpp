// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/SandboxInput.h"
#include "SagaSandbox/Core/ScenarioManager.h"
#include "SagaSandbox/UI/DebugHud.h"
#include "SagaSandbox/UI/DebugInput.h"
#include <SagaEngine/Input/Core/InputManager.h>
#include <SagaEngine/Input/Devices/KeyboardDevice.h>
#include <SagaEngine/Input/Devices/MouseDevice.h>
#include <SagaEngine/Platform/IWindow.h>
#include <gtest/gtest.h>
#include <imgui.h>

namespace SagaSandbox
{
namespace
{
namespace Input = SagaEngine::Input;
using Key = Input::KeyCode;
using Button = Input::MouseButton;

class SandboxInputTests : public testing::Test
{
protected:
    void SetUp() override
    {
        previous = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(ImGui::CreateContext());
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
        unsigned char* pixels = nullptr;
        int w = 0, h = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
        hud.Init();
        hud.SetFpsOverlayVisible(false);
        game.RegisterDevice(Input::MakeKeyboardDevice(1));
        game.RegisterDevice(Input::MakeMouseDevice(2));
        Step();
        Step();
    }

    void TearDown() override
    {
        hud.Shutdown();
        ImGui::DestroyContext();
        ImGui::SetCurrentContext(previous);
    }

    void Step(bool focused = true)
    {
        input.frame.frameIndex = ++tick;
        BeginDebugFrame(input, hud, {640, 480, 1280, 960}, 1.f / 60.f, focused);
        input.ConsumeGameplay(game);
        hud.Render(1.f / 60.f, tick);
        if (hud.GetMode() == DebugHud::Mode::Expanded)
        {
            ImGui::SetNextWindowPos({20, 50});
            ImGui::SetNextWindowSize({220, 160});
            ImGui::Begin("Input test", nullptr, ImGuiWindowFlags_NoTitleBar);
            ImGui::SetCursorScreenPos({40, 80});
            if (ImGui::Button("Click", {130, 40})) ++clicks;
            ImGui::SetCursorScreenPos({40, 135});
            ImGui::InputText("Text", text, sizeof(text));
            ImGui::End();
        }
        ImGui::Render();
    }

    void ButtonEvent(bool down, int x, int y)
    {
        input.frame.mouseButtons.push_back({Button::Left, down, x, y, 1, tick});
    }

    ImGuiContext* previous = nullptr;
    ScenarioManager scenarios;
    DebugHud hud{scenarios};
    SandboxInput input;
    Input::InputManager game;
    char text[64]{};
    unsigned tick = 0;
    int clicks = 0;
};

TEST_F(SandboxInputTests, FirstPressOverPanelAndDragOutsideStayWithDebugUi)
{
    EXPECT_FALSE(input.mouseCaptured);
    ButtonEvent(true, 65, 93);
    Step();
    EXPECT_TRUE(input.mouseCaptured);
    EXPECT_FALSE(game.GetMergedState().mouse.IsButtonDown(Button::Left));
    input.frame.mouseMoves.push_back({520, 420, 455, 327, tick});
    Step();
    EXPECT_TRUE(input.mouseCaptured);
    EXPECT_EQ(game.GetMergedState().mouse.relX, 0);
    ButtonEvent(false, 520, 420);
    Step();
    Step();
    EXPECT_EQ(clicks, 0);
    EXPECT_FALSE(input.mouseCaptured);
    ButtonEvent(true, 520, 420);
    Step();
    EXPECT_TRUE(game.GetMergedState().mouse.IsButtonDown(Button::Left));
}

TEST_F(SandboxInputTests, FastTapIsDeliveredToTheButtonExactlyOnce)
{
    ButtonEvent(true, 60, 90);
    ButtonEvent(false, 60, 90);
    Step();
    EXPECT_TRUE(input.mouseCaptured);
    Step();
    Step();
    EXPECT_EQ(clicks, 1);
    EXPECT_FALSE(game.GetMergedState().mouse.IsButtonDown(Button::Left));
}

TEST_F(SandboxInputTests, TextFocusTakesKeyboardAndReceivesUtf8)
{
    ButtonEvent(true, 55, 144);
    Step();
    ButtonEvent(false, 55, 144);
    Step();
    Step();
    EXPECT_TRUE(input.debugText);
    input.frame.text.push_back({"ğ", tick});
    input.frame.keys.push_back({Key::W, true, false, {}, tick});
    Step();
    EXPECT_TRUE(input.keyboardCaptured);
    EXPECT_FALSE(game.GetMergedState().keyboard.IsDown(Key::W));
    EXPECT_STREQ(text, "ğ");
}

TEST_F(SandboxInputTests, RepeatAndFocusLossCannotCycleHud)
{
    input.frame.keys = {{Key::F1, true, false, {}, tick}, {Key::F1, true, true, {}, tick}};
    Step();
    EXPECT_EQ(hud.GetMode(), DebugHud::Mode::Minimal);
    EXPECT_FALSE(game.GetMergedState().keyboard.IsDown(Key::F1));
    input.frame.keys = {{Key::F1, true, false, {}, tick}};
    Step(false);
    EXPECT_EQ(hud.GetMode(), DebugHud::Mode::Minimal);
    input.frame.keys = {{Key::F1, true, false, {}, tick}};
    Step();
    EXPECT_EQ(hud.GetMode(), DebugHud::Mode::Hidden);
    EXPECT_FALSE(input.keyboardCaptured);
    EXPECT_FALSE(input.mouseCaptured);
}

TEST_F(SandboxInputTests, CaptureCancelsHeldControlsWithoutRearmingThem)
{
    input.frame.frameIndex = 42;
    input.frame.frameTimestampUs = 120;
    input.frame.keys = {{Key::W, true, false, {}, 100}};
    ButtonEvent(true, 500, 300);
    input.keyboardCaptured = input.mouseCaptured = false;
    input.ConsumeGameplay(game);
    EXPECT_EQ(game.GetCurrentFrame().tick, 42u);
    EXPECT_EQ(game.GetCurrentFrame().frameTimestampUs, 120u);
    EXPECT_TRUE(input.frame.IsEmpty());
    EXPECT_TRUE(game.GetMergedState().keyboard.IsDown(Key::W));
    EXPECT_TRUE(game.GetMergedState().mouse.IsButtonDown(Button::Left));
    input.keyboardCaptured = input.mouseCaptured = true;
    input.ConsumeGameplay(game);
    input.keyboardCaptured = input.mouseCaptured = false;
    input.frame.keys = {{Key::W, true, true, {}, 150}};
    input.ConsumeGameplay(game);
    EXPECT_FALSE(game.GetMergedState().keyboard.IsDown(Key::W));
    EXPECT_FALSE(game.GetMergedState().mouse.IsButtonDown(Button::Left));
}
} // namespace
} // namespace SagaSandbox
