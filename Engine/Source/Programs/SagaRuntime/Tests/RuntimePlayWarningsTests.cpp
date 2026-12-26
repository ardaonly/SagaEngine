// SPDX-License-Identifier: MPL-2.0

#include "RuntimePlayWarnings.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

using namespace SagaRuntimeApp;

namespace
{
std::string ReadAll(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}
} // namespace

TEST(RuntimePlayWarningsTests, SaysEachWarningOnceAndKeepsItForTheEditor)
{
    const auto root = std::filesystem::temp_directory_path() / "saga-play-warnings-test";
    std::filesystem::remove_all(root);
    const auto file = root / "play-warnings-v1.jsonl";
    RuntimePlayWarnings warnings;
    warnings.Open(file);
    EXPECT_TRUE(std::filesystem::exists(file)) << "a run starts with an empty file";
    EXPECT_TRUE(warnings.Report("input", "Runtime.Input.ReadUnavailable", "Player reads \"Jump\".", "Player"));
    EXPECT_FALSE(warnings.Report("input", "Runtime.Input.ReadUnavailable", "Player reads \"Jump\".", "Player"))
        << "a behavior that asks every frame is said once";
    EXPECT_TRUE(warnings.Report("scene", "Runtime.Render.PrimaryCameraMissing", "The scene has no camera."));
    const auto written = SagaRuntime::Play::ParsePlayWarningLines(ReadAll(file));
    ASSERT_EQ(written.size(), 2u);
    EXPECT_EQ(written[0].subject, "Player");
    EXPECT_EQ(written[1].code, "Runtime.Render.PrimaryCameraMissing");
    EXPECT_EQ(warnings.Reported().size(), 2u);

    // A new run empties what the last one left.
    warnings.Reset();
    warnings.Open(file);
    EXPECT_TRUE(ReadAll(file).empty());
    EXPECT_TRUE(warnings.Report("input", "Runtime.Input.ReadUnavailable", "Player reads \"Jump\"."));
    std::filesystem::remove_all(root);
}

TEST(RuntimePlayWarningsTests, StopsListingAGameThatKeepsFindingNewMistakes)
{
    RuntimePlayWarnings warnings;
    for (std::size_t index = 0; index < RuntimePlayWarnings::MaximumWarnings + 5; ++index)
        static_cast<void>(warnings.Report("script error", "Runtime.Script.BehaviorFailed",
                                          "Mistake " + std::to_string(index)));
    EXPECT_EQ(warnings.Reported().size(), RuntimePlayWarnings::MaximumWarnings);
}
