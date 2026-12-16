// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioManager.h"
#include "SagaSandbox/UI/DebugHud.h"
#include "SagaSandbox/Render/ContourBackdrop.h"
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

TEST_F(SandboxSwissThemeTests, NarrowInspectorKeepsControlsInRangeWithDefaultFont)
{
    float zoom = 1.f, inset = 0.f;
    int scale = 0;
    ImGui::NewFrame();
    ImGui::SetNextWindowSize({292, 320});
    ImGui::Begin("Inspector test");
    EXPECT_EQ(Swiss::MetricFont(), ImGui::GetFont());
    Swiss::Choice("Scale", scale, {"Native", "Fit"});
    Swiss::Range("UI scale", zoom, .75f, 2.f, "%.2fx");
    Swiss::Range("Safe inset", inset, 0.f, 15.f, "%.0f%%");
    EXPECT_LE(ImGui::GetItemRectMax().x, ImGui::GetWindowPos().x + ImGui::GetWindowSize().x);
    ImGui::End();
    ImGui::Render();
    EXPECT_FLOAT_EQ(zoom, 1.f);
    EXPECT_FLOAT_EQ(inset, 0.f);
    EXPECT_EQ(scale, 0);
}

TEST_F(SandboxSwissThemeTests, ToggleRespondsOnceToClickOnItsLabel)
{
    auto& io = ImGui::GetIO();
    bool value = false;
    ImVec2 hit;
    auto frame = [&]()
    {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({10, 10});
        ImGui::SetNextWindowSize({300, 150});
        ImGui::Begin("Test controls");
        const bool changed = Swiss::Toggle("Element bounds", value);
        hit = ImGui::GetItemRectMax();
        ImGui::End();
        ImGui::Render();
        return changed;
    };
    EXPECT_FALSE(frame());
    io.AddMousePosEvent(hit.x - 8, hit.y - 8);
    EXPECT_FALSE(frame());
    io.AddMouseButtonEvent(0, true);
    EXPECT_FALSE(frame());
    io.AddMouseButtonEvent(0, false);
    EXPECT_TRUE(frame());
    EXPECT_TRUE(value);
    EXPECT_FALSE(frame());
    EXPECT_TRUE(value);
}

namespace RB = SagaEngine::Render::Backend;

class BackdropPort final : public RB::IRenderOverlaySubmission
{
public:
    int created = 0, destroyed = 0, submitted = 0;
    bool fail = false;
    RB::RenderOverlaySubmissionResult InitializeOverlay() override { return {}; }
    void ShutdownOverlay() override { ADD_FAILURE() << "The host owns the overlay"; }
    RB::RenderOverlayTextureHandle CreateOverlayTextureResource(
        const RB::RenderOverlayTextureDesc& desc, const std::uint8_t* pixels) override
    {
        ++created;
        EXPECT_EQ(desc.rowPitchBytes, desc.width * 4u);
        EXPECT_NE(pixels, nullptr);
        return fail ? RB::RenderOverlayTextureHandle{} : RB::RenderOverlayTextureHandle{1, 1};
    }
    void DestroyOverlayTextureResource(RB::RenderOverlayTextureHandle handle) override
    {
        EXPECT_TRUE(handle.IsValid());
        ++destroyed;
    }
    RB::RenderOverlaySubmissionResult SubmitOverlayFrame(const RB::RenderOverlayFrame& frame) override
    {
        ++submitted;
        const auto& list = frame.drawLists.at(0);
        const auto& command = list.commands.at(0);
        EXPECT_TRUE(command.texture.IsValid());
        EXPECT_EQ(command.elementCount, list.indices.size());
        EXPECT_EQ(command.clipRect.right, frame.displaySize[0]);
        EXPECT_EQ(command.clipRect.bottom, frame.displaySize[1]);
        for (auto i : list.indices) EXPECT_LT(i, list.vertices.size());
        return {RB::RenderOverlaySubmissionStatus::Success, {}};
    }
};

TEST(SandboxBackdrop, ResizeAndThemeChangeKeepOneTextureAndReleaseItOnce)
{
    BackdropPort port;
    {
        Render::ContourBackdrop backdrop(port);
        EXPECT_FALSE(backdrop.Draw(0, 0, false));
        EXPECT_TRUE(backdrop.Draw(1280, 720, false));
        EXPECT_TRUE(backdrop.Draw(720, 1280, true));
        EXPECT_EQ(port.created, 1);
        EXPECT_EQ(port.submitted, 2);
        EXPECT_EQ(port.destroyed, 0);
    }
    EXPECT_EQ(port.destroyed, 1);
}

TEST(SandboxBackdrop, FailedUploadDoesNotSubmitOrDestroyInvalidHandles)
{
    BackdropPort port;
    port.fail = true;
    {
        Render::ContourBackdrop backdrop(port);
        EXPECT_FALSE(backdrop.Draw(1280, 720, false));
    }
    EXPECT_EQ(port.submitted, 0);
    EXPECT_EQ(port.destroyed, 0);
}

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
    EXPECT_EQ(ImGui::ColorConvertFloat4ToU32(style.Colors[ImGuiCol_PlotLines]),
              IM_COL32(199, 204, 214, 255));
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
