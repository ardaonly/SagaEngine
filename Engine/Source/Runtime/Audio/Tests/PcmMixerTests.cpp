// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Audio/AudioEngine.h"
#include "SagaEngine/Audio/PcmMixer.h"

#include <gtest/gtest.h>
#include <atomic>
#include <limits>
#include <stdexcept>
#include <thread>

namespace SagaEngine::Audio
{
namespace
{
using Stereo = std::array<float, 2>;

TEST(PcmMixerTests, StereoOneShotPreservesChannelsAndLeavesSilence)
{
    PcmMixer mixer(48000);
    auto id = mixer.Play(PcmClip::Create({0.25f, -0.5f, 1.f, -1.f}, 48000, 2));
    ASSERT_NE(id, PcmVoiceId::Invalid);
    std::array<Stereo, 3> frames{};
    mixer.Render(frames);
    EXPECT_EQ(frames[0], (Stereo{0.25f, -0.5f}));
    EXPECT_EQ(frames[1], (Stereo{1.f, -1.f}));
    EXPECT_EQ(frames[2], (Stereo{}));
    EXPECT_FALSE(mixer.Stop(id));
}

TEST(PcmMixerTests, InterpolatesAcrossLoopSeamAndBlockBoundaries)
{
    auto clip = PcmClip::Create({0.f, 1.f}, 24000, 1);
    const PcmVoiceSettings settings{.pan = -1, .loop = true};
    PcmMixer whole(48000), split(48000);
    ASSERT_NE(whole.Play(clip, settings), PcmVoiceId::Invalid);
    ASSERT_NE(split.Play(clip, settings), PcmVoiceId::Invalid);
    std::array<Stereo, 7> expected{}, actual{};
    whole.Render(expected);
    split.Render(std::span(actual).first(3));
    split.Render(std::span(actual).subspan(3));
    EXPECT_EQ(actual, expected);
    const std::array<float, 7> wave{0, 0.5f, 1, 0.5f, 0, 0.5f, 1};
    for (std::size_t i = 0; i < wave.size(); ++i)
        EXPECT_EQ(actual[i], (Stereo{wave[i], 0.f}));
}

TEST(PcmMixerTests, FractionalRateOneShotEndsOnExactOutputFrame)
{
    PcmMixer mixer(48000);
    auto clip = PcmClip::Create(std::vector<float>(44100, 0.5f), 44100, 1);
    auto id = mixer.Play(clip, {.pan=1.f});
    ASSERT_NE(id, PcmVoiceId::Invalid);
    std::vector<Stereo> frames(48001);
    mixer.Render(std::span(frames).first(257));
    mixer.Render(std::span(frames).subspan(257));
    EXPECT_EQ(frames[47999], (Stereo{0, 0.5f}));
    EXPECT_EQ(frames[48000], (Stereo{0, 0}));
    EXPECT_FALSE(mixer.Stop(id));
}

TEST(PcmMixerTests, MonoCentreHasUnitPowerAndMixClipsAfterSummation)
{
    auto one = PcmClip::Create({1.f}, 48000, 1);
    PcmMixer mixer(48000);
    ASSERT_NE(mixer.Play(one), PcmVoiceId::Invalid);
    Stereo frame{};
    mixer.Render({&frame, 1});
    EXPECT_FLOAT_EQ(frame[0], frame[1]);
    EXPECT_NEAR(frame[0]*frame[0] + frame[1]*frame[1], 1.f, 1e-6f);
    ASSERT_NE(mixer.Play(one, {.gain=2.f, .pan=1.f}), PcmVoiceId::Invalid);
    ASSERT_NE(mixer.Play(PcmClip::Create({-0.75f},48000,1), {.pan=1.f}), PcmVoiceId::Invalid);
    mixer.Render({&frame, 1});
    EXPECT_EQ(frame, (Stereo{0, 1}));
}

TEST(PcmMixerTests, FadeOutIsSampleAccurateAndDoesNotRestart)
{
    PcmMixer mixer(48000);
    auto id = mixer.Play(PcmClip::Create({1.f}, 48000, 1), {.pan=-1.f, .loop=true});
    ASSERT_TRUE(mixer.Stop(id, 4));
    std::array<Stereo, 5> frames{};
    mixer.Render(std::span(frames).first(2));
    EXPECT_TRUE(mixer.Stop(id, 4));
    mixer.Render(std::span(frames).subspan(2));
    EXPECT_EQ(frames, (std::array<Stereo, 5>{{{1,0},{0.75f,0},{0.5f,0},{0.25f,0},{0,0}}}));
    EXPECT_FALSE(mixer.Stop(id));
}

TEST(PcmMixerTests, ExhaustionStealsOldestLowestPriorityOnly)
{
    PcmMixer mixer(48000, 2);
    auto clip = PcmClip::Create({1.f}, 48000, 1);
    auto first = mixer.Play(clip);
    auto second = mixer.Play(clip);
    EXPECT_EQ(mixer.Play(clip), PcmVoiceId::Invalid);
    auto critical = mixer.Play(clip, {.priority=AudioPriority::Critical});
    ASSERT_NE(critical, PcmVoiceId::Invalid);
    EXPECT_FALSE(mixer.Stop(first));
    EXPECT_TRUE(mixer.Stop(second));
    EXPECT_TRUE(mixer.Stop(critical));
}

TEST(PcmMixerTests, RejectsInvalidFormatsAndPlaybackSettings)
{
    EXPECT_FALSE(PcmClip::Create({}, 48000, 1));
    EXPECT_FALSE(PcmClip::Create({1.f}, 0, 1));
    EXPECT_FALSE(PcmClip::Create({1.f}, 48000, 2));
    EXPECT_FALSE(PcmClip::Create({1.f}, 48000, 0));
    EXPECT_FALSE(PcmClip::Create({std::numeric_limits<float>::infinity()}, 48000, 1));
    EXPECT_THROW(PcmMixer(0), std::invalid_argument);
    auto clip = PcmClip::Create({1.f}, 48000, 1);
    PcmMixer mixer(48000);
    EXPECT_EQ(mixer.Play(nullptr), PcmVoiceId::Invalid);
    EXPECT_EQ(mixer.Play(clip, {.pan=2.f}), PcmVoiceId::Invalid);
    EXPECT_EQ(mixer.Play(clip, {.gain=-1.f}), PcmVoiceId::Invalid);
    EXPECT_EQ(PcmMixer(48000, 0).Play(clip), PcmVoiceId::Invalid);
}

TEST(AudioQueueTests, OverflowKeepsUrgentEventsAndSurvivorOrder)
{
    AudioQueue queue;
    queue.Reset(3);
    AudioEventBatch batch;
    batch.Push({.eventName="first", .priority=AudioPriority::Low});
    batch.Push({.eventName="second", .priority=AudioPriority::Normal});
    batch.Push({.eventName="third", .priority=AudioPriority::Low});
    queue.PushBatch(batch);
    queue.Push({.eventName="fourth", .priority=AudioPriority::Low});
    queue.Push({.eventName="critical", .priority=AudioPriority::Critical});
    std::vector<AudioEvent> drained;
    EXPECT_EQ(queue.Drain(drained), 3u);
    EXPECT_EQ(queue.DroppedEvents(), 2u);
    ASSERT_EQ(drained.size(), 3u);
    EXPECT_EQ(drained[0].eventName, "first");
    EXPECT_EQ(drained[1].eventName, "second");
    EXPECT_EQ(drained[2].eventName, "critical");
}

TEST(AudioQueueTests, ConcurrentDrainAccountsForEverySubmission)
{
    AudioQueue queue;
    queue.Reset(32);
    constexpr unsigned total = 16000;
    std::atomic<bool> done = false;
    std::thread producer([&] {
        for (unsigned i = 0; i < total; ++i) queue.Push({});
        done = true;
    });
    std::size_t consumed = 0;
    std::vector<AudioEvent> events;
    while (!done)
    {
        EXPECT_LE(queue.ApproxSize(), 32u);
        consumed += queue.Drain(events);
        events.clear();
    }
    producer.join();
    consumed += queue.Drain(events);
    EXPECT_EQ(consumed + queue.DroppedEvents(), total);
}

TEST(AudioQueueTests, EngineHonorsZeroCapacityAndResetsOverflowOnRestart)
{
    AudioEngine engine;
    AudioEngineConfig cfg;
    cfg.useNullBackend = true;
    cfg.queueCapacity = 0;
    ASSERT_TRUE(engine.Initialize(cfg));
    GameplayAudioIntent intent;
    intent.type = "Footstep";
    intent.sourceObject = static_cast<AudioObjectId>(1);
    engine.PostIntent(intent);
    engine.Update(0.016f);
    EXPECT_EQ(engine.QueueDepth(), 0u);
    EXPECT_EQ(engine.DroppedQueueEvents(), 1u);
    engine.Shutdown();
    cfg.queueCapacity = 1;
    ASSERT_TRUE(engine.Initialize(cfg));
    engine.PostIntent(intent);
    engine.Update(0.016f);
    EXPECT_EQ(engine.QueueDepth(), 1u);
    EXPECT_EQ(engine.DroppedQueueEvents(), 0u);
}

} // namespace
} // namespace SagaEngine::Audio
