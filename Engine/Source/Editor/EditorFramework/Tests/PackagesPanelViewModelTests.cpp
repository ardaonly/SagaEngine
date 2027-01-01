// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Packages/PackageAuthoring.h"
#include "SagaEditor/Packages/PackagesPanelViewModel.h"

#include <gtest/gtest.h>

namespace
{
const char* Inspection = R"({
  "schemaVersion":1,"status":"Passed","offline":true,
  "graphHash":"sha256:graph","generationId":"generation",
  "modules":[
    {"packageId":"challenge","version":"1","module":"core","enabled":true,
     "runtimeReadiness":"Ready","artifactKinds":["apiSurface"],
     "apiSurfaces":["challenge/core"],"blocksSurfaces":["challenge/core"],
     "capabilities":["Gameplay"],"license":"MPL-2.0",
     "trust":"TrustedEngineDistribution","origin":"built-in","offline":true},
    {"packageId":"challenge","version":"1","module":"instrumentation","enabled":false,
     "runtimeReadiness":"Ready","artifactKinds":["apiSurface"],
     "apiSurfaces":["challenge/instrumentation"],"blocksSurfaces":[],
     "previewBlockApiIds":["Stats.Reset","Stats.Record","Stats.Record"],
     "capabilities":["DevelopmentDiagnostics"],"license":"MPL-2.0",
     "trust":"TrustedEngineDistribution","origin":"built-in","offline":true}
  ]})";
}

TEST(PackagesPanelViewModelTests, ProjectsVerifiedRowsAndReadinessActions)
{
    SagaEditor::PackageStateCatalog catalog;
    std::string diagnostic;
    ASSERT_TRUE(catalog.LoadInspection(Inspection, diagnostic)) << diagnostic;
    SagaEditor::ProjectReadinessSession readiness;
    SagaEditor::PackagesPanelViewModel model;
    EXPECT_TRUE(model.Refresh(catalog, readiness));
    EXPECT_FALSE(model.Refresh(catalog, readiness));
    ASSERT_EQ(model.Rows().size(), 2);
    EXPECT_EQ(model.Rows()[0].state, "Enabled");
    EXPECT_TRUE(model.Rows()[0].canDisable);
    EXPECT_EQ(model.Rows()[1].state, "Available");
    EXPECT_TRUE(model.Rows()[1].canEnable);
    EXPECT_EQ(model.Rows()[1].capabilities, "DevelopmentDiagnostics");
    EXPECT_TRUE(model.Rows()[0].enabled);
    EXPECT_TRUE(model.Rows()[0].previewBlockApiIds.empty());
    EXPECT_FALSE(model.Rows()[1].enabled);
    EXPECT_EQ(model.Rows()[1].previewBlockApiIds,
        (std::vector<std::string>{"Stats.Record", "Stats.Reset"}));
    EXPECT_TRUE(catalog.Modules()[1].blocksSurfaces.empty());

    readiness.SetToolingOutOfDate(true);
    EXPECT_TRUE(model.Refresh(catalog, readiness));
    EXPECT_FALSE(model.Refresh(catalog, readiness));
    EXPECT_TRUE(model.BusyOrUnavailable());
    EXPECT_FALSE(model.Rows()[0].canDisable);
    EXPECT_FALSE(model.Rows()[1].canEnable);
}

TEST(PackagesPanelViewModelTests, RefreshesPreviewAndProtectsTheManagedReference)
{
    SagaEditor::PackageStateCatalog catalog;
    SagaEditor::ProjectReadinessSession readiness;
    SagaEditor::PackagesPanelViewModel model;
    std::string diagnostic;
    std::string bytes = Inspection;
    const std::string artifact = R"("apiSurface")";
    bytes.replace(bytes.find(artifact), artifact.size(), R"("managedReference")");
    ASSERT_TRUE(catalog.LoadInspection(bytes, diagnostic)) << diagnostic;
    ASSERT_TRUE(model.Refresh(catalog, readiness));
    ASSERT_EQ(model.Rows().size(), 2U);
    EXPECT_TRUE(model.Rows()[0].required);
    EXPECT_FALSE(model.Rows()[0].canDisable);
    bytes.replace(bytes.find("Stats.Reset"), 11, "Stats.Save");
    ASSERT_TRUE(catalog.LoadInspection(bytes, diagnostic)) << diagnostic;
    EXPECT_TRUE(model.Refresh(catalog, readiness));
    EXPECT_FALSE(model.Refresh(catalog, readiness));
    EXPECT_EQ(model.Rows()[1].previewBlockApiIds.back(), "Stats.Save");
}

TEST(PackagesPanelViewModelTests, APackageAnotherBuildsOnStaysWithIt)
{
    SagaEditor::PackageStateCatalog catalog;
    SagaEditor::ProjectReadinessSession readiness;
    SagaEditor::PackagesPanelViewModel model;
    std::string diagnostic;
    const std::string report = R"({
      "schemaVersion":1,"status":"Passed","offline":true,
      "graphHash":"graph","generationId":"generation",
      "modules":[
        {"packageId":"com.saga.math","version":"1","module":"math.lowlevel","enabled":true,
         "requiredBy":["com.saga.tween","com.saga.camera","com.saga.tween"],
         "runtimeReadiness":"RuntimeBacked","artifactKinds":["apiSurface"],
         "apiSurfaces":["math/low"],"blocksSurfaces":[],"capabilities":[],"license":"MPL-2.0",
         "trust":"TrustedEngineDistribution","origin":"built-in","offline":true},
        {"packageId":"com.saga.tween","version":"1","module":"tween.highlevel","enabled":true,
         "dependsOn":["com.saga.math"],
         "runtimeReadiness":"RuntimeBacked","artifactKinds":["apiSurface"],
         "apiSurfaces":["tween/high"],"blocksSurfaces":[],"capabilities":[],"license":"MPL-2.0",
         "trust":"TrustedEngineDistribution","origin":"built-in","offline":true}]
    })";
    ASSERT_TRUE(catalog.LoadInspection(report, diagnostic)) << diagnostic;
    ASSERT_TRUE(model.Refresh(catalog, readiness));
    ASSERT_EQ(model.Rows().size(), 2U);
    const auto& math = model.Rows()[0];
    EXPECT_EQ(math.requiredBy, (std::vector<std::string>{"com.saga.camera", "com.saga.tween"}));
    EXPECT_TRUE(math.enabled);
    EXPECT_FALSE(math.canDisable);
    const auto& tween = model.Rows()[1];
    EXPECT_EQ(tween.dependsOn, (std::vector<std::string>{"com.saga.math"}));
    EXPECT_TRUE(tween.requiredBy.empty());
    EXPECT_TRUE(tween.canDisable);
}

TEST(PackagesPanelViewModelTests, RequiresVerifiedLocalDataAndIdleReadiness)
{
    SagaEditor::PackageStateCatalog catalog;
    SagaEditor::ProjectReadinessSession readiness;
    SagaEditor::PackagesPanelViewModel model;
    std::string diagnostic;
    std::string report = R"({
      "schemaVersion":1,"status":"Passed","offline":true,
      "graphHash":"graph","generationId":"generation",
      "modules":[{"packageId":"org.example.data","version":"1.0.0","module":"jump",
         "enabled":false,"runtimeReadiness":"DataOnly","artifactKinds":["localData"],
         "apiSurfaces":[],"blocksSurfaces":[],"capabilities":[],"license":"MIT",
         "trust":"ProjectLocalData","origin":"local:Packages/org.example.data","offline":true}]
    })";
    ASSERT_TRUE(catalog.LoadInspection(report, diagnostic)) << diagnostic;
    ASSERT_TRUE(model.Refresh(catalog, readiness));
    ASSERT_EQ(model.Rows().size(), 1U);
    EXPECT_FALSE(model.Rows()[0].canEnable);
    report.insert(report.find(R"("trust")"),
        R"("localSourceHash":"sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",)");
    ASSERT_TRUE(catalog.LoadInspection(report, diagnostic)) << diagnostic;
    ASSERT_TRUE(model.Refresh(catalog, readiness));
    EXPECT_TRUE(model.Rows()[0].canEnable);
    EXPECT_FALSE(model.Rows()[0].canDisable);
    report.replace(report.find("false"), 5, "true");
    ASSERT_TRUE(catalog.LoadInspection(report, diagnostic)) << diagnostic;
    ASSERT_TRUE(model.Refresh(catalog, readiness));
    EXPECT_TRUE(model.Rows()[0].canDisable);
    readiness.SetDirty(true);
    EXPECT_TRUE(model.Refresh(catalog, readiness));
    EXPECT_FALSE(model.Rows()[0].canDisable);
    report.replace(report.find("localData"), 9, "managedReference");
    EXPECT_FALSE(catalog.LoadInspection(report, diagnostic));
    EXPECT_TRUE(catalog.Modules().empty());
}

TEST(PackagesPanelViewModelTests, GroupsEachPackageUnderItsEasyModuleWithLowLevelBelow)
{
    SagaEditor::PackageStateCatalog catalog;
    std::string diagnostic;
    const auto module = [](const char* package, const char* name, const char* trust)
    {
        return std::string(R"({"packageId":")") + package + R"(","version":"1","module":")" + name +
            R"(","enabled":false,"runtimeReadiness":")" +
            (std::string(trust) == "ProjectLocalData" ? "DataOnly" : "Ready") + R"(","artifactKinds":[")" +
            (std::string(trust) == "ProjectLocalData" ? "localData" : "apiSurface") +
            R"("],"apiSurfaces":[],"blocksSurfaces":[],"capabilities":[],"license":"MIT","trust":")" + trust +
            R"(","origin":")" +
            (std::string(trust) == "ProjectLocalData" ? "local:Packages/" + std::string(package) : "built-in") +
            R"(","offline":true,"localSourceHash":")" +
            (std::string(trust) == "ProjectLocalData" ? "sha256:" + std::string(64, 'a') : std::string()) + R"("})";
    };
    const std::string bytes = R"({"schemaVersion":1,"status":"Passed","offline":true,"graphHash":"sha256:g",
        "generationId":"g","modules":[)" +
        module("com.saga.physics", "physics.lowlevel", "TrustedEngineDistribution") + "," +
        module("com.saga.physics", "physics.highlevel", "TrustedEngineDistribution") + "," +
        module("challenge", "collectibles.instrumentation", "TrustedEngineDistribution") + "," +
        module("challenge", "collectibles.lowlevel", "TrustedEngineDistribution") + "," +
        module("challenge", "core.highlevel", "TrustedEngineDistribution") + "," +
        module("solo", "only.lowlevel", "TrustedEngineDistribution") + "," +
        module("org.example.data", "player", "ProjectLocalData") + "," +
        module("org.example.data", "vehicle", "ProjectLocalData") + "]}";
    ASSERT_TRUE(catalog.LoadInspection(bytes, diagnostic)) << diagnostic;
    SagaEditor::ProjectReadinessSession readiness;
    SagaEditor::PackagesPanelViewModel model;
    ASSERT_TRUE(model.Refresh(catalog, readiness));
    const auto& rows = model.Rows();
    const auto& entries = model.Entries();
    ASSERT_EQ(entries.size(), 5U) << "one entry a package; project data keeps each data set";
    const auto moduleOf = [&](std::size_t row) { return rows[row].module; };
    EXPECT_EQ(entries[0].packageId, "challenge");
    EXPECT_EQ(moduleOf(entries[0].face), "core.highlevel");
    ASSERT_EQ(entries[0].deeper.size(), 2U);
    EXPECT_EQ(moduleOf(entries[0].deeper[0]), "collectibles.lowlevel") << "low level comes first";
    EXPECT_EQ(moduleOf(entries[0].deeper[1]), "collectibles.instrumentation");
    EXPECT_EQ(entries[1].packageId, "com.saga.physics");
    EXPECT_EQ(moduleOf(entries[1].face), "physics.highlevel");
    ASSERT_EQ(entries[1].deeper.size(), 1U);
    EXPECT_EQ(moduleOf(entries[1].deeper[0]), "physics.lowlevel");
    EXPECT_EQ(moduleOf(entries[2].face), "player");
    EXPECT_EQ(moduleOf(entries[3].face), "vehicle");
    EXPECT_TRUE(entries[2].deeper.empty());
    EXPECT_EQ(moduleOf(entries[4].face), "only.lowlevel") << "a package with only low level still shows";
    EXPECT_TRUE(entries[4].deeper.empty());
    EXPECT_TRUE(SagaEditor::PackagesPanelViewModel::IsLowLevel("net.lowlevel"));
    EXPECT_FALSE(SagaEditor::PackagesPanelViewModel::IsLowLevel("net.highlevel"));
    EXPECT_FALSE(SagaEditor::PackagesPanelViewModel::IsLowLevel("slowlevel"));
}

TEST(PackagesPanelViewModelTests, CodePackagesGroupByTheirLevelAndGameBasicsStaysOut)
{
    SagaEditor::PackageStateCatalog catalog;
    std::string diagnostic;
    const auto code = [](const char* name, const char* level, bool enabled)
    {
        return std::string(R"({"packageId":"org.example.dialog","version":"1.0.0","module":")") + name +
            R"(","enabled":)" + (enabled ? "true" : "false") +
            R"(,"runtimeReadiness":"SourceBacked","artifactKinds":["managedSource"],"apiSurfaces":[],)"
            R"("blocksSurfaces":[],"capabilities":["files"],"license":"MIT","trust":"ProjectLocalCode",)"
            R"("origin":"local:Packages/org.example.dialog","offline":true,"localSourceHash":"sha256:)" +
            std::string(64, 'b') + R"(","level":")" + level + R"(","namespace":"Dialog","displayName":"Dialog",)"
            R"json("description":"Show conversations.","example":"Talk.Greet(\"Sam\")"})json";
    };
    const std::string foundation = R"({"packageId":"com.saga.gameplay.foundation","version":"0.0.11",)"
        R"("module":"gameplay.highlevel","enabled":true,"runtimeReadiness":"ContractOnly",)"
        R"("artifactKinds":["apiSurface","managedReference"],"apiSurfaces":[],"blocksSurfaces":[],)"
        R"("capabilities":[],"license":"MPL-2.0","trust":"TrustedEngineDistribution","origin":"built-in",)"
        R"("offline":true,"commands":57})";
    // A code package may name its modules freely; its level decides the face.
    const std::string bytes = R"({"schemaVersion":1,"status":"Passed","offline":true,"graphHash":"sha256:g",
        "generationId":"g","modules":[)" + code("dialog.core", "high", true) + "," +
        code("dialog.buffers", "low", false) + "," + foundation + "]}";
    ASSERT_TRUE(catalog.LoadInspection(bytes, diagnostic)) << diagnostic;
    const auto* row = catalog.Find("org.example.dialog", "dialog.buffers");
    ASSERT_NE(row, nullptr);
    EXPECT_TRUE(row->IsLocalCode());
    EXPECT_FALSE(row->IsLocalData());
    EXPECT_TRUE(row->CanChange());
    EXPECT_EQ(row->example, "Talk.Greet(\"Sam\")");
    SagaEditor::ProjectReadinessSession readiness;
    SagaEditor::PackagesPanelViewModel model;
    ASSERT_TRUE(model.Refresh(catalog, readiness));
    const auto& entries = model.Entries();
    ASSERT_EQ(entries.size(), 1U) << "Game basics is not listed as a package";
    EXPECT_EQ(model.Rows()[entries[0].face].module, "dialog.core");
    ASSERT_EQ(entries[0].deeper.size(), 1U);
    EXPECT_EQ(model.Rows()[entries[0].deeper[0]].module, "dialog.buffers");
    EXPECT_EQ(model.Rows()[entries[0].face].capabilities, "files");
    EXPECT_TRUE(SagaEditor::PackagesPanelViewModel::IsCore("com.saga.gameplay.foundation"));

    std::string unknown = bytes;
    unknown.replace(unknown.find(R"("capabilities":["files"])"), 24, R"("capabilities":["admin"])");
    EXPECT_FALSE(catalog.LoadInspection(unknown, diagnostic)) << "only known permissions load";
}
