// SPDX-License-Identifier: MPL-2.0
#include "RuntimeGraphics.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <set>
#include <utility>

namespace
{
using namespace SagaRuntimeApp;
using Op = RuntimeWebcam::Operation;
namespace Draw = SagaEngine::Render::Backend;

// Two white or black pixels per side, with no access to physical hardware.
struct Feed final : WebcamDevice
{
    Status next = Status::Waiting;
    std::array<std::uint8_t, 8> pixels{};
    Status Read(WebcamFrame& out) override
    {
        const auto status = std::exchange(next, Status::Waiting);
        if (status == Status::Frame && !out.FromYuy2(pixels, 4, 1, 8)) return Status::Lost;
        return status;
    }
};

struct Screen final : WebcamOverlay::Output
{
    std::set<unsigned> live;
    unsigned uploads = 0;
    Draw::RenderOverlayFrame last;
    Draw::RenderOverlaySubmissionResult InitializeOverlay() override
    { return {Draw::RenderOverlaySubmissionStatus::Success, {}}; }
    Draw::RenderOverlayTextureHandle CreateOverlayTextureResource(
        const Draw::RenderOverlayTextureDesc& desc, const std::uint8_t* data) override
    {
        EXPECT_NE(data, nullptr);
        EXPECT_EQ(desc.width * 4, desc.rowPitchBytes);
        live.insert(++uploads);
        return {uploads, 1};
    }
    void DestroyOverlayTextureResource(Draw::RenderOverlayTextureHandle id) override
    { EXPECT_EQ(live.erase(id.index), 1u); }
    Draw::RenderOverlaySubmissionResult SubmitOverlayFrame(const Draw::RenderOverlayFrame& frame) override
    {
        last = frame;
        for (const auto& list : frame.drawLists)
        {
            EXPECT_EQ(list.indices.size(), 6u);
            EXPECT_EQ(list.vertices.size(), 4u);
            EXPECT_TRUE(live.contains(list.commands.at(0).texture.index));
        }
        return {Draw::RenderOverlaySubmissionStatus::Success, {}};
    }
    void ShutdownOverlay() override { ADD_FAILURE() << "The UI also uses this overlay"; }
};

struct RuntimeWebcamTests : testing::Test
{
    RuntimeGraphics graphics;
    RuntimeWebcam& webcam = graphics.Webcam();
    RuntimeWebcam::Clock::time_point now{};
    int asks = 0, opens = 0;
    bool allow = true;
    Feed* feed = nullptr;
    void SetUp() override { webcam.SetInteractive(true); }
    float Ask(Op op, std::array<float, 4> args = {})
    {
        SagaEngine::Scripting::ScriptGraphicsRequest request{};
        request.operation = op;
        request.numbers = args;
        std::array<float, 4> result{};
        EXPECT_TRUE(graphics.Command(request, result));
        return result[0];
    }
    void Poll(bool focused = true, bool revoke = false)
    {
        webcam.Poll(focused, revoke, [&] { ++asks; return allow; }, [&] {
            ++opens;
            auto source = std::make_unique<Feed>();
            feed = source.get();
            return source;
        }, now);
    }
    void Start()
    {
        Ask(Op::WebcamEnable);
        Poll();
        EXPECT_EQ(0, opens);
        Poll();
        EXPECT_TRUE(webcam.Active());
        EXPECT_EQ(0, Ask(Op::WebcamReady));
    }
    void Frame(std::uint8_t left, std::uint8_t right)
    {
        ASSERT_TRUE(webcam.Active());
        feed->pixels = {left, 128, left, 128, right, 128, right, 128};
        feed->next = WebcamDevice::Status::Frame;
        Poll();
    }
};

TEST_F(RuntimeWebcamTests, NoOpeningWithoutAnInteractiveWindowAndConsent)
{
    webcam.SetInteractive(false);
    Ask(Op::WebcamEnable);
    Poll();
    EXPECT_EQ(1, Ask(Op::WebcamUnavailable));
    webcam.SetInteractive(true);
    Ask(Op::WebcamShow, {75, 5, 20});
    Poll();
    Ask(Op::WebcamEnable);
    Poll(false);
    EXPECT_EQ(0, asks);
    allow = false;
    Poll();
    Ask(Op::WebcamEnable);
    Poll();
    EXPECT_EQ(1, asks);
    EXPECT_EQ(0, opens);
    EXPECT_EQ(1, Ask(Op::WebcamUnavailable));
}

TEST_F(RuntimeWebcamTests, MotionMatchesTheMirroredPreviewAndExpires)
{
    Start();
    Frame(16, 16);
    EXPECT_EQ(1, Ask(Op::WebcamReady));
    EXPECT_EQ(0, Ask(Op::WebcamBrightness));
    EXPECT_EQ(0, Ask(Op::WebcamMotion));
    Frame(235, 16);
    EXPECT_FLOAT_EQ(50, Ask(Op::WebcamBrightness));
    EXPECT_FLOAT_EQ(50, Ask(Op::WebcamMotion));
    EXPECT_EQ(0, Ask(Op::WebcamLeft));
    EXPECT_EQ(100, Ask(Op::WebcamRight));
    Ask(Op::WebcamMirror, {0});
    EXPECT_EQ(100, Ask(Op::WebcamLeft));
    EXPECT_EQ(0, Ask(Op::WebcamRight));
    now += std::chrono::milliseconds(250);
    Poll();
    EXPECT_EQ(0, Ask(Op::WebcamMotion));
    Frame(228, 19);
    EXPECT_EQ(0, Ask(Op::WebcamMotion));
    Frame(235, 235);
    EXPECT_EQ(100, Ask(Op::WebcamBrightness));
    EXPECT_EQ(100, Ask(Op::WebcamRight));
}

TEST_F(RuntimeWebcamTests, ConsentIsRecheckedAgainstFocusAndRevocationBeforeOpening)
{
    Ask(Op::WebcamEnable);
    Poll();
    ASSERT_EQ(1, asks);
    Poll(false);
    EXPECT_EQ(0, opens);
    Poll(true, true);
    Ask(Op::WebcamEnable);
    Poll();
    EXPECT_EQ(0, opens);
    EXPECT_EQ(1, Ask(Op::WebcamUnavailable));
}

TEST_F(RuntimeWebcamTests, AWindowWithoutAPermissionPromptCannotStartCapture)
{
    Ask(Op::WebcamEnable);
    webcam.Poll(true, false, {}, [&] { ++opens; return std::make_unique<Feed>(); });
    Poll();
    EXPECT_EQ(0, opens);
    EXPECT_EQ(1, Ask(Op::WebcamUnavailable));
}

TEST_F(RuntimeWebcamTests, FocusAndSceneChangesDiscardFramesAndF9RevokesForSession)
{
    Start();
    Frame(235, 235);
    Poll(false);
    EXPECT_FALSE(webcam.Active());
    EXPECT_EQ(0, Ask(Op::WebcamReady));
    EXPECT_EQ(0, Ask(Op::WebcamBrightness));
    Poll();
    Frame(16, 16);
    EXPECT_EQ(0, Ask(Op::WebcamMotion));
    EXPECT_EQ(1, asks);
    EXPECT_EQ(2, opens);
    graphics.Reset();
    Poll();
    EXPECT_FALSE(webcam.Active());
    Ask(Op::WebcamEnable);
    Poll();
    Frame(235, 235);
    EXPECT_EQ(0, Ask(Op::WebcamMotion));
    Poll(true, true);
    graphics.Reset();
    Ask(Op::WebcamEnable);
    Poll();
    EXPECT_FALSE(webcam.Active());
    EXPECT_EQ(1, Ask(Op::WebcamUnavailable));
    EXPECT_EQ(0, Ask(Op::WebcamBrightness));
    EXPECT_EQ(1, asks);
    EXPECT_EQ(3, opens);
}

TEST_F(RuntimeWebcamTests, DisconnectAndTimeoutClearThePreview)
{
    Start();
    Frame(235, 235);
    feed->next = WebcamDevice::Status::Lost;
    Poll();
    EXPECT_FALSE(webcam.Active());
    EXPECT_EQ(1, Ask(Op::WebcamUnavailable));
    EXPECT_EQ(0, Ask(Op::WebcamBrightness));
    RuntimeWebcam second;
    second.SetInteractive(true);
    float result = 0;
    ASSERT_TRUE(second.Command(Op::WebcamEnable, {}, result));
    for (int t : {0, 1, 7})
        second.Poll(true, false, [] { return true; }, [] { return std::make_unique<Feed>(); },
                    now + std::chrono::seconds(t));
    EXPECT_FALSE(second.Active());
    ASSERT_TRUE(second.Command(Op::WebcamUnavailable, {}, result));
    EXPECT_EQ(1, result);
}

TEST_F(RuntimeWebcamTests, IndicatorSurvivesHideAndTexturesAreReleased)
{
    Screen screen;
    WebcamOverlay overlay;
    Start();
    Ask(Op::WebcamShow, {90, 5, 20});
    Frame(16, 235);
    ASSERT_TRUE(overlay.Submit(screen, webcam, 1000, 600));
    ASSERT_EQ(2u, screen.last.drawLists.size());
    const auto& quad = screen.last.drawLists.front().vertices;
    ASSERT_EQ(4u, quad.size());
    EXPECT_FLOAT_EQ(800, quad[0].pos[0]);
    EXPECT_FLOAT_EQ(30, quad[0].pos[1]);
    EXPECT_FLOAT_EQ(1, quad[0].uv[0]);
    EXPECT_FLOAT_EQ(1000, quad[2].pos[0]);
    EXPECT_FLOAT_EQ(80, quad[2].pos[1]);
    Ask(Op::WebcamMirror, {0});
    ASSERT_TRUE(overlay.Submit(screen, webcam, 1000, 600));
    EXPECT_EQ(2u, screen.uploads);
    EXPECT_FLOAT_EQ(0, screen.last.drawLists.front().vertices[0].uv[0]);
    Frame(235, 235);
    ASSERT_TRUE(overlay.Submit(screen, webcam, 1000, 600));
    EXPECT_EQ(3u, screen.uploads);
    EXPECT_EQ(2u, screen.live.size());
    Ask(Op::WebcamHide);
    ASSERT_TRUE(overlay.Submit(screen, webcam, 1000, 600));
    EXPECT_EQ(1u, screen.last.drawLists.size());
    EXPECT_EQ(1u, screen.live.size());
    EXPECT_EQ(1, Ask(Op::WebcamReady));
    Ask(Op::WebcamDisable);
    ASSERT_TRUE(overlay.Submit(screen, webcam, 1000, 600));
    EXPECT_TRUE(screen.live.empty());
    EXPECT_FALSE(webcam.Active());
}

TEST(WebcamFrameTests, ConvertsPaddedYuy2AndRejectsTruncatedRows)
{
    WebcamFrame image;
    std::array<std::uint8_t, 10> bytes = {16, 128, 235, 128, 0, 0, 81, 90, 81, 240};
    EXPECT_FALSE(image.FromYuy2(bytes, 2, 2, 7));
    EXPECT_FALSE(image.FromYuy2(bytes, 3, 1, 6));
    EXPECT_FALSE(image.FromYuy2(bytes, 4, 1, 4));
    ASSERT_TRUE(image.FromYuy2(bytes, 2, 2, 6));
    EXPECT_EQ(image.rgba[0], 0);
    EXPECT_EQ(image.rgba[4], 255);
    EXPECT_GT(image.rgba[8], 250);
    EXPECT_LT(image.rgba[9], 3);
    EXPECT_LT(image.rgba[10], 3);
    EXPECT_EQ(image.rgba[11], 255);
}
} // namespace
