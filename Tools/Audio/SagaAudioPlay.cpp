// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Audio/AudioEngine.h"
#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <thread>

using namespace SagaEngine::Audio;
namespace fs = std::filesystem;

static int Run(const std::vector<std::string>& args)
{
    if (args.size() < 2)
    {
        std::cerr << "SagaAudioPlay BANK.json EVENT [EVENT ...] [--seconds N] [--render OUTPUT.wav]\n";
        return 2;
    }
    unsigned seconds = 10;
    fs::path output;
    std::vector<std::string> events;
    for (std::size_t i = 1; i < args.size(); ++i)
    {
        if (args[i] == "--seconds")
        {
            if (++i == args.size()) return 2;
            const auto& s = args[i];
            auto [ptr, err] = std::from_chars(s.data(), s.data() + s.size(), seconds);
            if (err != std::errc{} || ptr != s.data()+s.size() || !seconds || seconds > 3600) return 2;
        }
        else if (args[i] == "--render")
        {
            if (++i == args.size() || args[i].empty()) return 2;
            output = fs::u8path(args[i]);
        }
        else events.push_back(args[i]);
    }
    if (events.empty()) return 2;
    if (!output.empty() && fs::exists(output))
    {
        std::cerr << "Output file already exists\n";
        return 2;
    }
    AudioEngine audio;
    AudioEngineConfig config;
    config.offlineOutput = !output.empty();
    if (!audio.Initialize(config) || !audio.LoadBank(args[0].c_str()))
    {
        std::cerr << audio.LastPlaybackError() << '\n';
        return 1;
    }
    std::cout << audio.OutputName() << "\n";
    std::vector<AudioPlayId> handles;
    for (const auto& name : events)
    {
        const auto id = audio.Play(name.c_str());
        if (id == AudioPlayId::kInvalid) { std::cerr << audio.LastPlaybackError() << '\n'; return 1; }
        handles.push_back(id);
    }
    if (output.empty())
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
        while (std::chrono::steady_clock::now() < end &&
               std::any_of(handles.begin(), handles.end(), [&](auto id) { return audio.IsPlaying(id); }))
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return 0;
    }
    auto format = ma_encoder_config_init(ma_encoding_format_wav, ma_format_s16, 2, 48000);
    ma_encoder writer{};
#ifdef _WIN32
    const auto init = ma_encoder_init_file_w(output.c_str(), &format, &writer);
#else
    const auto init = ma_encoder_init_file(output.c_str(), &format, &writer);
#endif
    if (init != MA_SUCCESS) { std::cerr << ma_result_description(init) << '\n'; return 1; }
    std::array<float, 1024> pcm{};
    std::array<ma_int16, 1024> encoded{};
    unsigned remaining = seconds * 48000;
    while (remaining)
    {
        const auto frames = std::min(remaining, 512u);
        if (!audio.RenderOffline(std::span(pcm).first(frames * 2))) break;
        ma_pcm_f32_to_s16(encoded.data(), pcm.data(), frames * 2, ma_dither_mode_none);
        ma_uint64 written = 0;
        if (ma_encoder_write_pcm_frames(&writer, encoded.data(), frames, &written) != MA_SUCCESS ||
            written != frames) break;
        remaining -= frames;
    }
    ma_encoder_uninit(&writer);
    if (remaining) std::cerr << "Incomplete WAV render\n";
    return remaining ? 1 : 0;
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
{
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i)
    {
        auto bytes = fs::path(argv[i]).u8string();
        args.emplace_back(bytes.begin(), bytes.end());
    }
    return Run(args);
}
#else
int main(int argc, char** argv) { return Run({argv + 1, argv + argc}); }
#endif
