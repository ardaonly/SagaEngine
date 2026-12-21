// SPDX-License-Identifier: MPL-2.0

#include "SagaEngine/Core/Platform/ProductProcess.h"

#include "SagaEngine/Core/Log/CrashHandler.h"
#include "SagaEngine/Core/Log/Log.h"

#include <gtest/gtest.h>

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <thread>
#include <vector>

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

std::string ReadAll(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

std::string Utf8(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::vector<std::filesystem::path> FilesWithExtension(const std::filesystem::path& directory,
                                                      const char* extension)
{
    std::vector<std::filesystem::path> files;
    std::error_code error;
    for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end;
         it.increment(error))
        if (it->path().extension() == extension) files.push_back(it->path());
    return files;
}

/// Points the per-user state folder at `root` for one test.
class StateFolder
{
public:
    explicit StateFolder(const std::filesystem::path& root)
    {
        if (const char* old = std::getenv(Name)) previous_ = old;
        Set(Utf8(root).c_str());
    }
    ~StateFolder()
    {
        if (previous_) Set(previous_->c_str());
    }

private:
#ifdef _WIN32
    static constexpr const char* Name = "LOCALAPPDATA";
    static void Set(const char* value) { (void)::_putenv_s(Name, value); }
#else
    static constexpr const char* Name = "XDG_STATE_HOME";
    static void Set(const char* value) { (void)::setenv(Name, value, 1); }
#endif
    std::optional<std::string> previous_;
};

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

TEST(ProductProcessTests, ReportGetsTheLastLinesOfItsLogOnce)
{
    const auto directory = FreshDirectory("saga-crash-log-tail-test");
    const auto log = directory / "saga.7.100.log";
    {
        // Binary, so the test sees the same bytes on every platform.
        std::ofstream output(log, std::ios::binary);
        for (int line = 1; line <= 300; ++line) output << "[12:00:00] [INFO] [saga] line " << line << "\n";
    }
    const auto report = directory / "saga.7.120.txt";
    std::ofstream(report, std::ios::binary) << "=== SagaEngine crash dump ===\nsignal=6 code=0\nlog=" << Utf8(log)
                          << "\nstack:\n./saga(+0x10)\n";

    const std::string text = SagaEngine::Core::AttachLogTailToCrashReport(report, 5);
    EXPECT_NE(text.find("--- Last lines of the log ---"), std::string::npos);
    EXPECT_NE(text.find("line 296\n"), std::string::npos);
    EXPECT_NE(text.find("line 300\n"), std::string::npos);
    EXPECT_EQ(text.find("line 295\n"), std::string::npos);
    EXPECT_EQ(ReadAll(report), text);

    // Showing the report again adds nothing.
    EXPECT_EQ(SagaEngine::Core::AttachLogTailToCrashReport(report, 5), text);
    EXPECT_EQ(ReadAll(report), text);

    std::filesystem::remove_all(directory);
}

TEST(ProductProcessTests, ReportWrittenWithWindowsLineEndingsKeepsThem)
{
    const auto directory = FreshDirectory("saga-crash-crlf-test");
    const auto log = directory / "saga.9.100.log";
    std::ofstream(log, std::ios::binary) << "line 1\r\nline 2\r\nline 3\r\n";
    const auto report = directory / "saga.9.120.txt";
    std::ofstream(report, std::ios::binary) << "=== SagaEngine crash dump ===\r\nlog=" << Utf8(log)
                                            << "\r\n";
    const std::string text = SagaEngine::Core::AttachLogTailToCrashReport(report, 2);
    EXPECT_NE(text.find("\r\n--- Last lines of the log ---\r\nline 2\r\nline 3\r\n"),
              std::string::npos) << text;
    EXPECT_EQ(text.find("line 1"), std::string::npos);
    std::filesystem::remove_all(directory);
}

TEST(ProductProcessTests, ReportWithoutALogStaysAsItWas)
{
    const auto directory = FreshDirectory("saga-crash-no-log-test");
    const auto report = directory / "saga.8.100.txt";
    const std::string original = "=== SagaEngine crash dump ===\nlog=none\n";
    std::ofstream(report, std::ios::binary) << original;
    EXPECT_EQ(SagaEngine::Core::AttachLogTailToCrashReport(report), original);
    EXPECT_EQ(ReadAll(report), original);
    EXPECT_TRUE(SagaEngine::Core::AttachLogTailToCrashReport(directory / "missing.txt").empty());
    std::filesystem::remove_all(directory);
}

TEST(ProductProcessTests, KeepsTheTenNewestLogsOfOneProgram)
{
    const auto root = FreshDirectory("saga-log-prune-test");
    StateFolder state(root);
    const auto logs = SagaEngine::Core::ProductLogDirectory();
    ASSERT_FALSE(logs.empty());
    std::filesystem::create_directories(logs);
    const auto now = std::filesystem::file_time_type::clock::now();
    for (int run = 1; run <= 12; ++run)
    {
        const auto file = logs / ("saga-prune." + std::to_string(run) + ".100.log");
        std::ofstream(file) << "run " << run << "\n";
        std::filesystem::last_write_time(file, now - std::chrono::hours(13 - run));
    }
    const auto other = logs / "saga-prune-runtime.1.100.log";
    std::ofstream(other) << "another program\n";
    std::filesystem::last_write_time(other, now - std::chrono::hours(100));

    SagaEngine::Core::PrepareProductProcess("saga-prune");
    SagaEngine::Core::Log::Logf(SagaEngine::Core::Log::Level::Info, "test", "written to the new log");
    SagaEngine::Core::Log::Shutdown();
    SagaEngine::Core::Log::UninstallCrashHandler();

    int kept = 0;
    std::filesystem::path newest;
    for (const auto& file : FilesWithExtension(logs, ".log"))
    {
        const std::string name = file.filename().string();
        if (name.rfind("saga-prune.", 0) != 0) continue;
        ++kept;
        if (ReadAll(file).find("written to the new log") != std::string::npos) newest = file;
    }
    EXPECT_EQ(kept, 10);
    EXPECT_FALSE(std::filesystem::exists(logs / "saga-prune.1.100.log"));
    EXPECT_FALSE(std::filesystem::exists(logs / "saga-prune.2.100.log"));
    EXPECT_FALSE(std::filesystem::exists(logs / "saga-prune.3.100.log"));
    EXPECT_TRUE(std::filesystem::exists(logs / "saga-prune.12.100.log"));
    EXPECT_TRUE(std::filesystem::exists(other));
    ASSERT_FALSE(newest.empty());
    EXPECT_NE(ReadAll(newest).find("saga-prune started, process"), std::string::npos);

    std::filesystem::remove_all(root);
}

#ifndef _WIN32
TEST(ProductProcessTests, CrashDumpRespectsSmallByteLimit)
{
    const auto root = FreshDirectory("saga-crash-size-limit");
    EXPECT_EXIT(
        {
            SagaEngine::Core::Log::CrashHandlerConfig config;
            config.dumpDirectory = root.string();
            config.fileStem = "limited";
            config.maxDumpBytes = 32;
            if (!SagaEngine::Core::Log::InstallCrashHandler(config)) std::_Exit(1);
            std::abort();
        },
        ::testing::KilledBySignal(SIGABRT), "");
    const auto reports = FilesWithExtension(root, ".txt");
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_EQ(std::filesystem::file_size(reports.front()), 32u);
    std::filesystem::remove_all(root);
}
#endif

TEST(ProductProcessTests, ACrashLeavesAReportWithTheStackAndTheLog)
{
    const auto root = FreshDirectory("saga-crash-end-to-end-test");
    StateFolder state(root);

#ifdef _WIN32
    const auto expectedExit = ::testing::ExitedWithCode(3);
#else
    const auto expectedExit = ::testing::KilledBySignal(SIGABRT);
#endif
    EXPECT_EXIT(
        {
            SagaEngine::Core::PrepareProductProcess("saga-crash-test");
            SagaEngine::Core::Log::Logf(SagaEngine::Core::Log::Level::Info, "editor",
                                        "Opening the door scene");
            std::abort();
        },
        expectedExit, "");

    const auto reports = SagaEngine::Core::UnseenCrashReports(SagaEngine::Core::CrashReportDirectory());
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_EQ(reports.front().filename().string().rfind("saga-crash-test.", 0), 0u);
    const std::string summary = ReadAll(reports.front());
    EXPECT_NE(summary.find("log="), std::string::npos);
#ifdef _WIN32
    EXPECT_NE(summary.find("  #00 "), std::string::npos);
    EXPECT_NE(summary.find("+0x"), std::string::npos);
#elif (defined(__linux__) || defined(__APPLE__)) && (defined(__x86_64__) || defined(__aarch64__))
    const auto frame = summary.find("  #00 pc=0x");
    ASSERT_NE(frame, std::string::npos);
    EXPECT_NE(std::strtoull(summary.c_str() + frame + 11, nullptr, 16), 0ull);
#endif

    const std::string full = SagaEngine::Core::AttachLogTailToCrashReport(reports.front());
    EXPECT_NE(full.find("--- Last lines of the log ---"), std::string::npos);
    EXPECT_NE(full.find("saga-crash-test started, process"), std::string::npos);
    EXPECT_NE(full.find("Opening the door scene"), std::string::npos);

    std::filesystem::remove_all(root);
}
