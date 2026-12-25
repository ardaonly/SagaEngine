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
            "hum":{"clips":["beep.wav"],"loop":true}
        }})";
        audio.artifactId = "audio.banks";
        audio.banks.push_back({"game.sounds", folder / "sounds.bank.json"});
        audio.clips.push_back(folder / "beep.wav");
        audio.events = {"beep", "hum"};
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
