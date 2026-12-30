// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeGraphicsSettings.h
/// @brief A player's graphics settings for one game: the quality level, the
///        render scale, vsync and fullscreen, kept between runs.
///
/// The first run of a game on a computer picks the level the render backend
/// recommends for its graphics card and saves it. Later runs use the saved
/// settings. Command line options change them and are saved too, so a player
/// or a launcher can change a setting once and keep it. Whether the game
/// fills the screen follows the project's screen settings until the player
/// chooses it themselves.

#pragma once

#include <SagaEngine/Render/Quality/RenderQualitySettings.h>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace SagaRuntimeApp
{
using RuntimeQualityPreset = SagaEngine::Render::Quality::RenderQualityPreset;

/// What the player uses. Every value is in range.
struct RuntimeGraphicsSettings
{
    RuntimeQualityPreset quality = RuntimeQualityPreset::High;
    /// Scene resolution in percent of the window, 50 to 100.
    std::uint32_t renderScale = 100;
    bool vsync = true;
    bool fullscreen = false;
    /// The player chose `fullscreen`; otherwise it follows the project.
    bool fullscreenChosen = false;

    friend bool operator==(const RuntimeGraphicsSettings&,
                           const RuntimeGraphicsSettings&) = default;
};

/// What this run's command line asks to change. Unset values keep what is
/// saved. `autoQuality` picks the recommended level again.
struct RuntimeGraphicsOptions
{
    std::optional<RuntimeQualityPreset> quality;
    bool autoQuality = false;
    std::optional<std::uint32_t> renderScale;
    std::optional<bool> vsync;
    std::optional<bool> fullscreen;
};

/// Why the quality level is the one in use, for the log.
enum class RuntimeQualitySource
{
    Saved,
    Recommended,
    CommandLine,
};

struct RuntimeGraphicsChoice
{
    RuntimeGraphicsSettings settings;
    RuntimeQualitySource source = RuntimeQualitySource::Recommended;
    /// The settings differ from the file, or there was no usable file.
    bool save = false;
};

/// The settings file of one project, under RuntimeUserFileRoot()/Graphics.
/// Empty when there is no user folder or no project id.
[[nodiscard]] std::filesystem::path RuntimeGraphicsSettingsPath(std::string_view projectId);

/// Reads a settings file. Nullopt when it is missing or not a valid one.
/// Version 1 files always held `fullscreen`, so only an "on" there counts as
/// the player's choice; version 2 holds it only when the player chose it.
[[nodiscard]] std::optional<RuntimeGraphicsSettings> LoadRuntimeGraphicsSettings(
    const std::filesystem::path& file);

/// Writes the file through a temporary file, so a crash leaves the old one.
[[nodiscard]] bool SaveRuntimeGraphicsSettings(const std::filesystem::path& file,
                                               const RuntimeGraphicsSettings& settings);

/// The command line wins over the saved settings, and the saved settings win
/// over the defaults; the quality level falls back to `recommended`, and
/// fullscreen to what the project asks for, `projectFullscreen`.
[[nodiscard]] RuntimeGraphicsChoice ChooseRuntimeGraphicsSettings(
    const std::optional<RuntimeGraphicsSettings>& saved,
    const RuntimeGraphicsOptions& options,
    RuntimeQualityPreset recommended, bool projectFullscreen = false);

/// The backend settings for a choice: the level's preset with its render scale.
[[nodiscard]] SagaEngine::Render::Quality::RenderQualitySettings ToRenderQuality(
    const RuntimeGraphicsSettings& settings);

/// "low", "medium", "high" or "ultra"; nullopt for any other text.
[[nodiscard]] std::optional<RuntimeQualityPreset> ParseRuntimeQuality(std::string_view text);
[[nodiscard]] std::string_view RuntimeQualityName(RuntimeQualityPreset quality);

/// One line for the log, such as "Medium (recommended for this graphics
/// card), render scale 100%, vsync on, windowed".
[[nodiscard]] std::string DescribeRuntimeGraphics(const RuntimeGraphicsChoice& choice);
} // namespace SagaRuntimeApp
