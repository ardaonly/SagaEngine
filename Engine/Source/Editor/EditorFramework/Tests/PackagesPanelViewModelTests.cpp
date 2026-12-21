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
