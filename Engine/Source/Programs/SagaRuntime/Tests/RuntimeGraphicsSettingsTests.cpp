// SPDX-License-Identifier: MPL-2.0

#include "RuntimeGraphicsSettings.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

namespace
{
namespace fs = std::filesystem;
using SagaRuntimeApp::ChooseRuntimeGraphicsSettings;
using SagaRuntimeApp::RuntimeGraphicsOptions;
using SagaRuntimeApp::RuntimeGraphicsSettings;
using SagaRuntimeApp::RuntimeQualitySource;
using Preset = SagaRuntimeApp::RuntimeQualityPreset;

/// A fresh folder per test, removed afterwards.
class RuntimeGraphicsSettingsFileTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        folder = fs::temp_directory_path() / ("saga-graphics-" + std::to_string(stamp));
        fs::create_directories(folder);
    }
    void TearDown() override
    {
        std::error_code ec;
        fs::remove_all(folder, ec);
    }
    fs::path Write(const std::string& text) const
    {
        const auto file = folder / "settings.json";
        std::ofstream(file, std::ios::binary) << text;
        return file;
    }

    fs::path folder;
};

void SetEnvironment(const char* name, const std::string& value)
{
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    setenv(name, value.c_str(), 1);
#endif
}
} // namespace

TEST(RuntimeGraphicsSettingsTests, FirstRunUsesTheRecommendedLevelAndSavesIt)
{
    const auto choice = ChooseRuntimeGraphicsSettings(std::nullopt, {}, Preset::Medium);
    EXPECT_EQ(choice.settings.quality, Preset::Medium);
    EXPECT_EQ(choice.source, RuntimeQualitySource::Recommended);
    EXPECT_EQ(choice.settings.renderScale, 100u);
    EXPECT_TRUE(choice.settings.vsync);
    EXPECT_FALSE(choice.settings.fullscreen);
    EXPECT_TRUE(choice.save);
}

TEST(RuntimeGraphicsSettingsTests, SavedSettingsStayWhenTheCardWouldRecommendMore)
{
    RuntimeGraphicsSettings saved;
    saved.quality = Preset::Low;
    saved.renderScale = 75;
    saved.vsync = false;
    const auto choice = ChooseRuntimeGraphicsSettings(saved, {}, Preset::Ultra);
    EXPECT_EQ(choice.settings, saved);
    EXPECT_EQ(choice.source, RuntimeQualitySource::Saved);
    EXPECT_FALSE(choice.save);
}

TEST(RuntimeGraphicsSettingsTests, CommandLineChangesWinAndAreSaved)
{
    RuntimeGraphicsSettings saved;
    saved.quality = Preset::Ultra;
    RuntimeGraphicsOptions options;
    options.quality = Preset::Low;
    options.renderScale = 70;
    options.fullscreen = true;
    const auto choice = ChooseRuntimeGraphicsSettings(saved, options, Preset::High);
    EXPECT_EQ(choice.settings.quality, Preset::Low);
    EXPECT_EQ(choice.source, RuntimeQualitySource::CommandLine);
    EXPECT_EQ(choice.settings.renderScale, 70u);
    EXPECT_TRUE(choice.settings.fullscreen);
    EXPECT_TRUE(choice.settings.vsync);
    EXPECT_TRUE(choice.save);

    // The same change again finds nothing new to save.
    EXPECT_FALSE(ChooseRuntimeGraphicsSettings(choice.settings, options, Preset::High).save);
}

TEST(RuntimeGraphicsSettingsTests, AutoPicksTheRecommendedLevelAgainAndKeepsTheRest)
{
    RuntimeGraphicsSettings saved;
    saved.quality = Preset::Low;
    saved.renderScale = 60;
    RuntimeGraphicsOptions options;
    options.autoQuality = true;
    const auto choice = ChooseRuntimeGraphicsSettings(saved, options, Preset::High);
    EXPECT_EQ(choice.settings.quality, Preset::High);
    EXPECT_EQ(choice.source, RuntimeQualitySource::Recommended);
    EXPECT_EQ(choice.settings.renderScale, 60u);
    EXPECT_TRUE(choice.save);
}

TEST(RuntimeGraphicsSettingsTests, RenderScaleStaysBetweenHalfAndFull)
{
    RuntimeGraphicsOptions options;
    options.renderScale = 20;
    EXPECT_EQ(
        ChooseRuntimeGraphicsSettings(std::nullopt, options, Preset::Low).settings.renderScale,
        50u);
    options.renderScale = 150;
    EXPECT_EQ(
        ChooseRuntimeGraphicsSettings(std::nullopt, options, Preset::Low).settings.renderScale,
        100u);
}

TEST(RuntimeGraphicsSettingsTests, BackendSettingsFollowTheLevelAndTheRenderScale)
{
    RuntimeGraphicsSettings settings;
    settings.quality = Preset::Medium;
    settings.renderScale = 80;
    const auto quality = SagaRuntimeApp::ToRenderQuality(settings);
    auto expected = SagaEngine::Render::Quality::MakeRenderQualitySettings(Preset::Medium);
    EXPECT_EQ(quality.preset, Preset::Medium);
    EXPECT_FLOAT_EQ(quality.resolution.renderScale, 0.8f);
    EXPECT_EQ(quality.shadows.resolution, expected.shadows.resolution);
    EXPECT_EQ(quality.volumetricFog.enabled, expected.volumetricFog.enabled);
}

TEST(RuntimeGraphicsSettingsTests, LevelNamesReadBackAndOthersAreRefused)
{
    for (const auto preset : {Preset::Low, Preset::Medium, Preset::High, Preset::Ultra})
        EXPECT_EQ(SagaRuntimeApp::ParseRuntimeQuality(SagaRuntimeApp::RuntimeQualityName(preset)),
                  preset);
    EXPECT_FALSE(SagaRuntimeApp::ParseRuntimeQuality("High").has_value());
    EXPECT_FALSE(SagaRuntimeApp::ParseRuntimeQuality("epic").has_value());
    EXPECT_FALSE(SagaRuntimeApp::ParseRuntimeQuality("").has_value());
}

TEST_F(RuntimeGraphicsSettingsFileTests, SavedSettingsReadBackTheSame)
{
    RuntimeGraphicsSettings settings;
    settings.quality = Preset::Ultra;
    settings.renderScale = 90;
    settings.vsync = false;
    settings.fullscreen = true;
    settings.fullscreenChosen = true;
    const auto file = folder / "deeper" / "settings.json";
    ASSERT_TRUE(SagaRuntimeApp::SaveRuntimeGraphicsSettings(file, settings));
    EXPECT_EQ(SagaRuntimeApp::LoadRuntimeGraphicsSettings(file), settings);

    // Saving again replaces the file and leaves no temporary file behind.
    settings.quality = Preset::Low;
    ASSERT_TRUE(SagaRuntimeApp::SaveRuntimeGraphicsSettings(file, settings));
    EXPECT_EQ(SagaRuntimeApp::LoadRuntimeGraphicsSettings(file), settings);
    std::size_t files = 0;
    for ([[maybe_unused]] const auto& entry : fs::directory_iterator(file.parent_path()))
        ++files;
    EXPECT_EQ(files, 1u);
}

TEST_F(RuntimeGraphicsSettingsFileTests, MissingOrBrokenFilesAreIgnored)
{
    EXPECT_FALSE(SagaRuntimeApp::LoadRuntimeGraphicsSettings(folder / "none.json").has_value());
    EXPECT_FALSE(SagaRuntimeApp::LoadRuntimeGraphicsSettings({}).has_value());
    const std::string good =
        R"({"version":1,"quality":"low","renderScale":75,"vsync":true,"fullscreen":false})";
    ASSERT_TRUE(SagaRuntimeApp::LoadRuntimeGraphicsSettings(Write(good)).has_value());
    for (const std::string text :
         {std::string("not json"),
          std::string(""),
          std::string(
              R"({"version":3,"quality":"low","renderScale":75,"vsync":true,"fullscreen":false})"),
          std::string(
              R"({"version":1,"quality":"epic","renderScale":75,"vsync":true,"fullscreen":false})"),
          std::string(
              R"({"version":1,"quality":"low","renderScale":10,"vsync":true,"fullscreen":false})"),
          std::string(
              R"({"version":1,"quality":"low","renderScale":75,"vsync":"yes","fullscreen":false})"),
          std::string(R"({"version":1,"quality":"low","renderScale":75,"vsync":true})"),
          std::string(R"([1,2,3])"),
          std::string(5000, ' ') + good})
        EXPECT_FALSE(SagaRuntimeApp::LoadRuntimeGraphicsSettings(Write(text)).has_value())
            << text.substr(0, 80);
}

TEST(RuntimeGraphicsSettingsTests, FullscreenFollowsTheProjectUntilThePlayerChooses)
{
    // First run of a game made to fill the screen.
    auto choice = ChooseRuntimeGraphicsSettings(std::nullopt, {}, Preset::High, true);
    EXPECT_TRUE(choice.settings.fullscreen);
    EXPECT_FALSE(choice.settings.fullscreenChosen);

    // The creator changes the project back to a window: the next run follows.
    choice = ChooseRuntimeGraphicsSettings(choice.settings, {}, Preset::High, false);
    EXPECT_FALSE(choice.settings.fullscreen);
    EXPECT_FALSE(choice.save) << "nothing the player chose changed";

    // A player's own choice stays, whatever the project asks for.
    RuntimeGraphicsOptions windowed;
    windowed.fullscreen = false;
    choice = ChooseRuntimeGraphicsSettings(choice.settings, windowed, Preset::High, true);
    EXPECT_FALSE(choice.settings.fullscreen);
    EXPECT_TRUE(choice.settings.fullscreenChosen);
    EXPECT_TRUE(choice.save);
    EXPECT_FALSE(ChooseRuntimeGraphicsSettings(choice.settings, {}, Preset::High, true).settings.fullscreen);
}

TEST_F(RuntimeGraphicsSettingsFileTests, OnlyAChosenFullscreenIsKept)
{
    // Version 1 wrote "off" for everyone, so it isn't a choice; "on" was one.
    const auto oldOff = SagaRuntimeApp::LoadRuntimeGraphicsSettings(Write(
        R"({"version":1,"quality":"low","renderScale":75,"vsync":true,"fullscreen":false})"));
    ASSERT_TRUE(oldOff);
    EXPECT_FALSE(oldOff->fullscreenChosen);
    EXPECT_TRUE(ChooseRuntimeGraphicsSettings(oldOff, {}, Preset::Low, true).settings.fullscreen);
    const auto oldOn = SagaRuntimeApp::LoadRuntimeGraphicsSettings(Write(
        R"({"version":1,"quality":"low","renderScale":75,"vsync":true,"fullscreen":true})"));
    ASSERT_TRUE(oldOn);
    EXPECT_TRUE(oldOn->fullscreenChosen);

    RuntimeGraphicsSettings settings;
    settings.fullscreen = true; // from the project, not chosen
    const auto file = folder / "kept.json";
    ASSERT_TRUE(SagaRuntimeApp::SaveRuntimeGraphicsSettings(file, settings));
    std::ifstream input(file);
    const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    EXPECT_EQ(text.find("fullscreen"), std::string::npos) << text;
    EXPECT_NE(text.find("\"version\": 2"), std::string::npos) << text;
    const auto loaded = SagaRuntimeApp::LoadRuntimeGraphicsSettings(file);
    ASSERT_TRUE(loaded);
    EXPECT_FALSE(loaded->fullscreenChosen);
}

TEST_F(RuntimeGraphicsSettingsFileTests, EachProjectHasItsOwnFileInTheUserFolder)
{
#ifdef _WIN32
    const char* variable = "LOCALAPPDATA";
#elif defined(__APPLE__)
    const char* variable = "HOME";
#else
    const char* variable = "XDG_CONFIG_HOME";
#endif
    const char* before = std::getenv(variable);
    const std::string kept = before ? before : "";
    SetEnvironment(variable, folder.string());
    const auto first = SagaRuntimeApp::RuntimeGraphicsSettingsPath("starter-arena");
    const auto second = SagaRuntimeApp::RuntimeGraphicsSettingsPath("other-game");
    const auto none = SagaRuntimeApp::RuntimeGraphicsSettingsPath("");
    SetEnvironment(variable, kept);

    EXPECT_NE(first, second);
    EXPECT_TRUE(none.empty());
    EXPECT_EQ(first.parent_path().filename(), "Graphics");
    EXPECT_EQ(first.extension(), ".json");
    EXPECT_EQ(first.string().rfind(folder.string(), 0), 0u);
}

TEST(RuntimeGraphicsSettingsTests, LogLineSaysWhyTheLevelWasChosen)
{
    const auto first = ChooseRuntimeGraphicsSettings(std::nullopt, {}, Preset::Medium);
    EXPECT_EQ(SagaRuntimeApp::DescribeRuntimeGraphics(first),
              "Medium (recommended for this graphics card), render scale 100%, vsync on, windowed");
    RuntimeGraphicsOptions options;
    options.quality = Preset::Ultra;
    options.vsync = false;
    options.fullscreen = true;
    EXPECT_EQ(SagaRuntimeApp::DescribeRuntimeGraphics(
                  ChooseRuntimeGraphicsSettings(first.settings, options, Preset::Medium)),
              "Ultra (from the command line), render scale 100%, vsync off, fullscreen");
    EXPECT_EQ(SagaRuntimeApp::DescribeRuntimeGraphics(
                  ChooseRuntimeGraphicsSettings(first.settings, {}, Preset::Low)),
              "Medium (saved), render scale 100%, vsync on, windowed");
}
