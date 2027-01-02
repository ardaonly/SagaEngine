// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Input/Replay/InputReplay.h"

#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>

namespace
{
using namespace SagaEngine::Input;

// Independent bit-at-a-time CRC lets tests reach the command validator with a valid checksum.
void Seal(std::vector<uint8_t>& bytes)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < bytes.size() - 4; ++i)
    {
        crc ^= bytes[i];
        for (int j = 0; j < 8; ++j) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
    }
    for (int i = 0; i < 4; ++i) bytes[bytes.size() - 4 + i] = static_cast<uint8_t>(~crc >> (8 * i));
}

class InputReplayTests : public testing::Test
{
protected:
    InputActionSet actions;
    InputCommandStream stream;
    InputReplay tape;
    InputCommandLayout layout{"Move", "", {{"Run", kButtonSprint, CommandTrigger::Hold}, {"Jump", kButtonJump}}};

    void SetUp() override
    {
        ASSERT_TRUE(actions.Bind("Jump", KeyCode::Space));
        ASSERT_TRUE(actions.Bind("Run", KeyCode::R));
        ASSERT_TRUE(actions.BindAxis("Move", ActionValueType::Axis2D,
            *ParseAxisBinding(ActionValueType::Axis2D, "Keyboard", "W", "PositiveY")));
        ASSERT_TRUE(stream.Configure(actions, layout));
    }

    void TapAndMove()
    {
        RawInputFrame frame;
        frame.keys = {{KeyCode::Space, true}, {KeyCode::Space, false}, {KeyCode::W, true}};
        actions.Advance(frame);
        stream.Sample(actions);
    }

    void Capture()
    {
        ASSERT_EQ(tape.Record(stream, 60), ReplayResult::Ok);
        TapAndMove();
        ASSERT_EQ(tape.QueueTick(stream, 10, 500, 60), QueueInputResult::Queued);
        stream.CancelInput();
        ASSERT_EQ(tape.QueueTick(stream, 12, 900, 60), QueueInputResult::Queued);
        tape.Stop();
    }
};

TEST_F(InputReplayTests, LongAnalogSweepRoundTripsNearTheUnitCircleAcrossAckWindows)
{
    InputActionSet analog;
    ASSERT_TRUE(analog.BindAxis("Move", ActionValueType::Axis2D,
        *ParseAxisBinding(ActionValueType::Axis2D, "Gamepad", "LeftStick", "", {0.f})));
    ASSERT_TRUE(stream.Configure(analog, {"Move", "", {}}));
    ASSERT_EQ(tape.Record(stream, 30), ReplayResult::Ok);
    for (uint32_t tick = 1; tick <= 10000; ++tick)
    {
        const float angle = tick == 1 ? 0.0001f : static_cast<float>(tick) * 0.03f;
        RawInputFrame frame;
        frame.gamepadAxes = {{1, GamepadAxis::LeftX, std::cos(angle), tick},
                             {1, GamepadAxis::LeftY, std::sin(angle), tick}};
        analog.Advance(frame);
        stream.Sample(analog);
        ASSERT_EQ(tape.QueueTick(stream, tick, tick, 30), QueueInputResult::Queued);
        if (tick % 100 == 0)
        {
            ASSERT_EQ(stream.Flush([](auto&) { return true; }), 100u);
            ASSERT_TRUE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(tick, tick)));
        }
    }
    tape.Stop();
    const auto data = tape.Encode();
    InputReplay loaded;
    ASSERT_EQ(loaded.Decode(data, stream, 30), ReplayResult::Ok);
    EXPECT_EQ(loaded.Duration(), 10000u);
    EXPECT_EQ(loaded.Encode(), data);
}

TEST_F(InputReplayTests, PortableGoldenFileLocksHeaderLayoutEndianAndChecksum)
{
    ASSERT_EQ(tape.Record(stream, 60), ReplayResult::Ok);
    ASSERT_EQ(tape.QueueTick(stream, 123, 0x0102030405060708ull, 60), QueueInputResult::Queued);
    tape.Stop();
    const std::vector<uint8_t> golden{
        0x53, 0x41, 0x47, 0x41, 0x49, 0x4e, 0x50, 0x54, 0x01, 0x00, 0x00, 0x00,
        0x28, 0x00, 0x00, 0x00, 0x3c, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
        0x73, 0xfb, 0x2e, 0xa5, 0xf9, 0x18, 0x83, 0x6f, 0x01, 0x01, 0x00, 0x00,
        0x00, 0x7b, 0x00, 0x00, 0x00, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02,
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00,
        0x7f, 0xf7, 0x66, 0x0f
    };
    EXPECT_EQ(tape.Encode(), golden);
    ASSERT_EQ(tape.Decode(golden, stream, 60), ReplayResult::Ok);
    EXPECT_EQ(+tape.Commands().front().clientTimeUs, 0x0102030405060708ull);
}

TEST_F(InputReplayTests, RecordingRequiresConfiguredLayoutAndValidClock)
{
    InputCommandStream empty;
    EXPECT_EQ(tape.Record(empty, 60), ReplayResult::LayoutMismatch);
    EXPECT_EQ(tape.Play(stream, 60), ReplayResult::Empty);
    EXPECT_EQ(tape.Record(stream, 0), ReplayResult::InvalidRate);
    EXPECT_EQ(tape.Record(stream, 1001), ReplayResult::InvalidRate);
    EXPECT_EQ(tape.Record(stream, 60, 0), ReplayResult::LimitReached);
    EXPECT_EQ(tape.Record(stream, 60, InputReplay::kMaxTicks + 1), ReplayResult::LimitReached);
    ASSERT_EQ(tape.Record(stream, 60), ReplayResult::Ok);
    EXPECT_EQ(tape.Record(stream, 60), ReplayResult::Busy);
    EXPECT_EQ(tape.Play(stream, 60), ReplayResult::Busy);
    EXPECT_EQ(tape.Decode({}, stream, 60), ReplayResult::Busy);
    EXPECT_FALSE(tape.Seek(0));
    EXPECT_FALSE(tape.Step());
}

TEST_F(InputReplayTests, CaptureLimitAndClockChangeDoNotBlockLiveCommands)
{
    ASSERT_EQ(tape.Record(stream, 60, 2), ReplayResult::Ok);
    EXPECT_EQ(tape.QueueTick(stream, 0, 0, 60), QueueInputResult::Queued);
    EXPECT_EQ(tape.QueueTick(stream, 0, 0, 60), QueueInputResult::StaleTick);
    EXPECT_EQ(tape.QueueTick(stream, 1, 1, 60), QueueInputResult::Queued);
    EXPECT_EQ(tape.Mode(), ReplayMode::Idle);
    EXPECT_EQ(tape.CaptureStatus(), ReplayResult::LimitReached);
    EXPECT_EQ(tape.QueueTick(stream, 2, 2, 60), QueueInputResult::Queued);
    EXPECT_EQ(tape.Commands().size(), 2u);
    ASSERT_EQ(tape.Record(stream, 60), ReplayResult::Ok);
    EXPECT_EQ(tape.QueueTick(stream, 3, 3, 64), QueueInputResult::Queued);
    EXPECT_EQ(tape.CaptureStatus(), ReplayResult::RateMismatch);
    EXPECT_EQ(stream.History().GetPendingCount(), 4u);
    EXPECT_TRUE(tape.Commands().empty());
}

TEST_F(InputReplayTests, ResetOrSkippedSequenceCannotSpliceTwoSessions)
{
    ASSERT_EQ(tape.Record(stream, 60), ReplayResult::Ok);
    ASSERT_EQ(tape.QueueTick(stream, 1, 1, 60), QueueInputResult::Queued);
    stream.Reset();
    ASSERT_EQ(tape.QueueTick(stream, 2, 2, 60), QueueInputResult::Queued);
    EXPECT_EQ(tape.CaptureStatus(), ReplayResult::InvalidCommand);
    EXPECT_EQ(tape.Commands().size(), 1u);
    EXPECT_EQ(tape.Mode(), ReplayMode::Idle);
}

TEST_F(InputReplayTests, SeekPauseSingleStepLoopAndFinishRespectEmptyTicks)
{
    Capture();
    ASSERT_EQ(tape.Duration(), 3u);
    ASSERT_EQ(tape.Play(stream, 60), ReplayResult::Ok);
    tape.Pause();
    EXPECT_FALSE(tape.Next());
    EXPECT_EQ(tape.Cursor(), 0u);
    ASSERT_TRUE(tape.Step());
    EXPECT_FALSE(tape.Step());
    const auto first = tape.Next();
    ASSERT_TRUE(first);
    EXPECT_EQ(+first->buttons, kButtonJump);
    EXPECT_EQ(+first->moveY, kFixedScale);
    EXPECT_EQ(tape.Mode(), ReplayMode::Paused);
    EXPECT_FALSE(tape.Next());
    EXPECT_EQ(tape.Cursor(), 1u);
    EXPECT_FALSE(tape.Seek(3));
    tape.Resume();
    EXPECT_FALSE(tape.Next());
    EXPECT_EQ(tape.Cursor(), 2u);
    ASSERT_TRUE(tape.Next());
    EXPECT_EQ(tape.Mode(), ReplayMode::Finished);
    EXPECT_FALSE(tape.Next());
    ASSERT_TRUE(tape.Seek(1));
    EXPECT_EQ(tape.Mode(), ReplayMode::Paused);
    tape.SetLoop(true);
    tape.Resume();
    EXPECT_FALSE(tape.Next());
    const auto last = tape.Next();
    ASSERT_TRUE(last);
    EXPECT_EQ(+last->simulationTick, 12u);
    EXPECT_EQ(tape.Cursor(), 0u);
    ASSERT_TRUE(tape.Next());
    tape.Stop();
    EXPECT_FALSE(tape.Next());
}

TEST_F(InputReplayTests, PlaybackKeepsFreshSequenceAndMutesLiveInputUntilStopped)
{
    Capture();
    ASSERT_EQ(tape.Play(stream, 60), ReplayResult::Ok);
    EXPECT_EQ(tape.QueueTick(stream, 13, 1000, 30), QueueInputResult::IncompatibleReplay);
    EXPECT_EQ(tape.QueueTick(stream, 12, 1000, 60), QueueInputResult::StaleTick);
    EXPECT_EQ(tape.Cursor(), 0u);
    ASSERT_EQ(tape.QueueTick(stream, 13, 1000, 60), QueueInputResult::Queued);
    const auto first = stream.History().FindByTick(13);
    ASSERT_TRUE(first);
    EXPECT_EQ(+first->sequence, 3u);
    EXPECT_EQ(+first->simulationTick, 13u);
    EXPECT_EQ(+first->clientTimeUs, 1000u);
    EXPECT_EQ(+first->buttons, kButtonJump);
    EXPECT_EQ(+first->moveY, kFixedScale);
    tape.Pause();
    TapAndMove();
    ASSERT_EQ(tape.QueueTick(stream, 14, 1100, 60), QueueInputResult::Queued);
    EXPECT_EQ(tape.Cursor(), 1u);
    tape.Resume();
    for (uint32_t tick = 15; tick <= 17; ++tick)
    {
        TapAndMove();
        ASSERT_EQ(tape.QueueTick(stream, tick, 1500, 60), QueueInputResult::Queued);
    }
    ASSERT_EQ(tape.Mode(), ReplayMode::Finished);
    tape.Stop();
    ASSERT_EQ(tape.QueueTick(stream, 18, 1800, 60), QueueInputResult::Queued);
    for (uint32_t tick = 14; tick <= 18; ++tick)
    {
        const auto cmd = stream.History().FindByTick(tick);
        ASSERT_TRUE(cmd);
        EXPECT_EQ(+cmd->buttons, 0u);
        EXPECT_EQ(+cmd->moveY, 0);
    }
}

TEST_F(InputReplayTests, SparseCaptureAtTickLimitKeepsGapsAndOriginalWireTicks)
{
    constexpr auto end = UINT32_MAX;
    ASSERT_EQ(tape.Record(stream, 60, 4), ReplayResult::Ok);
    ASSERT_EQ(tape.QueueTick(stream, end - 3, 10, 60), QueueInputResult::Queued);
    ASSERT_EQ(tape.QueueTick(stream, end, 20, 60), QueueInputResult::Queued);
    ASSERT_EQ(tape.CaptureStatus(), ReplayResult::LimitReached);
    InputReplay loaded;
    ASSERT_EQ(loaded.Decode(tape.Encode(), stream, 60), ReplayResult::Ok);
    EXPECT_EQ(loaded.Duration(), 4u);
    ASSERT_EQ(loaded.Play(stream, 60), ReplayResult::Ok);
    ASSERT_TRUE(loaded.Seek(2));
    EXPECT_FALSE(loaded.Next());
    const auto last = loaded.Next();
    ASSERT_TRUE(last);
    EXPECT_EQ(+last->simulationTick, end);
    EXPECT_EQ(loaded.Mode(), ReplayMode::Finished);
    EXPECT_FALSE(loaded.Seek(4));
    EXPECT_EQ(loaded.Cursor(), 4u);
    EXPECT_EQ(loaded.Encode(), tape.Encode());
}

TEST_F(InputReplayTests, PendingStepSurvivesBackpressureWithoutRepeatingButton)
{
    Capture();
    stream.Reset();
    for (uint32_t tick = 0; tick < kMaxUnackedCommands; ++tick)
        ASSERT_EQ(stream.QueueTick(tick, tick), QueueInputResult::Queued);
    ASSERT_EQ(tape.Play(stream, 60), ReplayResult::Ok);
    tape.Pause();
    ASSERT_TRUE(tape.Step());
    EXPECT_EQ(tape.QueueTick(stream, 300, 0, 60), QueueInputResult::Full);
    EXPECT_EQ(tape.Cursor(), 0u);
    ASSERT_EQ(stream.Flush([](auto&) { return true; }), kMaxUnackedCommands);
    ASSERT_TRUE(stream.ReceiveZoneAck(ZoneInputFrames::Acknowledge(2, 300)));
    ASSERT_EQ(tape.QueueTick(stream, 301, 0, 60), QueueInputResult::Queued);
    ASSERT_EQ(tape.QueueTick(stream, 302, 0, 60), QueueInputResult::Queued);
    EXPECT_EQ(tape.Cursor(), 1u);
    const auto pending = stream.History().PeekPending();
    ASSERT_EQ(pending.size(), 2u);
    EXPECT_EQ(+pending[0].buttons, kButtonJump);
    EXPECT_EQ(+pending[1].buttons, 0u);
}

TEST_F(InputReplayTests, LayoutIgnoresPhysicalBindingsAndDeclarationOrderButRequiresMatchingSemantics)
{
    Capture();
    InputActionSet other;
    ASSERT_TRUE(other.Bind("Jump", KeyCode::E));
    ASSERT_TRUE(other.Bind("Run", KeyCode::Q));
    ASSERT_TRUE(other.BindAxis("Move", ActionValueType::Axis2D,
        *ParseAxisBinding(ActionValueType::Axis2D, "Gamepad", "LeftStick", "", {0.f})));
    InputCommandStream target;
    std::reverse(layout.buttons.begin(), layout.buttons.end());
    ASSERT_TRUE(target.Configure(other, layout));
    const auto data = tape.Encode();
    EXPECT_EQ(tape.Decode(data, target, 30), ReplayResult::RateMismatch);
    EXPECT_EQ(tape.Decode(data, target, 60), ReplayResult::Ok);
    layout.buttons.front().trigger = CommandTrigger::Release;
    ASSERT_TRUE(target.Configure(other, layout));
    EXPECT_EQ(tape.Decode(data, target, 60), ReplayResult::LayoutMismatch);
    EXPECT_EQ(tape.Play(target, 60), ReplayResult::LayoutMismatch);
    EXPECT_EQ(tape.Encode(), data);
}

TEST_F(InputReplayTests, EveryTruncationAndSingleByteCorruptionFailsWithoutReplacingRecording)
{
    Capture();
    const auto good = tape.Encode();
    for (size_t i = 0; i < good.size(); ++i)
    {
        EXPECT_NE(tape.Decode(std::span(good).first(i), stream, 60), ReplayResult::Ok) << i;
        auto corrupt = good;
        corrupt[i] ^= 1;
        EXPECT_NE(tape.Decode(corrupt, stream, 60), ReplayResult::Ok) << i;
    }
    auto extra = good;
    extra.push_back(0);
    EXPECT_EQ(tape.Decode(extra, stream, 60), ReplayResult::InvalidFormat);
    EXPECT_EQ(tape.Encode(), good);
}

TEST_F(InputReplayTests, ValidChecksumDoesNotBypassCommandBoundsOrTimelineValidation)
{
    Capture();
    const auto good = tape.Encode();
    for (const auto offset : {32, 33, 49, 55, 61, 69, 70, 71, 73, 77})
    {
        auto corrupt = good;
        corrupt[offset] = offset == 55 ? 2 : 0xff;
        if (offset == 77) corrupt[offset] = 10;
        Seal(corrupt);
        EXPECT_EQ(tape.Decode(corrupt, stream, 60), ReplayResult::InvalidCommand) << offset;
    }
    auto diagonal = good;
    diagonal[55] = 1; // (1, 1) is outside the unit circle even though each component is valid.
    Seal(diagonal);
    EXPECT_EQ(tape.Decode(diagonal, stream, 60), ReplayResult::InvalidCommand);
    auto huge = good;
    std::fill_n(huge.begin() + 20, 4, 0xff);
    EXPECT_EQ(tape.Decode(huge, stream, 60), ReplayResult::LimitReached);
    huge = good;
    std::fill_n(huge.begin() + 77, 4, 0xff);
    Seal(huge);
    EXPECT_EQ(tape.Decode(huge, stream, 60), ReplayResult::LimitReached);
    EXPECT_EQ(tape.Encode(), good);
}

TEST_F(InputReplayTests, FileRoundTripAndFailedReplacementPreservePreviousCapture)
{
    namespace fs = std::filesystem;
    const auto path = fs::temp_directory_path() / ("SagaReplay-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".sagainput");
    auto staging = path;
    staging += ".writing";
    EXPECT_EQ(tape.Save(path), ReplayResult::Empty);
    Capture();
    ASSERT_EQ(tape.Save(path), ReplayResult::Ok);
    const auto good = tape.Encode();
    InputReplay loaded;
    ASSERT_EQ(loaded.Load(path, stream, 60), ReplayResult::Ok);
    EXPECT_EQ(loaded.Encode(), good);
    ASSERT_TRUE(fs::create_directory(staging));
    ASSERT_EQ(tape.Record(stream, 60), ReplayResult::Ok);
    ASSERT_EQ(tape.QueueTick(stream, 40, 1000, 60), QueueInputResult::Queued);
    tape.Stop();
    EXPECT_EQ(tape.Save(path), ReplayResult::IoError);
    ASSERT_TRUE(fs::remove(staging));
    ASSERT_EQ(loaded.Load(path, stream, 60), ReplayResult::Ok);
    EXPECT_EQ(loaded.Encode(), good);
    EXPECT_EQ(tape.Save(path), ReplayResult::Ok);
    ASSERT_EQ(loaded.Load(path, stream, 60), ReplayResult::Ok);
    EXPECT_EQ(loaded.Encode(), tape.Encode());
    std::ofstream(path, std::ios::binary) << "bad";
    EXPECT_EQ(loaded.Load(path, stream, 60), ReplayResult::InvalidFormat);
    EXPECT_EQ(loaded.Encode(), tape.Encode());
    EXPECT_TRUE(fs::remove(path));
    EXPECT_EQ(loaded.Load(path, stream, 60), ReplayResult::IoError);
}
} // namespace
