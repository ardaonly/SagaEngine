// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Input/Backends/IPlatformInputBackend.h>
#include <SagaEngine/Platform/IWindow.h>
#include <SagaEngine/Platform/PlatformFactory.h>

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
