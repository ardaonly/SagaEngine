// SPDX-License-Identifier: MPL-2.0
/// @file SamplePackageGenerationEnvironment.cpp
/// @brief Makes the in-place sample package generations current before tests.

#include "TestSourceRoot.h"

#include "SagaEditor/Processes/ManagedToolRuntime.h"
#include "SagaEditor/Scripting/ScriptAnalysisCoordinator.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <string>

namespace
{
/// Several authoring tests open the tracked samples in place. Their selected
/// package generation lives in ignored `Build/` state, so it is absent in a
/// fresh checkout and stale after the tracked lock or engine distribution
/// changes. Generated state is never a fixture: refresh it from the tracked
/// lock with the same private packager the product uses.
class SamplePackageGenerationEnvironment final : public testing::Environment
{
public:
    void SetUp() override
    {
        const auto toolchain = SagaEditor::DiscoverScriptAnalysisToolchain();
        for (const auto& directory : std::filesystem::directory_iterator(TestSourceRoot() / "Samples"))
        {
            const auto& root = directory.path();
            if (!directory.is_directory() || !std::filesystem::is_regular_file(root / "SagaPackage.lock"))
                continue;
            const auto sample = root.filename().string();
            std::filesystem::path manifest;
            for (const auto& entry : std::filesystem::directory_iterator(root))
            {
                if (!entry.is_regular_file() || entry.path().extension() != ".sagaproj") continue;
                ASSERT_TRUE(manifest.empty()) << "Ambiguous sample project in " << root;
                manifest = entry.path();
            }
            ASSERT_FALSE(manifest.empty()) << "Missing sample project in " << root;
            const auto report = std::filesystem::path(SAGA_BUILD_ROOT) /
                "reports/sample-generations" / (sample + ".json");
            std::error_code error;
            std::filesystem::create_directories(report.parent_path(), error);
            SagaEditor::ToolProcessRequest request;
            request.timeout = std::chrono::seconds(120);
            const auto refreshed =
                SagaEditor::ManagedToolRuntime(toolchain.managedRuntime).Run(
                    SagaEditor::ManagedToolId::Packager,
                    {"generation-refresh", "--project",
                     manifest.string(),
                     "--engine-root", toolchain.engineRoot.string(),
                     "--lock", (root / "SagaPackage.lock").string(),
                     "--generated-out", (root / "Build/Packages").string(),
                     "--runtime-bridge", toolchain.runtimeBridge.string(),
                     "--out", report.string()},
                    std::move(request));
            ASSERT_TRUE(refreshed.Succeeded())
                << sample << " package generation refresh failed: "
                << refreshed.process.diagnosticCode << ": "
                << refreshed.process.diagnosticMessage << '\n'
                << refreshed.process.standardError;
        }
    }
};

const testing::Environment* const kSamplePackageGenerations =
    testing::AddGlobalTestEnvironment(new SamplePackageGenerationEnvironment);
}
