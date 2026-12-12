// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <SagaEngine/Audio/AudioEngine.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>
#include <stdexcept>

namespace SagaSandbox::AudioLab
{
namespace fs = std::filesystem;

inline std::string Utf8(const fs::path& path)
{
    auto bytes = path.u8string();
    return {bytes.begin(), bytes.end()};
}

// Self-contained fixtures and offline captures use the same 48 kHz PCM16 writer.
template<class Fill>
void Wave(const fs::path& path, unsigned frames, unsigned channels, Fill fill)
{
    if (fs::exists(path)) throw std::runtime_error("Choose a new WAV filename");
    std::ofstream file;
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file.open(path, std::ios::binary);
    auto put = [&](unsigned value, int bytes) {
        for (int i = 0; i < bytes; ++i) file.put(char((value >> (8 * i)) & 255));
    };
    const auto bytes = frames * channels * 2;
    file.write("RIFF", 4); put(36 + bytes, 4);
    file.write("WAVEfmt ", 8); put(16, 4); put(1, 2); put(channels, 2);
    put(48000, 4); put(96000 * channels, 4); put(2 * channels, 2); put(16, 2);
    file.write("data", 4); put(bytes, 4);
    std::array<float, 1024> samples{};
    std::array<char, 2048> encoded{};
    for (unsigned first = 0; first < frames;)
    {
        const auto n = std::min(512u, frames - first);
        fill(first, std::span(samples).first(n * channels));
        for (unsigned i = 0; i < n * channels; ++i)
        {
            const int sample = int(std::clamp(samples[i], -1.f, 1.f) * 32767.f);
            encoded[2*i] = char(sample & 255);
            encoded[2*i+1] = char((unsigned(sample) >> 8) & 255);
        }
        file.write(encoded.data(), n * channels * 2);
        first += n;
    }
    file.close();
}

class DemoBank
{
    fs::path root;
    static constexpr std::array names{"pad.wav", "bell.wav", "step.wav", "wood.wav", "air.wav", "lab.json"};
public:
    void Clear() noexcept
    {
        if (root.empty()) return;
        std::error_code ec;
        for (const char* file : names) fs::remove(root / file, ec);
        fs::remove(root, ec);
        root.clear();
    }
    ~DemoBank() { Clear(); }

    std::string Create()
    {
        auto dir = fs::temp_directory_path() / ("SagaAudio-" + std::to_string(std::random_device{}()));
        if (!fs::create_directory(dir)) throw std::runtime_error("Cannot create audio workspace");
        root = dir;
        for (unsigned k = 0; k < 5; ++k)
        {
            const unsigned length = k == 0 ? 384000u : k == 4 ? 96000u : 24000u;
            Wave(root / names[k], length, 1, [&](unsigned first, std::span<float> pcm) {
                constexpr float tau = 6.283185307f;
                for (float& sample : pcm)
                {
                    const float time = float(first++) / 48000.f;
                    if (k == 0)
                    {
                        constexpr float notes[]{110, 164.81f, 220, 277.18f, 146.83f, 220, 293.66f, 329.63f,
                                                123.47f, 185, 246.94f, 293.66f, 82.41f, 164.81f, 246.94f, 329.63f};
                        const float beat = std::fmod(time, 0.5f);
                        const float note = notes[std::min(15, int(time * 2))];
                        const float env = std::min(1.f, beat * 80) * std::exp(-6 * beat)
                            * std::min(1.f, (0.5f - beat) * 50);
                        sample = 0.18f * env * (std::sin(tau * note * beat) + 0.25f * std::sin(tau * note * 2 * beat))
                               + 0.055f * std::sin(tau * 55 * time) * std::sin(tau * 0.5f * time);
                    }
                    else if (k == 4)
                        sample = 0.16f * std::sin(tau * 165 * time + 0.4f * std::sin(tau * 2 * time));
                    else
                    {
                        const float freq = k == 1 ? 659.25f : k == 2 ? 92.f : 205.f;
                        sample = (0.5f * std::sin(tau * freq * time) + 0.24f * std::sin(tau * freq * 2.01f * time))
                            * std::min(1.f, time * 600) * std::exp(-(k == 1 ? 12.f : 35.f) * time);
                    }
                }
            });
        }
        std::ofstream bank;
        bank.exceptions(std::ios::failbit | std::ios::badbit);
        bank.open(root / "lab.json");
        bank << R"({"version":1,"events":{
            "Lab_Music":{"clips":["pad.wav"],"bus":"music","stream":true,"prime":true,"loop":true},
            "Lab_Bell":{"clips":["bell.wav"],"bus":"ui","priority":2},
            "Lab_Air":{"clips":["air.wav"],"spatial":true,"loop":true,"gain":0.25,"priority":0},
            "Lab_Play_Footstep":{"clips":["step.wav","wood.wav"],"spatial":true,"selector":"SurfaceType",
                "choices":{"Stone":0,"Wood":1,"Metal":1,"Grass":0,"Dirt":0}},
            "Lab_Play_Spell_Cast":{"clips":["bell.wav"],"spatial":true},
            "Lab_Play_Impact":{"clips":["wood.wav"],"spatial":true},
            "Lab_Play_Explosion":{"clips":["step.wav"],"spatial":true},
            "Lab_Play_Weapon_Fire_1P":{"clips":["wood.wav"],"spatial":true},
            "Lab_Play_Weapon_Fire_3P":{"clips":["wood.wav"],"spatial":true}
        }})";
        bank.close();
        return Utf8(fs::canonical(root / "lab.json"));
    }
};

inline void Export(const char* bank, const char* event, const char* output, unsigned seconds)
{
    SagaEngine::Audio::AudioEngine audio;
    SagaEngine::Audio::AudioEngineConfig cfg;
    cfg.offlineOutput = true;
    if (!audio.Initialize(cfg) || !audio.LoadBank(bank) ||
        audio.Play(event) == SagaEngine::Audio::AudioPlayId::kInvalid)
        throw std::runtime_error(audio.LastPlaybackError());
    const std::string bytes(output);
    auto file = fs::path(std::u8string(bytes.begin(), bytes.end()));
    if (file.extension() != ".wav") throw std::runtime_error("Choose a .wav output");
    Wave(file, seconds * 48000, 2, [&](unsigned, std::span<float> data) {
        if (!audio.RenderOffline(data)) throw std::runtime_error("Offline rendering failed");
    });
}
} // namespace SagaSandbox::AudioLab
