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
    static constexpr std::array names{"pad.wav", "bell.wav", "step.wav", "wood.wav", "air.wav",
        "stone1.wav", "stone2.wav", "stone3.wav", "wood1.wav", "wood2.wav", "wood3.wav",
        "metal1.wav", "metal2.wav", "metal3.wav", "water.wav", "lab.json",
        "walker.wav", "gathering.wav", "plaza.wav"};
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
        // Different resonances and contact noise for each surface. Keep these
        // repeatable so a seed can reproduce an audition offline.
        for (unsigned variant = 0; variant < 9; ++variant)
        {
            const unsigned material = variant / 3;
            const float tuning = 0.93f + 0.07f * float(variant % 3);
            std::mt19937 noise(771 + variant);
            float filtered = 0;
            Wave(root / names[5 + variant], 16800, 1, [&](unsigned first, std::span<float> pcm) {
                constexpr float body[]{132, 209, 322};
                constexpr float ring[]{925, 434, 1560};
                constexpr float decay[]{39, 28, 15};
                for (auto& sample : pcm)
                {
                    const float time = float(first++) / 48000.f;
                    const float phase = 6.283185307f * time * tuning;
                    const float raw = float(noise() >> 8) / 8388608.f - 1;
                    filtered += (raw - filtered) * (material == 0 ? 0.48f : 0.17f);
                    const float attack = std::min(1.f, time * 1400) * std::min(1.f, (0.35f - time) * 100);
                    const float contact = (0.36f * std::sin(phase * body[material]) + 0.48f * filtered)
                                        * std::exp(-36 * time);
                    const float resonance = (0.18f * std::sin(phase * ring[material]) +
                        0.07f * std::sin(phase * ring[material] * 1.71f)) * std::exp(-decay[material] * time);
                    sample = attack * (contact + resonance);
                }
            });
        }
        // Loopable current with a slowly moving wash and short resonances.
        // Crossfade the extra leading half-second into the loop tail.
        constexpr unsigned period = 4 * 48000, overlap = 24000;
        std::vector<float> water(period + overlap);
        std::mt19937 random(3481);
        float low = 0, mid = 0, high = 0;
        for (unsigned i = 0; i < water.size(); ++i)
        {
            const float noise = float(random() >> 8) / 8388608.f - 1;
            low += 0.024f * (noise - low);
            mid += 0.16f * (noise - mid);
            high += 0.52f * (noise - high);
            const float t = float(i) / 48000;
            const float wash = 0.82f + 0.12f * std::sin(4.712389f * t) + 0.06f * std::sin(12.56637f * t);
            const float droplet = std::fmod(t, 0.37f);
            water[i] = wash * (0.72f * low + 0.44f * mid + 0.13f * high)
                     + 0.055f * std::sin(droplet * (3200 + 6800 * droplet)) * std::exp(-32 * droplet);
        }
        Wave(root / "water.wav", period, 1, [&](unsigned first, std::span<float> pcm) {
            for (float& v : pcm)
            {
                const unsigned i = first++ + overlap;
                v = water[i];
                if (i >= period)
                {
                    const float phase = 1.570796327f * float(i - period) / overlap;
                    v = v * std::cos(phase) + water[i - period] * std::sin(phase);
                }
            }
        });
        // Wrap each grain across the loop boundary. Close footsteps give way
        // to overlapping shuffles and a lower, diffuse babble in the distance.
        for (unsigned layer = 0; layer < 3; ++layer)
        {
            constexpr const char* files[]{"walker.wav", "gathering.wav", "plaza.wav"};
            std::vector<float> bed(period);
            std::mt19937 rng(410 + layer);
            auto unit = [&] { return float(rng() >> 8) / 16777216.f; };
            const unsigned grains = layer == 0 ? 8 : (layer == 1 ? 52 : 180);
            for (unsigned n = 0; n < grains; ++n)
            {
                const bool step = layer == 0 || (layer == 1 && n % 2 == 0);
                const unsigned start = layer ? rng() % period : n * 24000 + rng() % 1600;
                const float hz = step ? 85 + 44 * unit() : 98 + 145 * unit();
                const float duration = step ? 0.22f : 0.18f + 0.32f * unit();
                const float level = layer == 0 ? 0.65f : (layer == 1 ? 0.24f : 0.095f);
                float filtered = 0;
                for (unsigned i = 0; i < unsigned(duration * 48000); ++i)
                {
                    const float t = float(i) / 48000;
                    const float u = t / duration;
                    const float phase = 6.2831853f * hz * t * (1.03f - 0.04f * u);
                    filtered += (2 * unit() - 1 - filtered) * (step ? 0.38f : 0.064f);
                    const float envelope = step ? std::min(1.f, t * 650) * std::exp(-32 * t) * (1 - u)
                                                : std::sin(3.14159265f * u);
                    const float body = step ? 0.48f * std::sin(phase) + filtered :
                        0.28f * std::sin(phase) + 0.16f * std::sin(2 * phase) +
                        0.09f * std::sin(3 * phase) + filtered;
                    bed[(start + i) % period] += level * envelope * body;
                }
            }
            Wave(root / files[layer], period, 1, [&](unsigned first, std::span<float> pcm) {
                std::copy_n(bed.begin() + first, pcm.size(), pcm.begin());
            });
        }
        std::ofstream bank;
        bank.exceptions(std::ios::failbit | std::ios::badbit);
        bank.open(root / "lab.json");
        bank << R"({"version":2,"events":{
            "Lab_Walker":{"clips":["walker.wav"],"spatial":true,"loop":true,"gain":0.85,"priority":1},
            "Lab_Gathering":{"clips":["gathering.wav"],"spatial":true,"loop":true,"gain":0.52,"priority":0},
            "Lab_Plaza":{"clips":["plaza.wav"],"spatial":true,"loop":true,"gain":1.2,"priority":0},
            "Lab_Water":{"clips":["water.wav"],"spatial":true,"loop":true,"priority":2,"gain":1.4},
            "Lab_Music":{"clips":["pad.wav"],"bus":"music","stream":true,"prime":true,"loop":true},
            "Lab_Bell":{"clips":["bell.wav"],"bus":"ui","priority":2},
            "Lab_Air":{"clips":["air.wav"],"spatial":true,"loop":true,"gain":0.25,"priority":0},
            "Lab_Play_Footstep":{
                "clips":["stone1.wav","stone2.wav","stone3.wav","wood1.wav","wood2.wav","wood3.wav",
                         "metal1.wav","metal2.wav","metal3.wav","step.wav"],
                "spatial":true,"selector":"SurfaceType","selection":"random","noRepeat":1,
                "choices":{"Stone":[0,1,2],"Wood":[3,4,5],"Metal":[6,7,8],"Default":9},
                "weights":[4,2,1,3,3,1,2,3,2,1],"gainDbRange":[-1.5,0.5],"pitchSemitones":[-0.7,0.7],
                "parameters":{"Intensity":{"default":0.7,"points":[[0,-18,-3],[0.5,-5,0],[1,1,3]]}}
            },
            "Lab_Turbine":{"clips":["air.wav"],"loop":true,"gain":0.65,
                "parameters":{"Intensity":{"default":0.5,"points":[[0,-22,-12],[0.5,-4,0],[1,0,12]]}}},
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
