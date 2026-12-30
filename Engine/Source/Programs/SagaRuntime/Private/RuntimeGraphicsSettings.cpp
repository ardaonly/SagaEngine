// SPDX-License-Identifier: MPL-2.0
#include "RuntimeGraphicsSettings.h"

#include "RuntimeUserFiles.h"

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <nlohmann/json.hpp>
#include <system_error>

namespace SagaRuntimeApp
{
namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;
constexpr std::uintmax_t kMaxFileBytes = 4096;
constexpr std::uint32_t kMinRenderScale = 50;
constexpr std::uint32_t kMaxRenderScale = 100;

/// What a file keeps: fullscreen only when the player chose it.
RuntimeGraphicsSettings Kept(RuntimeGraphicsSettings settings)
{
    if (!settings.fullscreenChosen) settings.fullscreen = false;
    return settings;
}
} // namespace

fs::path RuntimeGraphicsSettingsPath(const std::string_view projectId)
{
    const fs::path root = RuntimeUserFileRoot();
    if (root.empty() || projectId.empty())
        return {};
    const auto hash = SagaRuntime::Play::Sha256Bytes(projectId);
    if (!hash.starts_with("sha256:"))
        return {};
    return root / "Graphics" / (hash.substr(7) + ".json");
}

std::optional<RuntimeQualityPreset> ParseRuntimeQuality(const std::string_view text)
{
    if (text == "low")
        return RuntimeQualityPreset::Low;
    if (text == "medium")
        return RuntimeQualityPreset::Medium;
    if (text == "high")
        return RuntimeQualityPreset::High;
    if (text == "ultra")
        return RuntimeQualityPreset::Ultra;
    return std::nullopt;
}

std::string_view RuntimeQualityName(const RuntimeQualityPreset quality)
{
    switch (quality)
    {
    case RuntimeQualityPreset::Low:
        return "low";
    case RuntimeQualityPreset::Medium:
        return "medium";
    case RuntimeQualityPreset::High:
        return "high";
    case RuntimeQualityPreset::Ultra:
        return "ultra";
    }
    return "high";
}

std::optional<RuntimeGraphicsSettings> LoadRuntimeGraphicsSettings(const fs::path& file)
{
    std::error_code ec;
    if (file.empty() || !fs::is_regular_file(file, ec))
        return std::nullopt;
    const auto length = fs::file_size(file, ec);
    if (ec || length == 0 || length > kMaxFileBytes)
        return std::nullopt;
    std::ifstream input(file, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(length), '\0');
    if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
        return std::nullopt;
    try
    {
        const auto doc = Json::parse(bytes);
        if (!doc.is_object() || (doc.at("version") != 1 && doc.at("version") != 2))
            return std::nullopt;
        const bool first = doc.at("version") == 1;
        RuntimeGraphicsSettings settings;
        const auto quality = ParseRuntimeQuality(doc.at("quality").get<std::string>());
        const auto scale = doc.at("renderScale").get<std::int64_t>();
        if (!quality || scale < kMinRenderScale || scale > kMaxRenderScale)
            return std::nullopt;
        settings.quality = *quality;
        settings.renderScale = static_cast<std::uint32_t>(scale);
        settings.vsync = doc.at("vsync").get<bool>();
        if (first || doc.contains("fullscreen"))
        {
            settings.fullscreen = doc.at("fullscreen").get<bool>();
            // A version 1 file wrote "off" for every player who never chose.
            settings.fullscreenChosen = !first || settings.fullscreen;
        }
        return settings;
    }
    catch (const Json::exception&)
    {
        return std::nullopt;
    }
}

bool SaveRuntimeGraphicsSettings(const fs::path& file, const RuntimeGraphicsSettings& settings)
{
    if (file.empty())
        return false;
    Json doc = {{"version", 2},
                {"quality", std::string(RuntimeQualityName(settings.quality))},
                {"renderScale", settings.renderScale},
                {"vsync", settings.vsync}};
    if (settings.fullscreenChosen) doc["fullscreen"] = settings.fullscreen;
    const std::string bytes = doc.dump(2) + "\n";
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec)
        return false;
    auto temp = file;
    temp += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
            ".tmp";
    {
        std::ofstream output(temp, std::ios::binary | std::ios::trunc);
        if (!output)
            return false;
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!output.flush())
        {
            output.close();
            fs::remove(temp, ec);
            return false;
        }
    }
    fs::rename(temp, file, ec);
    if (ec)
        fs::remove(temp, ec);
    const auto written = LoadRuntimeGraphicsSettings(file);
    return fs::is_regular_file(file, ec) && written && *written == Kept(settings);
}

RuntimeGraphicsChoice ChooseRuntimeGraphicsSettings(
    const std::optional<RuntimeGraphicsSettings>& saved,
    const RuntimeGraphicsOptions& options,
    const RuntimeQualityPreset recommended, const bool projectFullscreen)
{
    RuntimeGraphicsChoice choice;
    choice.settings = saved.value_or(RuntimeGraphicsSettings{});
    if (!choice.settings.fullscreenChosen) choice.settings.fullscreen = projectFullscreen;
    choice.source = RuntimeQualitySource::Saved;
    if (!saved)
    {
        choice.settings.quality = recommended;
        choice.source = RuntimeQualitySource::Recommended;
    }
    if (options.autoQuality)
    {
        choice.settings.quality = recommended;
        choice.source = RuntimeQualitySource::Recommended;
    }
    if (options.quality)
    {
        choice.settings.quality = *options.quality;
        choice.source = RuntimeQualitySource::CommandLine;
    }
    if (options.renderScale)
        choice.settings.renderScale = std::clamp(*options.renderScale,
                                                 kMinRenderScale,
                                                 kMaxRenderScale);
    if (options.vsync)
        choice.settings.vsync = *options.vsync;
    if (options.fullscreen)
    {
        choice.settings.fullscreen = *options.fullscreen;
        choice.settings.fullscreenChosen = true;
    }
    choice.save = !saved || Kept(*saved) != Kept(choice.settings);
    return choice;
}

SagaEngine::Render::Quality::RenderQualitySettings ToRenderQuality(
    const RuntimeGraphicsSettings& settings)
{
    auto quality = SagaEngine::Render::Quality::MakeRenderQualitySettings(settings.quality);
    quality.resolution.renderScale = static_cast<float>(settings.renderScale) / 100.0f;
    return quality;
}

std::string DescribeRuntimeGraphics(const RuntimeGraphicsChoice& choice)
{
    const auto& settings = choice.settings;
    std::string name(RuntimeQualityName(settings.quality));
    name[0] = static_cast<char>(name[0] - 'a' + 'A');
    const char* why = choice.source == RuntimeQualitySource::Recommended
                          ? " (recommended for this graphics card)"
                      : choice.source == RuntimeQualitySource::CommandLine
                          ? " (from the command line)"
                          : " (saved)";
    return name + why + ", render scale " + std::to_string(settings.renderScale) + "%, vsync " +
           (settings.vsync ? "on" : "off") + (settings.fullscreen ? ", fullscreen" : ", windowed");
}
} // namespace SagaRuntimeApp
