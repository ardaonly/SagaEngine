// SPDX-License-Identifier: MPL-2.0
#include "RuntimeAudioSession.h"
#include "RuntimeScriptSession.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>

namespace
{
using Audio = SagaRuntimeApp::RuntimeAudioSession;
using Mix = SagaEngine::Scripting::ScriptMixOperation;
using Microphone = SagaEngine::Audio::Microphone;

// No hardware or recorded audio. The caller supplies a constant signal or silence.
struct TestInput final : Microphone
{
    bool running = true;
    float sample = 0;
    std::size_t frames = 0;
    bool Running() const override { return running; }
    std::size_t Read(std::span<float> out) override
    {
        const auto n = std::min(frames, out.size());
        std::fill_n(out.begin(), n, sample);
        frames -= n;
        return n;
    }
};

struct RuntimeMicrophoneTests : testing::Test
{
    Audio sound;
    int questions = 0;
    int opens = 0;
    bool allow = true;
    TestInput* source = nullptr;

    void SetUp() override { ASSERT_FALSE(sound.Start(std::nullopt, Audio::Output::Offline)); }
    bool Poll(bool focused = true, bool revoke = false)
    {
        return sound.PollMicrophone(focused, revoke, [&] { ++questions; return allow; }, [&] {
            ++opens;
            auto device = std::make_unique<TestInput>();
            source = device.get();
            return device;
        });
    }
    double Ask(Mix op, float value = 0)
    {
        double result = -1;
        EXPECT_TRUE(sound.Mix(op, {}, 0, {}, {value}, result));
        return result;
    }
    void Feed(float value, std::size_t frames)
    {
        ASSERT_NE(nullptr, source);
        source->sample = value;
        source->frames = frames;
        ASSERT_TRUE(Poll());
    }
    float Peak()
    {
        std::array<float, 960> stereo{};
        EXPECT_TRUE(sound.RenderOffline(stereo));
        float peak = 0;
        for (float f : stereo) peak = std::max(peak, std::abs(f));
        return peak;
    }
};

TEST_F(RuntimeMicrophoneTests, DenialAndHeadlessNeverOpenADevice)
{
    EXPECT_FALSE(Poll());
    allow = false;
    Ask(Mix::MicEnable);
    EXPECT_FALSE(Poll(false));
    EXPECT_EQ(0, questions);
    EXPECT_FALSE(Poll());
    Ask(Mix::MicEnable);
    EXPECT_FALSE(Poll());
    EXPECT_EQ(1, questions);
    EXPECT_EQ(0, opens);
    EXPECT_EQ(1, Ask(Mix::MicUnavailable));
    EXPECT_EQ(0, Ask(Mix::MicLevel));
    EXPECT_EQ(0, Ask(Mix::MicKeep, 2));
    sound.Shutdown();
    ASSERT_FALSE(sound.Start(std::nullopt, Audio::Output::Silent));
    allow = true;
    Ask(Mix::MicEnable);
    EXPECT_FALSE(Poll());
    EXPECT_EQ(1, questions);
    EXPECT_EQ(0, opens);
    EXPECT_EQ(1, Ask(Mix::MicUnavailable));
}

TEST_F(RuntimeMicrophoneTests, FocusGapsDoNotJoinTakesAndRevocationCannotBeUndoneByScripts)
{
    Ask(Mix::MicEnable);
    EXPECT_EQ(0, Ask(Mix::MicListening));
    ASSERT_TRUE(Poll());
    Feed(.1f, 4800);
    EXPECT_NEAR(66.67, Ask(Mix::MicLevel), .01);
    EXPECT_FALSE(Poll(false));
    EXPECT_EQ(0, Ask(Mix::MicLevel));
    EXPECT_EQ(0, Ask(Mix::MicListening));
    ASSERT_TRUE(Poll());
    EXPECT_EQ(1, questions);
    EXPECT_EQ(2, opens);
    EXPECT_EQ(0, Ask(Mix::MicKeep, 5));
    Feed(.2f, 4800);
    EXPECT_EQ(1, Ask(Mix::MicKeep, 5));
    ASSERT_GT(Ask(Mix::MicPlay, 1), 0);
    EXPECT_GT(Peak(), .05f);
    EXPECT_FALSE(Poll(true, true));
    EXPECT_EQ(0, Ask(Mix::MicHasClip));
    EXPECT_EQ(0, Ask(Mix::MicPlay, 1));
    EXPECT_EQ(0, Ask(Mix::MicEnable));
    EXPECT_EQ(0, Peak());
    EXPECT_FALSE(Poll());
    EXPECT_EQ(1, questions);
}

TEST_F(RuntimeMicrophoneTests, KeepsOnlyRecentSamplesAcrossWrapAndReplaysAtPitchWithoutABank)
{
    Ask(Mix::MicEnable);
    ASSERT_TRUE(Poll());
    for (int i = 0; i < 20; ++i) Feed(.03f, 24000);
    Feed(.4f, 4800);
    ASSERT_EQ(1, Ask(Mix::MicKeep, .2f));
    EXPECT_EQ(0, Ask(Mix::MicKeep, 11));
    EXPECT_EQ(0, Ask(Mix::MicKeep, std::numeric_limits<float>::quiet_NaN()));
    Feed(0, 4800);
    EXPECT_EQ(0, Ask(Mix::MicLevel));
    EXPECT_EQ(0, Ask(Mix::MicPlay, 0));
    EXPECT_GT(Ask(Mix::MicPlay, 2), 0);
    EXPECT_LT(Peak(), .08f);
    for (int i = 0; i < 5; ++i) Peak();
    EXPECT_GT(Peak(), .15f);
    for (int i = 0; i < 5; ++i) Peak();
    EXPECT_EQ(0, Peak());
    EXPECT_GT(Ask(Mix::MicPlay, 1), 0);
    for (int i = 0; i < 12; ++i) Peak();
    EXPECT_GT(Peak(), .15f);
    Ask(Mix::MicStop);
    EXPECT_EQ(1, Ask(Mix::MicHasClip));
    source->frames = 480;
    source->sample = .8f;
    Ask(Mix::MicClear);
    ASSERT_TRUE(Poll());
    EXPECT_EQ(0, Ask(Mix::MicLevel));
    EXPECT_EQ(0, Ask(Mix::MicHasClip));
    EXPECT_EQ(0, Ask(Mix::MicKeep, 5));
    EXPECT_EQ(1, Ask(Mix::MicListening));
    Feed(.3f, 960);
    Ask(Mix::MicKeep, 1);
    Ask(Mix::MicDisable);
    EXPECT_EQ(0, Ask(Mix::MicHasClip));
    EXPECT_EQ(0, Ask(Mix::MicListening));
}

TEST_F(RuntimeMicrophoneTests, RecordingFollowsTheSpeakerAndIsForgottenWhenLeavingTheScene)
{
    SagaRuntime::Play::RuntimeSceneArtifact scene;
    scene.entities.push_back({.entityId = "monster", .name = "Monster"});
    SagaRuntimeApp::RuntimeWorld world(scene);
    sound.SetWorld(&world);
    const auto monster = world.Handle("monster");
    ASSERT_TRUE(monster.IsValid());
    Ask(Mix::MicEnable);
    ASSERT_TRUE(Poll());
    Feed(.4f, 24000);
    ASSERT_EQ(1, Ask(Mix::MicKeep, 5));
    double playing = 0;
    ASSERT_TRUE(sound.Mix(Mix::MicPlay, monster, 0, {}, {1, 10}, playing));
    ASSERT_GT(playing, 0);
    EXPECT_GT(Peak(), .05f);
    ASSERT_TRUE(world.Script().SetPosition(monster, {25, 0, 0}).Succeeded());
    sound.Update(.01f);
    for (int i = 0; i < 4; ++i) Peak();
    EXPECT_LT(Peak(), .001f);
    ASSERT_TRUE(world.Script().SetPosition(monster, {0, 0, 0}).Succeeded());
    sound.Update(.01f);
    for (int i = 0; i < 4; ++i) Peak();
    EXPECT_GT(Peak(), .05f);
    sound.SetWorld(nullptr);
    EXPECT_EQ(0, Ask(Mix::MicListening));
    EXPECT_EQ(0, Ask(Mix::MicHasClip));
    EXPECT_EQ(0, Peak());
}

TEST_F(RuntimeMicrophoneTests, DeviceLossStopsCaptureAndClearsRecording)
{
    Ask(Mix::MicEnable);
    ASSERT_TRUE(Poll());
    Feed(1, 4800);
    EXPECT_EQ(100, Ask(Mix::MicLevel));
    ASSERT_EQ(1, Ask(Mix::MicKeep, 1));
    source->running = false;
    EXPECT_FALSE(Poll());
    EXPECT_EQ(1, Ask(Mix::MicUnavailable));
    EXPECT_EQ(0, Ask(Mix::MicHasClip));
    EXPECT_EQ(0, Ask(Mix::MicListening));
}
} // namespace
