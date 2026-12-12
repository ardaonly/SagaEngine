// SPDX-License-Identifier: MPL-2.0
/// @file ArtifactContractsTests.cpp
/// @brief Verifies shared artifact contracts.

#include <SagaShared/Artifacts/ArtifactManifest.hpp>

#include <gtest/gtest.h>

using SagaShared::Artifacts::ArtifactKind;
using SagaShared::Artifacts::ArtifactManifest;
using SagaShared::Artifacts::ArtifactRef;
using SagaShared::Artifacts::ArtifactStatus;

TEST(SharedArtifactContractsTests, ArtifactRefCarriesStableMetadata)
{
    ArtifactRef ref;
    ref.id.value = "artifact://graphs/combat";
    ref.kind = ArtifactKind::Graph;
    ref.status = ArtifactStatus::Generated;
    ref.path = "Build/Artifacts/Graphs/combat.graph.json";
    ref.hash.algorithm = "sha256";
    ref.hash.value = "abc123";
    ref.schemaId = "schema://graph/v1";
    ref.sourceResourceId = "graph://combat";
    ref.buildProfile = "dev-client";
    ref.targetPlatform = "linux";
    ref.producingStepId = "compile-graphs";
    ref.diagnostics.Add(SagaShared::Diagnostics::DiagnosticSeverity::Warning);
    ref.metadata["domain"] = "gameplay";

    EXPECT_EQ(ref.id.value, "artifact://graphs/combat");
    EXPECT_EQ(ref.kind, ArtifactKind::Graph);
    EXPECT_EQ(ref.status, ArtifactStatus::Generated);
    EXPECT_EQ(ref.path, "Build/Artifacts/Graphs/combat.graph.json");
    EXPECT_EQ(ref.hash.algorithm, "sha256");
    EXPECT_EQ(ref.hash.value, "abc123");
    EXPECT_EQ(ref.schemaId, "schema://graph/v1");
    EXPECT_EQ(ref.sourceResourceId, "graph://combat");
    EXPECT_EQ(ref.buildProfile, "dev-client");
    EXPECT_EQ(ref.targetPlatform, "linux");
    EXPECT_EQ(ref.producingStepId, "compile-graphs");
    EXPECT_EQ(ref.diagnostics.warningCount, 1u);
    EXPECT_EQ(ref.metadata.at("domain"), "gameplay");
}

TEST(SharedArtifactContractsTests, ManifestCarriesArtifactsAndDependencies)
{
    ArtifactRef graph;
    graph.id.value = "artifact://graphs/combat";
    graph.kind = ArtifactKind::Graph;

    ArtifactRef dependency;
    dependency.id.value = "artifact://schema/graph";
    dependency.kind = ArtifactKind::Schema;

    ArtifactManifest manifest;
    manifest.schemaVersion = 1;
    manifest.manifestId = "manifest://artifacts/dev-client";
    manifest.artifacts.push_back(graph);
    manifest.artifacts.push_back(dependency);
    manifest.dependencies.push_back(
        {graph.id, dependency.id, "schema", true});
    manifest.diagnostics.Add(SagaShared::Diagnostics::DiagnosticSeverity::Info);

    EXPECT_EQ(manifest.schemaVersion, 1u);
    EXPECT_EQ(manifest.manifestId, "manifest://artifacts/dev-client");
    ASSERT_EQ(manifest.artifacts.size(), 2u);
    EXPECT_EQ(manifest.artifacts[0].kind, ArtifactKind::Graph);
    ASSERT_EQ(manifest.dependencies.size(), 1u);
    EXPECT_EQ(manifest.dependencies[0].fromArtifact.value,
              "artifact://graphs/combat");
    EXPECT_EQ(manifest.dependencies[0].toArtifact.value,
              "artifact://schema/graph");
    EXPECT_TRUE(manifest.dependencies[0].required);
    EXPECT_EQ(manifest.diagnostics.infoCount, 1u);
}
