// SPDX-License-Identifier: MPL-2.0

#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include <gtest/gtest.h>

#include <fstream>
#include <string>

TEST(ProcessPathsTests, CurrentExecutableIsAnExistingAbsoluteFile)
{
    const auto executable = SagaEngine::Core::CurrentExecutablePath();
    ASSERT_FALSE(executable.empty());
    EXPECT_TRUE(executable.is_absolute());
    EXPECT_TRUE(std::filesystem::is_regular_file(executable));
}

// A new creator on Windows could not open a project created under
// C:/Users/EM<dotted I>R: SagaProjectKit reported the path as UTF-8 and the
// editor read it in the ANSI code page. The folder name below carries the
// Turkish dotted I, a Turkish g with breve and an accented e.
TEST(ProcessPathsTests, Utf8TextNamesTheSameNonAsciiFolder)
{
    namespace fs = std::filesystem;
    const std::u8string folder = u8"saga-process-paths-EM\u0130R-\u011Fe\u0301";
    const auto root = fs::temp_directory_path() / fs::path(folder);
    const auto manifest = root / "Saga Projects" / "StarterArena.sagaproj";
    fs::create_directories(manifest.parent_path());
    std::ofstream(manifest, std::ios::binary) << "{}\n";

    const auto text = SagaEngine::Core::PathToUtf8(manifest);
    EXPECT_NE(text.find(std::string(folder.begin(), folder.end())), std::string::npos);

    const auto roundTrip = SagaEngine::Core::PathFromUtf8(text);
    EXPECT_EQ(roundTrip, manifest);
    EXPECT_TRUE(fs::is_regular_file(roundTrip));
    EXPECT_EQ(SagaEngine::Core::PathToUtf8(roundTrip), text);

    std::error_code ignored;
    fs::remove_all(root, ignored);
}

// Test programs carry saga_windows.manifest like the product, so on Windows
// this fails when a program is built without it.
TEST(ProcessPathsTests, NarrowTextInSagaProgramsIsUtf8)
{
    EXPECT_TRUE(SagaEngine::Core::ProcessTextIsUtf8());
    const std::u8string folder = u8"EM\u0130R";
    EXPECT_EQ(std::filesystem::path(std::string(folder.begin(), folder.end())),
              std::filesystem::path(folder));
}
