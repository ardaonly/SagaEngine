// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioManager.h"
#include "SagaSandbox/UI/DebugHud.h"
#include "SagaSandbox/UI/SwissTechnical.h"
#include <gtest/gtest.h>

namespace SagaSandbox
{
namespace
{
class SandboxSwissThemeTests : public testing::Test
{
protected:
    void SetUp() override
    {
        previous_ = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(ImGui::CreateContext());
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1280, 720);
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        unsigned char* pixels = nullptr;
        int width = 0, height = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        ASSERT_NE(pixels, nullptr);
        Swiss::Apply();
    }
    void TearDown() override
    {
        ImGui::DestroyContext();
        ImGui::SetCurrentContext(previous_);
    }

    ImGuiContext* previous_ = nullptr;
};

TEST_F(SandboxSwissThemeTests, ApplyingStyleTwiceDoesNotRescaleOrRebuildFonts)
{
    const auto padding = ImGui::GetStyle().WindowPadding;
    auto* atlas = ImGui::GetIO().Fonts;
    Swiss::Apply();
    const auto& style = ImGui::GetStyle();
    EXPECT_EQ(style.WindowPadding.x, padding.x);
    EXPECT_EQ(style.WindowPadding.y, padding.y);
    EXPECT_EQ(style.FrameRounding, 0);
    EXPECT_EQ(style.WindowRounding, 0);
    EXPECT_EQ(ImGui::ColorConvertFloat4ToU32(style.Colors[ImGuiCol_ButtonActive]),
              IM_COL32(31, 94, 255, 255));
    EXPECT_EQ(ImGui::GetIO().Fonts, atlas);
    EXPECT_TRUE(atlas->IsBuilt());
}

TEST_F(SandboxSwissThemeTests, HiddenAndMinimalSkipPanelsAndExpandedCanReopenThem)
{
    class Probe final : public IDebugPanel
    {
    public:
        std::string_view GetTitle() const noexcept override { return "Probe"; }
        void Render(float, uint64_t) override { ++calls; }
        int calls = 0;
    };
    ScenarioManager scenarios;
    DebugHud hud(scenarios);
    hud.Init();
    auto panel = std::make_unique<Probe>();
    auto* probe = panel.get();
    hud.PushScenarioPanel(std::move(panel));
    const auto frame = [&]()
    {
        ImGui::NewFrame();
        hud.Render(0.016f, 1);
        ImGui::Render();
        return ImGui::GetDrawData()->TotalVtxCount;
    };
    frame();
    EXPECT_EQ(probe->calls, 1);
    hud.CycleMode();
    frame();
    EXPECT_GT(frame(), 0);
    EXPECT_EQ(probe->calls, 1);
    hud.CycleMode();
    EXPECT_FALSE(hud.IsVisible());
    EXPECT_EQ(frame(), 0);
    hud.CycleMode();
    probe->Close();
    frame();
    EXPECT_EQ(probe->calls, 1);
    probe->Open();
    frame();
    EXPECT_EQ(probe->calls, 2);
    hud.Shutdown();
}
} // namespace
} // namespace SagaSandbox
