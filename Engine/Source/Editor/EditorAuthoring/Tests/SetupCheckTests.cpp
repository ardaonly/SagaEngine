// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Play/SetupCheck.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <string>

using namespace SagaEditor;

namespace
{
namespace fs = std::filesystem;

fs::path TempRoot(const std::string& name)
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    // The Turkish dotted I, as in the user folder that once broke projects.
    auto folder = fs::path(u8"saga-setup-check-EM\u0130R-");
    folder += name + "-" + std::to_string(stamp);
    return fs::temp_directory_path() / folder;
}
} // namespace

TEST(SetupCheckTests, AMissingInstallStopsAtTheToolsAndCreatesNothing)
{
    const auto root = TempRoot("missing");
    SetupCheckRequest request;
    request.productExecutable = root / "bin" / "Saga";
    request.runtimeExecutable = root / "bin" / "SagaRuntime";
    request.projectsFolder = root / "Saga Projects";

    const auto report = CheckSetup(request);

    ASSERT_EQ(report.steps.size(), 5u);
    EXPECT_EQ(report.steps[0].id, "text");
    EXPECT_TRUE(report.steps[0].passed);
    EXPECT_EQ(report.steps[1].id, "tools");
    EXPECT_FALSE(report.steps[1].passed);
    EXPECT_FALSE(report.steps[1].problems.empty());
    EXPECT_FALSE(report.steps[1].fix.empty());
    for (std::size_t i = 2; i < report.steps.size(); ++i)
        EXPECT_TRUE(report.steps[i].skipped) << report.steps[i].id;
    EXPECT_FALSE(report.Clean());
    EXPECT_FALSE(fs::exists(request.projectsFolder));

    const auto text = report.ToText();
    EXPECT_NE(text.find("x Installed tools"), std::string::npos) << text;
    EXPECT_NE(text.find("What to do: "), std::string::npos) << text;
    EXPECT_NE(text.find("Saga is not ready yet."), std::string::npos) << text;

    const auto json = nlohmann::json::parse(report.ToJson());
    EXPECT_EQ(json["tool"], "saga-setup-check");
    EXPECT_FALSE(json["ready"].get<bool>());
    EXPECT_EQ(json["steps"].size(), 5u);
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

TEST(SetupCheckTests, AReportWhereEveryStepPassedIsReady)
{
    SetupCheckReport report;
    for (const char* id : {"text", "tools", "folder", "create", "play"})
    {
        SetupCheckStep step;
        step.id = id;
        step.title = id;
        step.passed = true;
        report.steps.push_back(step);
    }
    EXPECT_TRUE(report.Clean());
    EXPECT_NE(report.ToText().find("Saga is ready"), std::string::npos);
    EXPECT_FALSE(SetupCheckReport{}.Clean());
}

TEST(SetupCheckTests, ProjectsGoToSagaProjectsInTheUserFolder)
{
    const auto folder = DefaultProjectsFolder();
    ASSERT_FALSE(folder.empty());
    EXPECT_EQ(folder.filename(), "Saga Projects");
    EXPECT_TRUE(folder.is_absolute());
}
