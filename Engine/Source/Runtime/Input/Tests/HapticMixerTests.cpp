// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Input/Haptics/HapticMixer.h>
#include <gtest/gtest.h>
#include <limits>

namespace
{
using namespace SagaEngine::Input;

struct Output final : IHapticOutput
{
    struct Sample
    {
        DeviceId id = 0;
        uint16_t a = 0, b = 0;
        uint32_t ms = 0;
    };
    Sample body, triggers;
    unsigned writes = 0;
    bool failBody = false;

    bool WriteMotors(DeviceId id, HapticMotors bank, uint16_t a, uint16_t b, uint32_t ms) noexcept override
    {
        ++writes;
        if (failBody && bank == HapticMotors::Body) return false;
        (bank == HapticMotors::Body ? body : triggers) = {id, a, b, ms};
        return true;
    }
};

class HapticMixerTests : public ::testing::Test
{
protected:
    Output output;
    HapticMixer mixer{output};
    const HapticEffect pulse{{1.f, .5f}, 100};

    void SetUp() override { ASSERT_TRUE(mixer.Connect(42, true, true)); }
};

TEST_F(HapticMixerTests, EnvelopeUsesElapsedTimeAndSkipsMissedPulses)
{
    mixer.Advance(10000);
    const auto handle = mixer.Play(42, {{1.f}, 100, 20, 40, 10, 3});
    ASSERT_TRUE(handle);
    EXPECT_EQ(output.writes, 0u);
    mixer.Advance(20000);
    EXPECT_EQ(output.body.a, 32768);
    mixer.Advance(15000);
    EXPECT_EQ(output.body.a, 32768);
    mixer.Advance(30000);
    EXPECT_EQ(output.body.a, 65535);
    mixer.Advance(90000);
    EXPECT_EQ(output.body.a, 32768);
    mixer.Advance(110000);
    EXPECT_EQ(output.body.ms, 0u);
    EXPECT_EQ(mixer.Device(42)->active, 1u);
    mixer.Advance(250000);
    EXPECT_EQ(output.body.a, 65535);
    mixer.Advance(330000);
    EXPECT_EQ(output.body.a, 0);
    EXPECT_EQ(mixer.Device(42)->active, 0u);
    EXPECT_FALSE(mixer.Stop(handle));
}

TEST_F(HapticMixerTests, HigherTierYieldsDuringGapsAndLowerTierKeepsAging)
{
    const auto base = mixer.Play(42, {{.25f}, 80});
    const auto accent = mixer.Play(42, {{0, 1.f}, 20, 0, 0, 10, 2, 1});
    ASSERT_TRUE(base && accent);
    EXPECT_EQ(output.body.a, 0);
    EXPECT_EQ(output.body.b, 65535);
    mixer.Advance(20000);
    EXPECT_EQ(output.body.a, 16384);
    mixer.Advance(30000);
    EXPECT_EQ(output.body.b, 65535);
    mixer.Advance(50000);
    EXPECT_EQ(output.body.ms, 30u);
    EXPECT_FALSE(mixer.Stop(accent));
    mixer.Advance(80000);
    EXPECT_FALSE(mixer.Stop(base));
}

TEST_F(HapticMixerTests, PeersSaturateBeforeGainAndMuteDoesNotResumeOldEffects)
{
    ASSERT_TRUE(mixer.SetGain(42, .5f));
    const auto a = mixer.Play(42, {{.75f, 0, .25f}});
    const auto b = mixer.Play(42, {{.75f, .5f, .25f}});
    ASSERT_TRUE(a && b);
    EXPECT_EQ(output.body.a, 32768);
    EXPECT_EQ(output.body.b, 16384);
    EXPECT_EQ(output.triggers.a, 16384);
    EXPECT_TRUE(mixer.Stop(b));
    EXPECT_EQ(output.body.a, 24576);
    EXPECT_TRUE(mixer.SetGain(42, 0));
    EXPECT_EQ(output.body.ms | output.triggers.ms, 0u);
    EXPECT_FALSE(mixer.Play(42, pulse));
    EXPECT_TRUE(mixer.SetGain(42, 1));
    EXPECT_FALSE(mixer.Stop(a));
    EXPECT_EQ(output.body.ms, 0u);
}

TEST_F(HapticMixerTests, UnsupportedBanksNeverReceiveWrites)
{
    ASSERT_TRUE(mixer.Connect(43, false, true));
    ASSERT_TRUE(mixer.Connect(44, false, false));
    ASSERT_TRUE(mixer.Connect(45, true, false));
    EXPECT_FALSE(mixer.Play(43, pulse));
    EXPECT_FALSE(mixer.Play(44, pulse));
    EXPECT_FALSE(mixer.Play(45, {{0, 0, 1.f}}));
    EXPECT_TRUE(mixer.Play(43, {{1.f, 1.f, 0, 1.f}}));
    EXPECT_EQ(output.writes, 1u);
    EXPECT_EQ(output.triggers.id, 43u);
    EXPECT_EQ(output.triggers.b, 65535);
    EXPECT_TRUE(mixer.Play(45, {{1.f, 0, 1.f}}));
    EXPECT_EQ(output.writes, 2u);
    EXPECT_EQ(output.body.id, 45u);
    mixer.StopDevice(45);
    EXPECT_EQ(output.body.ms, 0u);
    EXPECT_EQ(mixer.Device(43)->active, 1u);
}

TEST_F(HapticMixerTests, FocusLossIsImmediateAndDoesNotReplayOnRegain)
{
    ASSERT_TRUE(mixer.Connect(43, false, true));
    ASSERT_TRUE(mixer.Play(42, pulse));
    ASSERT_TRUE(mixer.Play(43, {{0, 0, 1.f}}));
    mixer.SetFocused(false);
    EXPECT_FALSE(mixer.Focused());
    EXPECT_EQ(output.body.ms | output.triggers.ms, 0u);
    EXPECT_FALSE(mixer.Play(43, pulse));
    EXPECT_FALSE(mixer.Play(42, pulse));
    mixer.SetFocused(true);
    mixer.Advance(1000);
    EXPECT_EQ(output.writes, 4u);
    EXPECT_TRUE(mixer.Play(42, pulse));
}

TEST_F(HapticMixerTests, InvalidPatternsAndUnboundedDurationsLeaveOutputUntouched)
{
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(mixer.Play(0, pulse));
    EXPECT_FALSE(mixer.Play(1, pulse));
    EXPECT_FALSE(mixer.Play(42, {}));
    EXPECT_FALSE(mixer.Play(42, {{nan}}));
    EXPECT_FALSE(mixer.Play(42, {{1.f, -1.f}}));
    EXPECT_FALSE(mixer.Play(42, {{0, 0, 1.1f}}));
    EXPECT_FALSE(mixer.Play(42, {{1.f}, 0}));
    EXPECT_FALSE(mixer.Play(42, {{1.f}, 1, UINT32_MAX, 2}));
    EXPECT_FALSE(mixer.Play(42, {{1.f}, 1, 0, 0, UINT32_MAX, 2}));
    EXPECT_FALSE(mixer.Play(42, {{1.f}, 1, 0, 0, 0, 0}));
    EXPECT_FALSE(mixer.Play(42, {{1.f}, 30000, 0, 0, 1, 2}));
    EXPECT_FALSE(mixer.SetGain(42, nan));
    EXPECT_FALSE(mixer.SetGain(42, 2));
    EXPECT_EQ(output.writes, 0u);
    EXPECT_TRUE(mixer.Play(42, {{1.f}, 30000, 0, 0, 0, 2}));
    mixer.Advance(UINT64_MAX);
    EXPECT_EQ(mixer.Device(42)->active, 0u);
}

TEST_F(HapticMixerTests, DeviceReuseDropsHandlesAndResetsGain)
{
    EXPECT_FALSE(mixer.Connect(42, true, true));
    EXPECT_FALSE(mixer.Connect(0, true, true));
    EXPECT_EQ(mixer.DeviceAt(0), mixer.Device(42));
    EXPECT_EQ(mixer.DeviceAt(HapticMixer::kMaxDevices), nullptr);
    EXPECT_EQ(mixer.Device(0), nullptr);
    for (uint32_t id = 1; id < HapticMixer::kMaxDevices; ++id)
        ASSERT_TRUE(mixer.Connect(id, true, false));
    EXPECT_FALSE(mixer.Connect(88, true, false));
    ASSERT_TRUE(mixer.SetGain(42, .1f));
    const auto old = mixer.Play(42, pulse);
    ASSERT_TRUE(old);
    mixer.Disconnect(42);
    EXPECT_EQ(output.body.ms, 0u);
    ASSERT_TRUE(mixer.Connect(88, true, false));
    EXPECT_EQ(mixer.DeviceAt(0)->id, 88u);
    EXPECT_TRUE(mixer.Play(88, pulse));
    EXPECT_FALSE(mixer.Stop(old));
    EXPECT_EQ(output.body.a, 65535);
}

TEST_F(HapticMixerTests, RestartUsesNewClockAndNeverRevivesOldHandles)
{
    mixer.Advance(5000000000ULL);
    const auto old = mixer.Play(42, pulse);
    ASSERT_TRUE(old);
    mixer.Reset();
    EXPECT_EQ(output.body.ms, 0u);
    EXPECT_EQ(mixer.Device(42), nullptr);
    ASSERT_TRUE(mixer.Connect(42, true, false));
    mixer.Advance(1000);
    ASSERT_TRUE(mixer.Play(42, pulse));
    EXPECT_FALSE(mixer.Stop(old));
    mixer.Advance(101000);
    EXPECT_EQ(mixer.Device(42)->active, 0u);
}

TEST_F(HapticMixerTests, FullPoolOnlyEvictsForHigherPriority)
{
    const auto first = mixer.Play(42, pulse);
    ASSERT_TRUE(first);
    for (std::size_t n = 1; n < HapticMixer::kMaxEffectsPerDevice; ++n)
        ASSERT_TRUE(mixer.Play(42, pulse));
    EXPECT_FALSE(mixer.Play(42, pulse));
    auto strong = pulse;
    strong.priority = 1;
    EXPECT_TRUE(mixer.Play(42, strong));
    EXPECT_FALSE(mixer.Stop(first));
    EXPECT_EQ(mixer.Device(42)->active, HapticMixer::kMaxEffectsPerDevice);
}

TEST_F(HapticMixerTests, RefreshesWatchdogWithoutResendingEveryFrame)
{
    ASSERT_TRUE(mixer.Play(42, {{1.f}, 1000}));
    EXPECT_EQ(output.body.ms, HapticMixer::kWatchdogMs);
    for (uint64_t us = 0; us < 60000; us += 1000) mixer.Advance(us);
    EXPECT_EQ(output.writes, 1u);
    mixer.Advance(60000);
    EXPECT_EQ(output.writes, 2u);
    ASSERT_TRUE(mixer.Play(42, {{1.f}, 10, 0, 0, 0, 1, 2}));
    EXPECT_EQ(output.body.ms, 10u);
    mixer.Advance(70000);
    EXPECT_EQ(output.body.ms, HapticMixer::kWatchdogMs);
    mixer.Advance(999001);
    EXPECT_EQ(output.body.ms, 1u);
    mixer.Advance(1000000);
    EXPECT_EQ(output.body.ms, 0u);
}

TEST_F(HapticMixerTests, FailedWritesRetryIndependentlyAndStopRetriesAreBounded)
{
    output.failBody = true;
    ASSERT_TRUE(mixer.Play(42, {{1.f, 0, 1.f}}));
    EXPECT_EQ(mixer.Device(42)->writeFailures, 1u);
    EXPECT_EQ(output.triggers.a, 65535);
    output.failBody = false;
    mixer.Advance(1000);
    EXPECT_EQ(output.writes, 3u);
    EXPECT_EQ(output.body.a, 65535);
    output.failBody = true;
    mixer.StopAll();
    EXPECT_EQ(output.triggers.a, 0);
    mixer.Advance(2000);
    EXPECT_EQ(mixer.Device(42)->writeFailures, 3u);
    mixer.Advance(100000);
    const auto writes = output.writes;
    mixer.Advance(200000);
    EXPECT_EQ(output.writes, writes);
}
} // namespace
