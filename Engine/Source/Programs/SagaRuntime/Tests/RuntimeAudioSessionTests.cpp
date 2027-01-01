// SPDX-License-Identifier: MPL-2.0
#include "RuntimeAudioSession.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>

namespace
{
using SagaRuntimeApp::RuntimeAudioSession;
namespace fs = std::filesystem;

/// A tenth of a second of a 48 kHz mono tone, as a plain PCM wave file.
void WriteBeep(const fs::path& path)
{
    constexpr std::uint32_t frames = 4800;
    constexpr std::uint32_t rate = 48000;
    std::ofstream file(path, std::ios::binary);
    const auto u32 = [&](std::uint32_t value) { file.write(reinterpret_cast<const char*>(&value), 4); };
    const auto u16 = [&](std::uint16_t value) { file.write(reinterpret_cast<const char*>(&value), 2); };
    file.write("RIFF", 4); u32(36 + frames * 2); file.write("WAVE", 4);
    file.write("fmt ", 4); u32(16); u16(1); u16(1); u32(rate); u32(rate * 2); u16(2); u16(16);
    file.write("data", 4); u32(frames * 2);
    for (std::uint32_t index = 0; index < frames; ++index)
        u16(static_cast<std::uint16_t>(static_cast<std::int16_t>(12000.0 * std::sin(0.06 * index))));
}

/// A bank with one short clip, written like sagapack publishes it.
struct SoundBankFolder
{
    fs::path folder = fs::temp_directory_path() /
        ("saga-runtime-sound-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    SagaRuntime::Play::RuntimeAudioSetArtifact audio;

    SoundBankFolder()
    {
        fs::create_directories(folder);
        WriteBeep(folder / "beep.wav");
        std::ofstream(folder / "sounds.bank.json") << R"({"version":1,"events":{
            "beep":{"clips":["beep.wav"],"gain":0.8},
            "hum":{"clips":["beep.wav"],"loop":true},
            "tune":{"clips":["beep.wav"]},
            "hello":{"clips":["beep.wav"],"gain":0}
        }})";
        audio.artifactId = "audio.banks";
        audio.banks.push_back({"game.sounds", folder / "sounds.bank.json"});
        audio.clips.push_back(folder / "beep.wav");
        audio.events = {"beep", "hum", "tune", "hello"};
    }
    ~SoundBankFolder()
    {
        std::error_code ignored;
        fs::remove_all(folder, ignored);
    }
};

[[nodiscard]] float Loudest(std::span<const float> block)
{
    float loudest = 0.0f;
    for (const float sample : block) loudest = std::max(loudest, std::abs(sample));
    return loudest;
}

using Mix = SagaEngine::Scripting::ScriptMixOperation;

/// The session as the Audio package drives it, heard without a speaker.
struct Mixed
{
    SoundBankFolder bank;
    RuntimeAudioSession sound;
    std::array<float, 1920> block{};

    Mixed() { EXPECT_FALSE(sound.Start(bank.audio, RuntimeAudioSession::Output::Offline)); }
    double Ask(const Mix operation, const std::array<float, 8>& values = {}, const std::uint32_t play = 0,
        const std::string& event = {})
    {
        double result = -1.0;
        EXPECT_TRUE(sound.Mix(operation, {}, play, event, values, result));
        return result;
    }
    /// How loud the game is after this many frames of a 50 Hz game.
    float After(const int frames)
    {
        for (int index = 0; index < frames; ++index)
        {
            sound.Update(0.02f);
            EXPECT_TRUE(sound.RenderOffline(block));
        }
        return Loudest(block);
    }
};
} // namespace

TEST(RuntimeAudioSessionTests, PlaysAProjectEventByNameAndStopsIt)
{
    SoundBankFolder bank;
    RuntimeAudioSession sound;
    ASSERT_FALSE(sound.Start(bank.audio, RuntimeAudioSession::Output::Offline));
    ASSERT_TRUE(sound.Playing());
    EXPECT_TRUE(sound.HasEvent("beep"));
    const auto play = sound.Play("hum", {});
    ASSERT_NE(play, 0u);
    sound.Update(1.0f / 60.0f);
    std::array<float, 1920> block{};
    ASSERT_TRUE(sound.RenderOffline(block));
    EXPECT_GT(Loudest(block), 0.01f);
    EXPECT_TRUE(sound.IsPlaying(play));
    EXPECT_TRUE(sound.Stop(play));
    EXPECT_FALSE(sound.Stop(play)) << "a sound stops once";
    sound.Update(1.0f / 60.0f);
    for (int index = 0; index < 4; ++index) ASSERT_TRUE(sound.RenderOffline(block));
    EXPECT_FALSE(sound.IsPlaying(play));
    EXPECT_LT(Loudest(block), 0.001f);
}

TEST(RuntimeAudioSessionTests, AnUnknownEventPlaysNothingAndTheGameGoesOn)
{
    SoundBankFolder bank;
    RuntimeAudioSession sound;
    ASSERT_FALSE(sound.Start(bank.audio, RuntimeAudioSession::Output::Offline));
    EXPECT_EQ(sound.Play("door.opne", {}), 0u);
    EXPECT_EQ(sound.Play("door.opne", {}), 0u);
    EXPECT_FALSE(sound.IsPlaying(0));
    EXPECT_FALSE(sound.Stop(12345));
}

TEST(RuntimeAudioSessionTests, NoBanksOrNoSpeakersMeansSilence)
{
    RuntimeAudioSession none;
    EXPECT_FALSE(none.Start(std::nullopt, RuntimeAudioSession::Output::Offline));
    EXPECT_FALSE(none.Playing());
    EXPECT_EQ(none.Play("beep", {}), 0u);

    SoundBankFolder bank;
    RuntimeAudioSession headless;
    EXPECT_FALSE(headless.Start(bank.audio, RuntimeAudioSession::Output::Silent));
    EXPECT_FALSE(headless.Playing());
    EXPECT_EQ(headless.Play("beep", {}), 0u);
    headless.Update(1.0f / 60.0f);
}

TEST(RuntimeAudioSessionTests, ABrokenBankIsReported)
{
    SoundBankFolder bank;
    std::ofstream(bank.folder / "sounds.bank.json") << R"({"version":1,"events":{"beep":{"clips":[]}}})";
    RuntimeAudioSession sound;
    const auto problem = sound.Start(bank.audio, RuntimeAudioSession::Output::Offline);
    ASSERT_TRUE(problem);
    EXPECT_NE(problem->find("game.sounds"), std::string::npos);
    EXPECT_EQ(sound.Play("beep", {}), 0u);
}

TEST(RuntimeAudioSessionTests, MusicGoesRoundAndFadesOverToTheNext)
{
    Mixed game;
    const auto hum = game.Ask(Mix::PlayMusic, {0.0f}, 0, "hum");
    ASSERT_GT(hum, 0.0);
    const float alone = game.After(3);
    EXPECT_GT(alone, 0.1f);
    EXPECT_EQ(game.Ask(Mix::PlayMusic, {1.0f}, 0, "hum"), hum) << "the same music goes on";

    // "tune" is a short sound in its bank; as music it goes round too.
    const auto tune = game.Ask(Mix::PlayMusic, {0.2f}, 0, "tune");
    ASSERT_GT(tune, 0.0);
    EXPECT_NE(tune, hum);
    EXPECT_TRUE(game.sound.IsPlaying(static_cast<std::uint32_t>(hum))) << "still fading out";
    game.After(30);
    EXPECT_FALSE(game.sound.IsPlaying(static_cast<std::uint32_t>(hum)));
    EXPECT_NEAR(game.After(1), alone, alone * 0.1f);
    EXPECT_EQ(game.Ask(Mix::MusicPlaying, {}, 0, "tune"), 1.0);
    EXPECT_EQ(game.Ask(Mix::MusicPlaying, {}, 0, "hum"), 0.0);

    EXPECT_EQ(game.Ask(Mix::PlayMusic, {0.0f}, 0, "tnue"), 0.0);
    EXPECT_EQ(game.Ask(Mix::MusicPlaying), 1.0) << "a misspelled name leaves the music on";

    game.sound.SetWorld(nullptr);
    EXPECT_GT(game.After(3), 0.1f) << "music plays on in the next scene";

    EXPECT_EQ(game.Ask(Mix::PauseMusic, {1.0f}), 1.0);
    game.After(2);
    EXPECT_LT(game.After(1), 0.001f);
    EXPECT_EQ(game.Ask(Mix::MusicPlaying), 0.0);
    EXPECT_EQ(game.Ask(Mix::PauseMusic, {0.0f}), 1.0);
    EXPECT_GT(game.After(3), 0.1f);
    EXPECT_EQ(game.Ask(Mix::StopMusic, {0.1f}), 1.0);
    game.After(8);
    EXPECT_LT(game.After(1), 0.001f);
    EXPECT_EQ(game.Ask(Mix::StopMusic, {0.1f}), 0.0);
}

TEST(RuntimeAudioSessionTests, GroupVolumesMultiplyAndAreKept)
{
    Mixed game;
    (void)game.Ask(Mix::PlayMusic, {0.0f}, 0, "hum");
    const float full = game.After(3);
    (void)game.Ask(Mix::SetGroup, {1.0f, 0.5f, 0.0f});
    EXPECT_NEAR(game.After(3), full * 0.5f, full * 0.05f);
    (void)game.Ask(Mix::SetGroup, {4.0f, 0.5f, 0.0f});
    EXPECT_NEAR(game.After(3), full * 0.25f, full * 0.05f);
    (void)game.Ask(Mix::SetGroup, {0.0f, 0.0f, 0.0f});
    EXPECT_NEAR(game.After(3), full * 0.25f, full * 0.05f) << "effects are not music";
    game.sound.SetWorld(nullptr);
    EXPECT_FLOAT_EQ(static_cast<float>(game.Ask(Mix::GetGroup, {1.0f})), 0.5f);
    EXPECT_FLOAT_EQ(static_cast<float>(game.Ask(Mix::GetGroup, {4.0f})), 0.5f);
    double result = 0.0;
    EXPECT_FALSE(game.sound.Mix(Mix::SetGroup, {}, 0, "", {5.0f, 1.0f}, result));
    EXPECT_FALSE(game.sound.Mix(Mix::SetGroup, {}, 0, "", {1.0f, -1.0f}, result));

    // Without a speaker nothing plays, and a settings menu still works.
    RuntimeAudioSession silent;
    EXPECT_TRUE(silent.Mix(Mix::SetGroup, {}, 0, "", {1.0f, 0.3f}, result));
    EXPECT_TRUE(silent.Mix(Mix::GetGroup, {}, 0, "", {1.0f}, result));
    EXPECT_FLOAT_EQ(static_cast<float>(result), 0.3f);
    EXPECT_TRUE(silent.Mix(Mix::PlayMusic, {}, 0, "hum", {}, result));
    EXPECT_EQ(result, 0.0);
}

TEST(RuntimeAudioSessionTests, MusicGetsQuieterUnderSpeechAndComesBack)
{
    Mixed game;
    (void)game.Ask(Mix::PlayMusic, {0.0f}, 0, "hum");
    const float full = game.After(3);
    (void)game.Ask(Mix::Duck, {0.25f, 0.02f});
    // The speech itself is silent here, so only the music is heard.
    const auto speech = game.Ask(Mix::Play, {1.0f, 1.0f, 0.0f, 1.0f, 2.0f}, 0, "hello");
    ASSERT_GT(speech, 0.0);
    game.After(4);
    EXPECT_NEAR(game.After(1), full * 0.25f, full * 0.05f);
    // A paused speech leaves the music alone.
    EXPECT_EQ(game.Ask(Mix::Pause, {}, static_cast<std::uint32_t>(speech)), 1.0);
    game.After(4);
    EXPECT_NEAR(game.After(1), full, full * 0.05f);
    EXPECT_EQ(game.Ask(Mix::Resume, {}, static_cast<std::uint32_t>(speech)), 1.0);
    game.After(4);
    EXPECT_NEAR(game.After(1), full * 0.25f, full * 0.05f);
    EXPECT_TRUE(game.sound.Stop(static_cast<std::uint32_t>(speech)));
    game.After(4);
    EXPECT_NEAR(game.After(1), full, full * 0.05f);
}

TEST(RuntimeAudioSessionTests, OneSoundChangesWhileItPlays)
{
    Mixed game;
    const auto hum = static_cast<std::uint32_t>(
        game.Ask(Mix::Play, {0.5f, 1.0f, 0.0f, -1.0f, -1.0f}, 0, "hum"));
    ASSERT_NE(hum, 0u);
    const float half = game.After(3);
    EXPECT_EQ(game.Ask(Mix::SetVolume, {1.0f, 0.0f}, hum), 1.0);
    game.After(1);
    EXPECT_NEAR(game.After(2), half * 2.0f, half * 0.1f);
    EXPECT_EQ(game.Ask(Mix::SetPitch, {2.0f}, hum), 1.0);
    EXPECT_EQ(game.Ask(Mix::SetPitch, {0.0f}, hum), 0.0) << "a sound cannot stand still";
    (void)game.Ask(Mix::PauseAll, {1.0f});
    game.After(2);
    EXPECT_LT(game.After(1), 0.001f);
    (void)game.Ask(Mix::PauseAll, {0.0f});
    EXPECT_GT(game.After(3), half);
    EXPECT_EQ(game.Ask(Mix::FadeOut, {0.1f}, hum), 1.0);
    game.After(8);
    EXPECT_EQ(game.Ask(Mix::SetVolume, {1.0f, 0.0f}, hum), 0.0) << "it has ended";
    double result = 0.0;
    EXPECT_FALSE(game.sound.Mix(Mix::Play, {}, 0, "hum", {1, 1, 0, -1, -1, 20}, result))
        << "a distance needs an object";
}
