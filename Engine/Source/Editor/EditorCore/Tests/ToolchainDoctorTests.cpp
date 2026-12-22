// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Diagnostics/ToolchainDoctor.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>

namespace
{
namespace fs = std::filesystem;
using namespace SagaEditor;
using Json = nlohmann::json;
using Id = ManagedToolId;
using Level = EditorDiagnosticSeverity;

void Write(const fs::path& file, const std::string& data = "fixture")
{
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    ASSERT_TRUE(out << data);
}

auto Inventory(const fs::path& root)
{
    std::map<fs::path, std::pair<std::string, fs::file_time_type>> files;
    for (const auto& entry : fs::recursive_directory_iterator(root))
    {
        std::error_code error;
        const auto bytes = entry.is_directory() ? "" : ReadDocumentBytes(entry.path(), error);
        EXPECT_FALSE(error);
        files.emplace(entry.path(), std::make_pair(bytes,
            entry.is_directory() ? fs::file_time_type{} : fs::last_write_time(entry.path())));
    }
    return files;
}

bool Has(const EnvironmentHealth& health, std::string_view component, std::string_view code)
{
    return std::any_of(health.checks.begin(), health.checks.end(), [&](const auto& check)
    {
        return check.component == component && check.code == code;
    });
}

class ToolchainDoctorTests : public ::testing::Test
{
protected:
    fs::path root;
    EditorToolchainPaths paths;

    ManagedToolDescriptor Tool(Id id) const
    {
        return ManagedToolRuntime(paths.managedRuntime).Resolve(id);
    }

    void SetUp() override
    {
        root = fs::temp_directory_path() / ("saga doctor private " +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        ASSERT_TRUE(fs::create_directory(root));
        paths.managedRuntime.testStage = root;
        paths.engineRoot = paths.productRoot = root;
        paths.runtimeBridge = root / "Engine/Managed/SagaScript.RuntimeBridge/SagaScript.RuntimeBridge.dll";
        paths.starterArenaSeed = root / "samples/StarterArena";
        paths.emptyProjectSeed = root / "samples/EmptyProject";
        Write(paths.runtimeBridge);
        Write(paths.starterArenaSeed / "StarterArena.sagaproj");
        Write(paths.emptyProjectSeed / "EmptyProject.sagaproj");
        Write(root / "Engine/Distribution/Packages/sample/package.json");
        Write(root / "bin/Saga");

        const auto descriptor = Tool(Id::ProjectKit);
        fs::copy_file(fs::path(SAGA_BUILD_ROOT) / "generated/managed-tool-runtime.json",
                      descriptor.manifest);
        const auto manifest = Json::parse(std::ifstream(descriptor.manifest));
        Write(descriptor.host, "#!/bin/sh\ntouch \"$0.launched\"\nexit 1\n");
        fs::permissions(descriptor.host, fs::perms::owner_exec, fs::perm_options::add);
        const auto fxr = descriptor.runtimeRoot / "host/fxr" / descriptor.runtimeVersion;
        const auto shared = descriptor.runtimeRoot / "shared" /
            descriptor.framework / descriptor.runtimeVersion;
#ifdef _WIN32
        Write(fxr / "hostfxr.dll");
        Write(shared / "coreclr.dll");
#elif defined(__APPLE__)
        Write(fxr / "libhostfxr.dylib");
        Write(shared / "libcoreclr.dylib");
#else
        Write(fxr / "libhostfxr.so");
        Write(shared / "libcoreclr.so");
#endif
        Write(shared / "System.Private.CoreLib.dll");
        for (const auto id : {Id::ProjectKit, Id::Script, Id::Packager})
        {
            const auto tool = Tool(id);
            Write(tool.dll);
            Json config;
            config["runtimeOptions"]["tfm"] = manifest.at("targetFramework");
            config["runtimeOptions"]["framework"] = {
                {"name", tool.framework}, {"version", tool.minimumVersion}};
            Write(tool.runtimeConfig, config.dump());
            Json deps;
            deps["runtimeTarget"]["name"] = "fixture";
            auto& target = deps["targets"]["fixture"];
            target[std::string(ManagedToolName(id)) + "/1"]["runtime"]
                [tool.dll.filename().string()] = Json::object();
            target["shared/1"]["runtime"]["lib/net/SagaProjectKit.Core.dll"] = Json::object();
            Write(tool.deps, deps.dump());
            Write(tool.toolRoot / "SagaProjectKit.Core.dll");
        }
    }

    void TearDown() override
    {
        if (!root.empty()) fs::remove_all(root);
    }
};

TEST_F(ToolchainDoctorTests, StableReadOnlyReportDoesNotRunHostOrDisclosePaths)
{
    const auto before = Inventory(root);
    const auto health = InspectToolchain(paths);
    ASSERT_EQ(health.Severity(), Level::Info) << health.ToText();
    EXPECT_EQ(health.ToJson(), InspectToolchain(paths).ToJson());
    EXPECT_EQ(before, Inventory(root));
    const auto report = Json::parse(health.ToJson());
    EXPECT_EQ(report.at("schemaVersion"), 1);
    EXPECT_EQ(report.at("scope"), "static");
    EXPECT_EQ(report.at("resolution"), "test");
    EXPECT_EQ(report.at("status"), "pass");
    EXPECT_EQ(report.at("checks").size(), 8U);
    EXPECT_EQ(health.ToText().find("saga doctor private"), std::string::npos);
    EXPECT_EQ(health.ToJson().find("saga doctor private"), std::string::npos);
}

TEST_F(ToolchainDoctorTests, UsesInstalledLayoutAndPrivateHost)
{
    paths.managedRuntime.testStage.clear();
    paths.managedRuntime.productExecutable = root / "bin/Saga";
    const auto health = InspectToolchain(paths);
    EXPECT_EQ(health.resolution, ManagedToolResolutionMode::Installed);
    EXPECT_EQ(health.Severity(), Level::Info) << health.ToText();
}

TEST_F(ToolchainDoctorTests, PreservesPreflightErrorsAndContinuesAcrossTools)
{
    fs::remove(Tool(Id::ProjectKit).dll);
    Write(Tool(Id::Script).runtimeConfig, "{secret-value");
    fs::remove(paths.runtimeBridge);
    const auto health = InspectToolchain(paths);
    EXPECT_EQ(health.Severity(), Level::Error);
    EXPECT_TRUE(Has(health, "sagaproject", "Product.Toolchain.ToolMissing")) << health.ToText();
    EXPECT_TRUE(Has(health, "sagascript", "Product.Toolchain.ToolMetadataMissing")) << health.ToText();
    EXPECT_TRUE(Has(health, "sagapack", "Product.Toolchain.PreflightPassed")) << health.ToText();
    EXPECT_TRUE(Has(health, "bridge", "Project.Toolchain.RuntimeBridgeMissing")) << health.ToText();
    EXPECT_EQ(health.ToJson().find("secret-value"), std::string::npos);
}

TEST_F(ToolchainDoctorTests, AttributesMalformedManifestToTheActualFile)
{
    const auto tool = Tool(Id::Script);
    Write(tool.manifest, "{bad-manifest");
    const auto preflight = ManagedToolRuntime(paths.managedRuntime).PrepareInvocation(Id::Script, {});
    ASSERT_FALSE(preflight.Ready());
    ASSERT_EQ(preflight.diagnostics.size(), 1U);
    EXPECT_EQ(preflight.diagnostics.front().path, tool.manifest);
    const auto health = InspectToolchain(paths);
    EXPECT_TRUE(Has(health, "sagascript", "Product.Toolchain.ToolMetadataMissing"));
    EXPECT_EQ(health.ToJson().find("bad-manifest"), std::string::npos);
}

TEST_F(ToolchainDoctorTests, EmptyFrameworkDirectoryDoesNotPass)
{
    const auto tool = Tool(Id::Script);
    fs::remove(tool.runtimeRoot / "shared" / tool.framework /
               tool.runtimeVersion / "System.Private.CoreLib.dll");
    EXPECT_TRUE(Has(InspectToolchain(paths), "runtime", "Product.Toolchain.RuntimeCorrupt"));
}

TEST_F(ToolchainDoctorTests, DetectsMissingDependencyAndRechecksWithoutCaching)
{
    const auto dll = Tool(Id::Script).toolRoot / "SagaProjectKit.Core.dll";
    fs::remove(dll);
    const auto health = InspectToolchain(paths);
    EXPECT_TRUE(Has(health, "sagascript", "Product.Toolchain.DependencyMissing")) << health.ToText();
    EXPECT_TRUE(Has(health, "sagapack", "Product.Toolchain.PreflightPassed")) << health.ToText();
    Write(dll);
    EXPECT_EQ(InspectToolchain(paths).Severity(), Level::Info);
}

TEST_F(ToolchainDoctorTests, RejectsMalformedWrongAndEscapingDependencyEntries)
{
    const auto file = Tool(Id::Packager).deps;
    auto deps = Json::parse(std::ifstream(file));
    auto& assets = deps["targets"]["fixture"]["sagapack/1"]["runtime"];
    assets["../sagapack.dll"] = Json::object();
    for (const auto& bytes : {deps.dump(), std::string("{"), std::string("{}"),
            std::string(R"({"runtimeTarget":{"name":"x"},"targets":{"x":{}}})")})
    {
        Write(file, bytes);
        EXPECT_TRUE(Has(InspectToolchain(paths), "sagapack",
                        "Product.Toolchain.DependenciesInvalid"));
    }
}

TEST_F(ToolchainDoctorTests, RejectsDanglingDependencyEvenWhenEntryDllExists)
{
    const auto file = Tool(Id::Script).deps;
    auto json = Json::parse(std::ifstream(file));
    json["targets"]["fixture"]["sagascript/1"]["dependencies"]["omitted"] = "1";
    Write(file, json.dump());
    EXPECT_TRUE(Has(InspectToolchain(paths), "sagascript", "Product.Toolchain.DependenciesInvalid"));
}

TEST_F(ToolchainDoctorTests, ReportsAnSdkInsideThePrivateRuntime)
{
    fs::create_directory(Tool(Id::Script).runtimeRoot / "sdk");
    EXPECT_TRUE(Has(InspectToolchain(paths), "runtime",
                    "Product.Toolchain.UnexpectedRuntimePayload"));
}

TEST_F(ToolchainDoctorTests, RetainsInventoryAndRuntimePinFailures)
{
    paths.managedRuntime.expectedInventory.emplace("missing.dll", "wrong");
    EXPECT_TRUE(Has(InspectToolchain(paths), "sagascript", "Product.Toolchain.InventoryMismatch"));
    paths.managedRuntime.expectedInventory.clear();
    const auto manifest = Tool(Id::Script).manifest;
    auto json = Json::parse(std::ifstream(manifest));
    json["rid"] = "other-rid";
    Write(manifest, json.dump());
    EXPECT_TRUE(Has(InspectToolchain(paths), "sagaproject", "Product.Toolchain.RuntimeIncompatible"));
}

TEST_F(ToolchainDoctorTests, RejectsMissingHostAndUnreadableBridgeIndependently)
{
    fs::remove(Tool(Id::Script).host);
    Write(paths.runtimeBridge, "");
    paths.engineRoot.clear();
    const auto health = InspectToolchain(paths);
    EXPECT_TRUE(Has(health, "sagapack", "Product.Toolchain.RuntimeMissing")) << health.ToText();
    EXPECT_TRUE(Has(health, "bridge", "Project.Toolchain.RuntimeBridgeMissing")) << health.ToText();
    EXPECT_TRUE(Has(health, "distribution", "Project.Toolchain.EngineDistributionMissing")) << health.ToText();
}

TEST_F(ToolchainDoctorTests, SeparatesTemplateAndMixedRootWarningsFromErrors)
{
    fs::remove(paths.emptyProjectSeed / "EmptyProject.sagaproj");
    paths.productRoot = root / "bin";
    const auto health = InspectToolchain(paths);
    EXPECT_TRUE(Has(health, "EmptyProject", "Project.Template.SeedMissing")) << health.ToText();
    EXPECT_TRUE(Has(health, "source", "Product.Toolchain.MixedRoots")) << health.ToText();
    EXPECT_EQ(health.Severity(), Level::Warning);
    EXPECT_EQ(Json::parse(health.ToJson()).at("status"), "warning");
}
} // namespace
