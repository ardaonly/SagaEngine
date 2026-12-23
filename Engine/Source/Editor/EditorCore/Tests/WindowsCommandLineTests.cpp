// SPDX-License-Identifier: MPL-2.0
//
// Play in the downloaded Saga stopped because an empty argument to the
// packager vanished on Windows and every argument after it moved up one place.
// These tests pin the quoting rules; on Windows they also read the line back
// the way the child process does.

#include "SagaEditor/Processes/WindowsCommandLine.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#ifdef _MSC_VER
#pragma comment(lib, "shell32.lib")
#endif
#endif

namespace
{
using SagaEditor::BuildWindowsCommandLine;
using SagaEditor::QuoteWindowsCommandLineArgument;

#ifdef _WIN32
std::vector<std::string> ReadBack(const std::string& commandLine)
{
    const int wideSize = MultiByteToWideChar(CP_UTF8, 0, commandLine.c_str(), -1, nullptr, 0);
    std::wstring wide(static_cast<std::size_t>(wideSize), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, commandLine.c_str(), -1, wide.data(), wideSize);
    int count = 0;
    LPWSTR* parsed = CommandLineToArgvW(wide.c_str(), &count);
    std::vector<std::string> arguments;
    for (int i = 1; i < count; ++i)
    {
        const int size = WideCharToMultiByte(CP_UTF8, 0, parsed[i], -1, nullptr, 0, nullptr, nullptr);
        std::string value(static_cast<std::size_t>(size), '\0');
        WideCharToMultiByte(CP_UTF8, 0, parsed[i], -1, value.data(), size, nullptr, nullptr);
        value.resize(value.size() - 1);
        arguments.push_back(value);
    }
    LocalFree(parsed);
    return arguments;
}
#endif
} // namespace

TEST(WindowsCommandLineTests, PlainArgumentsStayAsTheyAre)
{
    EXPECT_EQ(QuoteWindowsCommandLineArgument("lock-verify"), "lock-verify");
    EXPECT_EQ(QuoteWindowsCommandLineArgument(R"(C:\Saga\bin\sagapack.dll)"), R"(C:\Saga\bin\sagapack.dll)");
}

TEST(WindowsCommandLineTests, EmptyArgumentKeepsItsPlace)
{
    EXPECT_EQ(QuoteWindowsCommandLineArgument(""), R"("")");
    EXPECT_EQ(BuildWindowsCommandLine("sagapack", {"--runtime-bridge", "", "--out", "report.json"}),
              R"(sagapack --runtime-bridge "" --out report.json)");
}

TEST(WindowsCommandLineTests, PathsWithSpacesAndATrailingBackslashKeepTheClosingQuote)
{
    EXPECT_EQ(QuoteWindowsCommandLineArgument(R"(C:\Users\arda\Desktop\SagaEngine 0.0.12)"),
              R"("C:\Users\arda\Desktop\SagaEngine 0.0.12")");
    EXPECT_EQ(QuoteWindowsCommandLineArgument(R"(C:\Program Files\Saga\)"),
              R"("C:\Program Files\Saga\\")");
}

TEST(WindowsCommandLineTests, QuotesInsideAnArgumentAreEscaped)
{
    EXPECT_EQ(QuoteWindowsCommandLineArgument(R"(say "hi")"), R"("say \"hi\"")");
    EXPECT_EQ(QuoteWindowsCommandLineArgument(R"(a\"b)"), R"("a\\\"b")");
}

#ifdef _WIN32
TEST(WindowsCommandLineTests, TheChildReadsBackEveryArgumentUnchanged)
{
    const std::vector<std::string> arguments = {
        "lock-verify", "", R"(C:\Program Files\Saga\)", R"(C:\Users\arda\Desktop\SagaEngine 0.0.12)",
        R"(say "hi")", R"(a\"b)", R"(trailing\\)", "tab\there", "--out", "report.json"};
    EXPECT_EQ(ReadBack(BuildWindowsCommandLine(R"(C:\Program Files\Saga\bin\dotnet.exe)", arguments)),
              arguments);
}
#endif
