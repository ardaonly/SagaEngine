// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Audio/AudioEngine.h>
#include <SagaEngine/Audio/AudioCrowd.h>
#include <gtest/gtest.h>
#include <miniaudio.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>

namespace
{
using namespace SagaEngine::Audio;
namespace fs = std::filesystem;

struct PlaybackRuntime : testing::Test
{
    fs::path folder = fs::temp_directory_path() / ("saga-play-" + std::to_string(std::random_device{}()));
    AudioEngine engine;
    AudioEngineConfig config;
    std::array<float, 960> block{};
    std::string path;
    void SetUp() override
    {
        ASSERT_TRUE(fs::create_directory(folder));
        auto name = (folder / "bank.json").u8string();
        path.assign(name.begin(), name.end());
        config.offlineOutput = true;
        config.playback.physicalVoices = 2;
        config.playback.residentBytes = 4800 * sizeof(float);
        auto enc = ma_encoder_config_init(ma_encoding_format_wav, ma_format_s16, 1, 48000);
        ma_encoder writer{};
        const auto wave = folder / "test.wav";
#ifdef _WIN32
        ASSERT_EQ(MA_SUCCESS, ma_encoder_init_file_w(wave.c_str(), &enc, &writer));
#else
        ASSERT_EQ(MA_SUCCESS, ma_encoder_init_file(wave.c_str(), &enc, &writer));
#endif
        std::array<ma_int16, 4800> data{};
        std::fill_n(data.begin(), 2400, ma_int16(26000));
        std::fill(data.begin() + 2400, data.end(), ma_int16(-26000));
        ma_uint64 count{};
        ASSERT_EQ(MA_SUCCESS, ma_encoder_write_pcm_frames(&writer, data.data(), data.size(), &count));
        ma_encoder_uninit(&writer);
        std::ofstream(folder / "bank.json") << R"({"version":1,"events":{
            "loop":{"clips":["test.wav"],"loop":true,"spatial":true},
            "hit":{"clips":["test.wav"],"priority":3,"gain":4},
            "music":{"clips":["test.wav"],"bus":"music","loop":true,"stream":true,"prime":true}
        }})";
    }
    void TearDown() override
    {
        engine.Shutdown();
        if (path.empty()) return;
        fs::remove(folder / "bank.json");
        fs::remove(folder / "test.wav");
        fs::remove(folder);
    }
    BankStatus Wait()
    {
        for (int i = 0; i < 3000 && engine.PollBank() == BankStatus::Loading; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return engine.PollBank();
    }
};

TEST_F(PlaybackRuntime, ProtectsMusicInBothOrdersAndRestoresLoopPhase)
{
    for (bool musicFirst : {true, false})
    {
        ASSERT_TRUE(engine.Initialize(config));
        ASSERT_TRUE(engine.LoadBank(path.c_str())) << engine.LastPlaybackError();
        auto music = musicFirst ? engine.Play("music") : AudioPlayId::kInvalid;
        auto loop = engine.Play("loop");
        if (!musicFirst) music = engine.Play("music");
        ASSERT_TRUE(engine.RenderOffline(block));
        const auto hit = engine.Play("hit");
        EXPECT_EQ(PlaybackState::Virtual, engine.State(loop));
        ASSERT_TRUE(engine.IsPlaying(music));
        for (int i = 0; i < 5; ++i) ASSERT_TRUE(engine.RenderOffline(block));
        engine.Stop(hit);
        engine.Stop(music);
        ASSERT_TRUE(engine.RenderOffline(block));
        EXPECT_TRUE(engine.IsPlaying(loop));
        EXPECT_LT(block.back(), -0.05f);
        EXPECT_EQ(1u, engine.Stats().promotions);
        engine.Shutdown();
    }
}

TEST_F(PlaybackRuntime, DelayedStartSurvivesDispatchAndPauseAndLimitsPeaks)
{
    ASSERT_TRUE(engine.Initialize(config));
    ASSERT_TRUE(engine.LoadBank(path.c_str()));
    auto id = engine.PlayAt("hit", 960);
    engine.DispatchToBackend();
    EXPECT_EQ(PlaybackState::Scheduled, engine.State(id));
    ASSERT_TRUE(engine.RenderOffline(block));
    EXPECT_EQ(0.f, block.back());
    ASSERT_TRUE(engine.RenderOffline(block));
    ASSERT_TRUE(engine.RenderOffline(block));
    EXPECT_GT(engine.Stats().overRangeSamples, 0u);
    EXPECT_GT(engine.Stats().gainReductionDb, 0.f);
    EXPECT_GT(engine.Stats().rmsLeft, 0.1f);
    for (float v : block) EXPECT_LE(std::abs(v), config.playback.limiterCeiling);
    ASSERT_TRUE(engine.Pause(id));
    ASSERT_TRUE(engine.RenderOffline(block));
    EXPECT_EQ(PlaybackState::Paused, engine.State(id));
    ASSERT_TRUE(engine.Resume(id));
    ASSERT_TRUE(engine.FadeOut(id, 5));
    EXPECT_EQ(PlaybackState::FadingOut, engine.State(id));
    ASSERT_TRUE(engine.RenderOffline(block));
    EXPECT_EQ(PlaybackState::Finished, engine.State(id));
}

TEST_F(PlaybackRuntime, AtomicBankPublicationAndBoundedResidency)
{
    ASSERT_TRUE(engine.Initialize(config));
    ASSERT_TRUE(engine.LoadBankAsync(path.c_str()));
    ASSERT_EQ(BankStatus::Ready, Wait()) << engine.LastPlaybackError();
    EXPECT_EQ(config.playback.residentBytes, engine.Stats().residentBytes);
    EXPECT_EQ(1u, engine.Stats().streams);
    const auto loop = engine.Play("loop");
    ASSERT_TRUE(engine.LoadBankAsync(path.c_str()));
    EXPECT_EQ(BankStatus::Failed, Wait()); // no room for two generations
    EXPECT_TRUE(engine.IsPlaying(loop));
    std::ofstream(folder / "bank.json") << "{";
    ASSERT_TRUE(engine.LoadBankAsync(path.c_str()));
    EXPECT_EQ(BankStatus::Failed, Wait());
    EXPECT_NE(AudioPlayId::kInvalid, engine.Play("music"));
    engine.UnloadBank(path.c_str());
    EXPECT_EQ(0u, engine.Stats().residentBytes);
    EXPECT_EQ(0u, engine.Stats().streams);
}

TEST_F(PlaybackRuntime, UnloadCancelsPendingPublication)
{
    ASSERT_TRUE(engine.Initialize(config));
    ASSERT_TRUE(engine.LoadBankAsync(path.c_str()));
    engine.UnloadBank(path.c_str());
    EXPECT_EQ(BankStatus::Cancelled, Wait());
    EXPECT_EQ(AudioPlayId::kInvalid, engine.Play("music"));
    ASSERT_TRUE(engine.LoadBankAsync(path.c_str()));
    engine.Shutdown();
    ASSERT_TRUE(engine.Initialize(config));
    EXPECT_EQ(BankStatus::Idle, engine.PollBank());
}
TEST_F(PlaybackRuntime, MovingListenerReordersVoicesWithoutRestartingMusic)
{
    ASSERT_TRUE(engine.Initialize(config));
    ASSERT_TRUE(engine.LoadBank(path.c_str()));
    const auto music = engine.Play("music");
    const auto a = static_cast<AudioObjectId>(1);
    const auto b = static_cast<AudioObjectId>(2);
    AudioTransform far;
    far.position.x = 20;
    engine.SetObjectTransform(a, {});
    engine.SetObjectTransform(b, far);
    const auto left = engine.Play("loop", a);
    const auto right = engine.Play("loop", b);
    EXPECT_EQ(PlaybackState::Virtual, engine.State(right));
    ListenerContext listener;
    listener.listenerTransform = far;
    engine.SetListenerContext(listener);
    engine.DispatchToBackend();
    EXPECT_EQ(PlaybackState::Virtual, engine.State(left));
    EXPECT_TRUE(engine.IsPlaying(right));
    EXPECT_TRUE(engine.IsPlaying(music));
    engine.SetGlobalRTPC("EffectsVolume", 0);
    engine.DispatchToBackend();
    EXPECT_EQ(2u, engine.Stats().virtualized);
    EXPECT_EQ(1u, engine.Stats().physical);
}

TEST_F(PlaybackRuntime, OptionsAndLiveChangesAreHeard)
{
    config.playback.physicalVoices = 4;
    ASSERT_TRUE(engine.Initialize(config));
    ASSERT_TRUE(engine.LoadBank(path.c_str())) << engine.LastPlaybackError();
    const auto heard = [&](int blocks = 1) {
        for (int i = 0; i < blocks; ++i) EXPECT_TRUE(engine.RenderOffline(block));
        return std::abs(block.back());
    };
    PlaybackOptions quiet;
    quiet.gain = 0.5f;
    quiet.fadeInMs = 20;
    const auto music = engine.Play("music", AudioObjectId::kInvalid, quiet);
    ASSERT_NE(AudioPlayId::kInvalid, music);
    const float full = 26000.f / 32768.f;
    EXPECT_NEAR(heard(), full * 0.25f, 0.02f);
    EXPECT_NEAR(heard(2), full * 0.5f, 0.01f);
    ASSERT_TRUE(engine.SetGain(music, 0.2f, 20));
    EXPECT_NEAR(heard(), full * 0.35f, 0.02f);
    EXPECT_NEAR(heard(2), full * 0.2f, 0.01f);
    ASSERT_TRUE(engine.FadeBus(AudioBus::Music, 0.5f, 0));
    EXPECT_NEAR(heard(2), full * 0.1f, 0.01f);
    ASSERT_TRUE(engine.FadeBus(AudioBus::Effects, 0.f, 0));
    EXPECT_NEAR(heard(2), full * 0.1f, 0.01f);
    ASSERT_TRUE(engine.SetPitch(music, 2.f));
    VoiceInfo info;
    ASSERT_TRUE(engine.GetVoiceInfo(music, info));
    EXPECT_FLOAT_EQ(info.pitch, 2.f);
    EXPECT_FALSE(engine.SetPitch(music, 0.f));
    EXPECT_FALSE(engine.SetGain(music, -1.f));
    quiet.pitch = 0;
    EXPECT_EQ(AudioPlayId::kInvalid, engine.Play("music", AudioObjectId::kInvalid, quiet));
    engine.Stop(music);
    EXPECT_FALSE(engine.SetGain(music, 1.f));
}

TEST_F(PlaybackRuntime, ARangeMakesAnySoundComeFromItsObjectAndEnd)
{
    config.playback.physicalVoices = 4;
    ASSERT_TRUE(engine.Initialize(config));
    ASSERT_TRUE(engine.LoadBank(path.c_str()));
    engine.SetListenerContext({});
    const auto owner = AudioObjectId(7);
    engine.RegisterObject(owner);
    const auto loudAt = [&](float meters) {
        AudioTransform place;
        place.position = {0, 0, -meters};
        engine.SetObjectTransform(owner, place);
        PlaybackOptions options;
        options.range = 20;
        options.gain = 0.2f;
        options.loop = true;
        const auto play = engine.Play("hit", owner, options);
        EXPECT_NE(AudioPlayId::kInvalid, play) << engine.LastPlaybackError();
        for (int i = 0; i < 4; ++i)
        {
            engine.DispatchToBackend();
            EXPECT_TRUE(engine.RenderOffline(block));
        }
        float loudest = 0;
        for (const float v : block) loudest = std::max(loudest, std::abs(v));
        engine.Stop(play);
        EXPECT_TRUE(engine.RenderOffline(block));
        return loudest;
    };
    const float near = loudAt(0.5f), middle = loudAt(10.5f), far = loudAt(21);
    EXPECT_GT(near, 0.2f);
    EXPECT_NEAR(middle / near, 0.5f, 0.05f);
    EXPECT_LT(far, 0.001f);
}

TEST_F(PlaybackRuntime, PauseAllKeepsWhatTheGamePausedItself)
{
    config.playback.physicalVoices = 4;
    ASSERT_TRUE(engine.Initialize(config));
    ASSERT_TRUE(engine.LoadBank(path.c_str()));
    PlaybackOptions menu;
    menu.bus = AudioBus::UI;
    menu.loop = true;
    const auto music = engine.Play("music"), own = engine.Play("loop"), click = engine.Play("hit",
        AudioObjectId::kInvalid, menu);
    ASSERT_TRUE(engine.RenderOffline(block));
    ASSERT_TRUE(engine.Pause(own));
    engine.PauseAll();
    EXPECT_EQ(PlaybackState::Paused, engine.State(music));
    EXPECT_TRUE(engine.IsPlaying(click)) << "menu sounds go on";
    engine.ResumeAll();
    EXPECT_TRUE(engine.IsPlaying(music));
    EXPECT_EQ(PlaybackState::Paused, engine.State(own));
    engine.PauseAll();
    ASSERT_TRUE(engine.Pause(music));
    engine.ResumeAll();
    EXPECT_EQ(PlaybackState::Paused, engine.State(music)) << "paused on its own meanwhile";
}

TEST(AudioWindow, AdmissionDoesNotResetWithEveryFrame)
{
    for (int steps : {1, 2, 4})
    {
        AudioFilterConfig cfg;
        cfg.categoryWindowMs = 50;
        AudioFilter filter(cfg);
        unsigned total = 0;
        for (int i = 0; i < steps; ++i)
        {
            filter.Tick(33.f / steps);
            AudioEventBatch batch;
            batch.events.resize(24 / steps);
            total += filter.Filter(batch).passedOut;
        }
        EXPECT_EQ(8u, total);
        filter.Tick(51);
        AudioEventBatch batch;
        batch.events.resize(8);
        EXPECT_EQ(8u, filter.Filter(batch).passedOut);
    }
}
TEST_F(PlaybackRuntime, SurfacePoolsAreIndependentAndRejectUnknownSurfacesWithoutDefault)
{
    std::ofstream(folder / "bank.json") << R"({"version":2,"events":{
        "step":{"clips":["test.wav","test.wav","test.wav","test.wav"],"selector":"Surface",
        "choices":{"Stone":[0,1,2],"Wood":3,"Default":3},"selection":"random","weights":[2,1,3,1],
        "noRepeat":2,"pitchSemitones":[-1,1],"gainDbRange":[-5,0]},
        "strict":{"clips":["test.wav"],"selector":"Surface","choices":{"Stone":0}}
    }})";
    ASSERT_TRUE(engine.Initialize(config));
    ASSERT_TRUE(engine.LoadBank(path.c_str())) << engine.LastPlaybackError();
    const auto a = AudioObjectId(1), b = AudioObjectId(2);
    engine.SetSwitch(a, "Surface", "Unknown");
    EXPECT_EQ(engine.Play("strict", a), AudioPlayId::kInvalid);
    auto play = [&](AudioObjectId owner) {
        const auto id = engine.Play("step", owner);
        VoiceInfo info;
        EXPECT_TRUE(engine.GetVoiceInfo(id, info));
        engine.Stop(id);
        return info;
    };
    EXPECT_EQ(play(a).clipIndex, 3u);
    engine.SetSwitch(a, "Surface", "Stone");
    engine.SetSwitch(b, "Surface", "Stone");
    auto first = play(a);
    auto second = play(a);
    EXPECT_NE(first.clipIndex, second.clipIndex);
    for (int i = 0; i < 12; ++i) (void)play(b);
    engine.SetSwitch(a, "Surface", "Wood");
    EXPECT_EQ(play(a).clipIndex, 3u);
    engine.SetSwitch(a, "Surface", "Stone");
    const auto third = play(a);
    EXPECT_EQ(first.clipIndex + second.clipIndex + third.clipIndex, 3u);
    EXPECT_GE(third.pitch, 0.943f);
    EXPECT_LE(third.pitch, 1.06f);
    EXPECT_LE(third.gain, 1.f);
    engine.UnregisterObject(a);
    engine.SetSwitch(a, "Surface", "Stone");
    const auto replay = play(a);
    EXPECT_EQ(first.clipIndex, replay.clipIndex);
    EXPECT_EQ(first.pitch, replay.pitch);
    EXPECT_EQ(first.gain, replay.gain);
}

TEST_F(PlaybackRuntime, LiveCurveOverrideAndVirtualRateAffectRenderedPCM)
{
    std::ofstream(folder / "bank.json") << R"({"version":2,"events":{
        "tone":{"clips":["test.wav"],"loop":true,"parameters":{
            "Speed":{"points":[[0,-20,0],[1,0,12]]}}},
        "hit":{"clips":["test.wav"],"priority":3}
    }})";
    config.playback.physicalVoices = 1;
    ASSERT_TRUE(engine.Initialize(config));
    ASSERT_TRUE(engine.LoadBank(path.c_str())) << engine.LastPlaybackError();
    const auto owner = AudioObjectId(11);
    const auto tone = engine.Play("tone", owner);
    VoiceInfo info;
    ASSERT_TRUE(engine.RenderOffline(block));
    EXPECT_LT(std::abs(block.back()), 0.1f);
    engine.SetGlobalRTPC("Speed", 0.5f);
    ASSERT_TRUE(engine.GetVoiceInfo(tone, info));
    EXPECT_NEAR(info.gain, 0.31623f, 0.0001f);
    EXPECT_NEAR(info.pitch, 1.41421f, 0.0001f);
    engine.SetObjectRTPC(owner, "Speed", 2.f);
    engine.SetGlobalRTPC("Speed", 0);
    ASSERT_TRUE(engine.GetVoiceInfo(tone, info));
    EXPECT_FLOAT_EQ(info.pitch, 2.f);
    const auto hit = engine.Play("hit");
    ASSERT_EQ(engine.State(tone), PlaybackState::Virtual);
    for (int i = 0; i < 2; ++i) ASSERT_TRUE(engine.RenderOffline(block));
    engine.ClearObjectRTPC(owner, "Speed");
    ASSERT_TRUE(engine.GetVoiceInfo(tone, info));
    EXPECT_FLOAT_EQ(info.pitch, 1.f);
    ASSERT_TRUE(engine.RenderOffline(block));
    engine.Stop(hit);
    ASSERT_TRUE(engine.RenderOffline(block));
    EXPECT_LT(block.back(), -0.02f);
    engine.SetGlobalRTPC("Speed", 1.f);
    ASSERT_TRUE(engine.RenderOffline(block));
    EXPECT_GT(std::abs(block.back()), 0.25f);
}

TEST_F(PlaybackRuntime, RejectedPlaysDoNotAdvanceAndBadCurvesDoNotReplaceBank)
{
    std::ofstream(folder / "bank.json") << R"({"version":2,"events":{
        "seq":{"clips":["test.wav","test.wav"]}}})";
    config.playback.physicalVoices = 1;
    ASSERT_TRUE(engine.Initialize(config));
    ASSERT_TRUE(engine.LoadBank(path.c_str()));
    const auto id = engine.Play("seq");
    EXPECT_EQ(engine.Play("seq"), AudioPlayId::kInvalid);
    engine.Stop(id);

    std::ofstream(folder / "bank.json") << R"({"version":2,"events":{
        "bad":{"stream":true,"clips":["test.wav"],"parameters":{"X":{"points":[[1,0,0],[1,1,0]]}}}
    }})";
    EXPECT_FALSE(engine.LoadBank(path.c_str()));
    EXPECT_NE(engine.LastPlaybackError().find("increase"), std::string::npos);
    VoiceInfo info;
    ASSERT_TRUE(engine.GetVoiceInfo(engine.Play("seq"), info));
    EXPECT_EQ(info.clipIndex, 1u);
}
TEST_F(PlaybackRuntime, CrowdKeepsLoopsStableAndAccountsForOverflow)
{
    ASSERT_TRUE(engine.Initialize(config));
    ASSERT_TRUE(engine.LoadBank(path.c_str()));
    const auto music = engine.Play("music");
    CrowdConfig settings{"loop", "loop", "loop"};
    settings.individuals = settings.groups = settings.ambience = 1;
    AudioCrowd crowd(engine, settings);
    std::array<CrowdSource, 8> sources{{
        {1,{2,0,0}}, {2,{3,0,0}}, {3,{7,0,0},0.5f},
        {4,{44,0,0}}, {5,{48,0,0}}, {8,{-66,0,0}}, {6,{90,0,0}}, {7,{},0}
    }};
    ASSERT_TRUE(crowd.Update(sources, 0.016f));
    const auto voices = crowd.Voices();
    ASSERT_EQ(voices.size(), 3u);
    EXPECT_EQ(voices[0].tier, CrowdTier::Individual);
    EXPECT_EQ(voices[1].sources, 2u);
    EXPECT_NEAR(voices[1].position.x, 3.8f, 1.e-5f);
    EXPECT_EQ(voices[2].sources, 3u);
    EXPECT_NEAR(voices[2].position.x, 46.f, 1.e-5f);
    EXPECT_GT(voices[2].gain, 1.42f);
    EXPECT_EQ(crowd.Stats().represented, 6u);
    EXPECT_EQ(crowd.Stats().outside, 1u);
    EXPECT_EQ(crowd.Stats().inactive, 1u);
    EXPECT_EQ(engine.Stats().virtualized, 2u);
    const auto first = voices[0].play;
    std::reverse(sources.begin(), sources.end());
    ASSERT_TRUE(crowd.Update(sources, 0.016f));
    EXPECT_EQ(crowd.Stats().started, 0u);
    EXPECT_EQ(crowd.Voices()[0].play, first);
    sources[1].id = sources[2].id;
    EXPECT_FALSE(crowd.Update(sources, 0.016f));
    EXPECT_EQ(crowd.Voices()[0].play, first);
    ASSERT_TRUE(engine.RenderOffline(block));
    crowd.Stop();
    EXPECT_TRUE(engine.IsPlaying(music));
    EXPECT_EQ(engine.Stats().physical, 1u);
    EXPECT_EQ(engine.Stats().virtualized, 0u);
}

TEST_F(PlaybackRuntime, CrowdHysteresisAndReleaseRespectHardLimit)
{
    ASSERT_TRUE(engine.Initialize(config));
    ASSERT_TRUE(engine.LoadBank(path.c_str()));
    CrowdConfig settings{"loop", "loop", "loop"};
    settings.individuals = 1;
    settings.groups = settings.ambience = 0;
    AudioCrowd crowd(engine, settings);
    std::array<CrowdSource, 1> source{{{1,{7.9f,0,0}}}};
    ASSERT_TRUE(crowd.Update(source, 0.01f));
    ASSERT_EQ(crowd.Voices().size(), 1u);
    const auto id = crowd.Voices().front().play;
    for (float x : {8.1f, 7.95f, 8.9f})
    {
        source[0].position.x = x;
        ASSERT_TRUE(crowd.Update(source, 0.01f));
        ASSERT_EQ(crowd.Voices().size(), 1u);
        EXPECT_EQ(crowd.Voices().front().play, id);
        ASSERT_TRUE(engine.RenderOffline(block));
    }
    source[0].position.x = 9.1f;
    ASSERT_TRUE(crowd.Update(source, 0.01f));
    EXPECT_EQ(crowd.Stats().releasing, 1u);
    source[0].position.x = 6;
    ASSERT_TRUE(crowd.Update(source, 0.01f));
    EXPECT_TRUE(crowd.Voices().empty());
    EXPECT_EQ(crowd.Stats().omitted, 1u);
    ASSERT_TRUE(engine.RenderOffline(block));
    ASSERT_TRUE(engine.RenderOffline(block));
    ASSERT_TRUE(crowd.Update(source, 0.01f));
    ASSERT_EQ(crowd.Voices().size(), 1u);
    EXPECT_NE(crowd.Voices().front().play, id);
    ASSERT_TRUE(crowd.Update({}, 0.01f));
    EXPECT_TRUE(crowd.Voices().empty());
}

TEST_F(PlaybackRuntime, ShapedVoiceCrossesStereoFieldAndSurvivesReposition)
{
    ASSERT_TRUE(engine.Initialize(config));
    ASSERT_TRUE(engine.LoadBank(path.c_str()));
    constexpr AudioObjectId owner{80};
    ASSERT_TRUE(engine.SetEmitterShape(owner, SagaEngine::Math::Capsule3{{{0,0,-50},{0,0,50}}, 1}));
    auto voice = engine.Play("loop", owner);
    ASSERT_NE(voice, AudioPlayId::kInvalid);
    ListenerContext ctx;
    for (float x : {-3.f, 0.f, 3.f})
    {
        ctx.listenerTransform.position = {x,0,30};
        engine.SetListenerContext(ctx);
        const auto sample = engine.GetEmitterSample(owner);
        ASSERT_TRUE(sample);
        EXPECT_NEAR(sample->distance, x == 0 ? 0.f : 2.f, 1.e-4f);
        for (int i = 0; i < 3; ++i) ASSERT_TRUE(engine.RenderOffline(block));
        const auto stats = engine.Stats();
        EXPECT_EQ(1u, stats.physical);
        EXPECT_TRUE(engine.IsPlaying(voice));
        if (x < 0) EXPECT_GT(stats.rmsRight, stats.rmsLeft);
        if (x > 0) EXPECT_GT(stats.rmsLeft, stats.rmsRight);
        if (x == 0)
        {
            EXPECT_NEAR(stats.rmsRight, stats.rmsLeft, 0.001f);
            EXPECT_GT(stats.rmsRight, 0.1f);
        }
    }
    AudioTransform moved;
    moved.position = {20,0,0};
    engine.SetObjectTransform(owner, moved);
    EXPECT_FALSE(engine.SetEmitterShape(owner, AudioSpline{}));
    const auto after = engine.GetEmitterSample(owner);
    ASSERT_TRUE(after);
    EXPECT_NEAR(after->distance, 16, 1.e-4f);
    ASSERT_TRUE(engine.ClearEmitterShape(owner));
    EXPECT_FALSE(engine.GetEmitterSample(owner));
    EXPECT_TRUE(engine.IsPlaying(voice));
    engine.UnregisterObject(owner);
    EXPECT_FALSE(engine.IsPlaying(voice));
}

TEST_F(PlaybackRuntime, ShapePositionDrivesCullingAndVirtualVoiceSelection)
{
    using namespace SagaEngine::Math;
    config.playback.physicalVoices = 1;
    ASSERT_TRUE(engine.Initialize(config));
    ASSERT_TRUE(engine.LoadBank(path.c_str()));
    const auto owner = AudioObjectId(23);
    AudioTransform pose;
    pose.position.x = 200;
    ASSERT_TRUE(engine.SetEmitterShape(owner, Aabb3{{-199,-1,-1},{1,1,1}}, pose));
    GameplayAudioIntent foot;
    foot.type = "Footstep";
    foot.sourceTransform = pose;
    foot.sourceObject = owner;
    engine.PostIntent(foot);
    engine.Update(0.01f);
    EXPECT_EQ(1u, engine.QueueDepth());
    ListenerContext listener;
    listener.listenerTransform.position.x = -50;
    engine.SetListenerContext(listener);
    engine.DispatchToBackend();
    const auto near = engine.Play("loop", AudioObjectId(24));
    const auto shaped = engine.Play("loop", owner);
    EXPECT_EQ(engine.State(shaped), PlaybackState::Virtual);
    listener.listenerTransform.position.x = 100;
    engine.SetListenerContext(listener);
    engine.DispatchToBackend();
    EXPECT_TRUE(engine.IsPlaying(shaped));
    EXPECT_EQ(engine.State(near), PlaybackState::Virtual);
    engine.Shutdown();
    EXPECT_FALSE(engine.GetEmitterSample(owner));
}

TEST_F(PlaybackRuntime, ShapeDistanceUpdatesTheActiveCurveEvenIfTheClosestPointIsStationary)
{
    std::ofstream(folder / "bank.json") << R"({"version":2,"events":{
        "bed":{"clips":["test.wav"],"loop":true,"spatial":true,
               "parameters":{"Distance":{"points":[[0,0,0],[10,-20,0]]}}}
    }})";
    ASSERT_TRUE(engine.Initialize(config));
    ASSERT_TRUE(engine.LoadBank(path.c_str()));
    const auto id = AudioObjectId(124);
    ASSERT_TRUE(engine.SetEmitterShape(id, SagaEngine::Math::Sphere3{{},1}));
    const auto bed = engine.Play("bed", id);
    ListenerContext ctx;
    VoiceInfo info;
    for (float gap : {5.f, 10.f, 0.f})
    {
        ctx.listenerTransform.position.x = 1 + gap;
        engine.SetListenerContext(ctx);
        ASSERT_TRUE(engine.GetVoiceInfo(bed, info));
        EXPECT_NEAR(info.gain, std::pow(10.f, -gap / 10), 1.e-5f);
    }
    engine.UnregisterObject(id);
    EXPECT_FALSE(engine.GetEmitterSample(id));
}

} // namespace
