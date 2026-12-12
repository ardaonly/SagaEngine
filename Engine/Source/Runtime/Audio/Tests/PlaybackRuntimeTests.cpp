// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Audio/AudioEngine.h>
#include <gtest/gtest.h>
#include <miniaudio.h>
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
} // namespace
