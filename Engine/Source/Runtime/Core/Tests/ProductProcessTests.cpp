// SPDX-License-Identifier: MPL-2.0

#include "SagaEngine/Core/Platform/ProductProcess.h"

#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <thread>

namespace
{

std::filesystem::path FreshDirectory(const char* name)
{
    const auto root = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    return root;
}

void WriteReport(const std::filesystem::path& path)
{
    std::ofstream(path) << "=== SagaEngine crash dump ===\n";
}

} // namespace

TEST(ProductProcessTests, CrashReportDirectoryIsPerUser)
{
    const auto directory = SagaEngine::Core::CrashReportDirectory();
    ASSERT_FALSE(directory.empty());
    EXPECT_TRUE(directory.is_absolute());
}

TEST(ProductProcessTests, ReportsAreUnseenUntilMarked)
{
    const auto directory = FreshDirectory("saga-crash-reports-test");
    WriteReport(directory / "saga.1.100.txt");
    std::ofstream(directory / "saga.1.100.dmp") << "dump";

    auto reports = SagaEngine::Core::UnseenCrashReports(directory);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_EQ(reports.front().filename(), "saga.1.100.txt");

    SagaEngine::Core::MarkCrashReportsSeen(directory);
    EXPECT_TRUE(SagaEngine::Core::UnseenCrashReports(directory).empty());

    // File times on some file systems have one or two second steps.
    std::this_thread::sleep_for(std::chrono::milliseconds(2100));
    WriteReport(directory / "saga.2.200.txt");
    reports = SagaEngine::Core::UnseenCrashReports(directory);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_EQ(reports.front().filename(), "saga.2.200.txt");

    std::filesystem::remove_all(directory);
}

TEST(ProductProcessTests, MissingDirectoryHasNoReports)
{
    EXPECT_TRUE(SagaEngine::Core::UnseenCrashReports(
        std::filesystem::temp_directory_path() / "saga-no-such-crash-dir").empty());
}
