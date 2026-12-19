// SPDX-License-Identifier: MPL-2.0
/// @file EditorDiagnosticsServiceTests.cpp
/// @brief Unit tests for SagaEditor diagnostics collection and subscriptions.

#include "SagaEditor/Diagnostics/EditorDiagnosticsService.h"
#include "SagaEditor/Host/EditorHost.h"
#include "SagaEditor/Settings/MemoryEditorSettingsStore.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{

using namespace SagaEditor;

[[nodiscard]] EditorDiagnostic MakeDiagnostic(
    std::string source,
    EditorDiagnosticSeverity severity,
    std::string message)
{
    EditorDiagnostic diagnostic;
    diagnostic.source = std::move(source);
    diagnostic.severity = severity;
    diagnostic.message = std::move(message);
    return diagnostic;
}

[[nodiscard]] bool ContainsDiagnostic(
    const std::vector<EditorDiagnostic>& diagnostics,
    const std::string& source,
    const std::string& code,
    EditorDiagnosticSeverity severity,
    const std::string& message)
{
    return std::any_of(
        diagnostics.begin(),
        diagnostics.end(),
        [&](const EditorDiagnostic& diagnostic)
        {
            return diagnostic.source == source &&
                   diagnostic.code == code &&
                   diagnostic.severity == severity &&
                   diagnostic.message == message;
        });
}

TEST(EditorDiagnosticsServiceTest, AddsDiagnosticsAndAssignsStableIds)
{
    EditorDiagnosticsService service;
    EditorDiagnostic diagnostic =
        MakeDiagnostic("asset-import",
                       EditorDiagnosticSeverity::Error,
                       "Texture import failed");
    diagnostic.code = "ASSET_IMPORT_FAILED";
    diagnostic.location.resource = "Textures/Hero.png";
    diagnostic.publishBlocking = true;

    const EditorDiagnosticId id = service.Add(diagnostic);

    ASSERT_NE(id, kInvalidEditorDiagnosticId);
    ASSERT_EQ(service.GetAll().size(), 1u);
    EXPECT_EQ(service.GetAll()[0].id, id);
    EXPECT_EQ(service.GetAll()[0].code, "ASSET_IMPORT_FAILED");
    EXPECT_TRUE(service.GetAll()[0].publishBlocking);
}

TEST(EditorDiagnosticsServiceTest, SubscribersReceiveInitialAndChangedSnapshots)
{
    EditorDiagnosticsService service;
    std::vector<std::size_t> snapshotSizes;

    const EditorDiagnosticsSubscription subscription = service.Subscribe(
        [&snapshotSizes](const std::vector<EditorDiagnostic>& diagnostics)
        {
            snapshotSizes.push_back(diagnostics.size());
        });

    ASSERT_NE(subscription, kInvalidEditorDiagnosticsSubscription);
    service.Add(MakeDiagnostic("script-compiler",
                               EditorDiagnosticSeverity::Warning,
                               "Unused graph node"));
    service.Add(MakeDiagnostic("runtime-evaluation",
                               EditorDiagnosticSeverity::Info,
                               "Evaluation restarted"));

    ASSERT_EQ(snapshotSizes, (std::vector<std::size_t>{0, 1, 2}));

    EXPECT_TRUE(service.Unsubscribe(subscription));
    service.Clear();
    EXPECT_EQ(snapshotSizes, (std::vector<std::size_t>{0, 1, 2}));
}

TEST(EditorDiagnosticsServiceTest, ReplaceSourceRefreshesOneProducer)
{
    EditorDiagnosticsService service;
    service.Add(MakeDiagnostic("asset-import",
                               EditorDiagnosticSeverity::Error,
                               "Old asset error"));
    service.Add(MakeDiagnostic("script-compiler",
                               EditorDiagnosticSeverity::Warning,
                               "Graph warning"));

    std::vector<EditorDiagnostic> refreshed;
    refreshed.push_back(MakeDiagnostic("",
                                       EditorDiagnosticSeverity::Error,
                                       "New asset error"));
    refreshed.push_back(MakeDiagnostic("asset-import",
                                       EditorDiagnosticSeverity::Warning,
                                       "Missing optional thumbnail"));

    EXPECT_EQ(service.ReplaceSource("asset-import", std::move(refreshed)), 2u);

    ASSERT_EQ(service.GetAll().size(), 3u);
    EXPECT_EQ(service.GetAll()[0].source, "script-compiler");
    EXPECT_EQ(service.GetAll()[1].source, "asset-import");
    EXPECT_EQ(service.GetAll()[2].source, "asset-import");
    EXPECT_EQ(service.GetBySeverity(EditorDiagnosticSeverity::Error).size(), 1u);
    EXPECT_EQ(service.GetBySeverity(EditorDiagnosticSeverity::Warning).size(), 2u);
}

TEST(EditorDiagnosticsServiceTest, HostExposesSharedDiagnosticsService)
{
    EditorHost host;
    ASSERT_TRUE(host.Init(std::make_unique<MemoryEditorSettingsStore>()));

    IEditorDiagnosticsService& service = host.GetEditorDiagnosticsService();
    const EditorDiagnosticId id =
        service.Add(MakeDiagnostic("editor",
                                   EditorDiagnosticSeverity::Info,
                                   "Editor started"));

    EXPECT_NE(id, kInvalidEditorDiagnosticId);
    const std::vector<EditorDiagnostic>& diagnostics =
        host.GetEditorDiagnosticsService().GetAll();
    EXPECT_TRUE(ContainsDiagnostic(diagnostics,
                                   "editor",
                                   "",
                                   EditorDiagnosticSeverity::Info,
                                   "Editor started"));
    EXPECT_FALSE(ContainsDiagnostic(diagnostics,
                                    "editor.customization.workspace",
                                    "Customization.NoCompositionSnapshot",
                                    EditorDiagnosticSeverity::Error,
                                    "No usable resolved editor composition "
                                    "snapshot is available."));
    EXPECT_FALSE(ContainsDiagnostic(diagnostics,
                                    "editor.customization.shortcuts",
                                    "Customization.NoCompositionSnapshot",
                                    EditorDiagnosticSeverity::Error,
                                    "No usable resolved editor composition "
                                    "snapshot is available."));

    host.Shutdown();
}

TEST(EditorDiagnosticsServiceTest, ReportsFromAnotherThreadDoNotCorruptTheList)
{
    // The C# language service reports from its reader thread while the
    // editor clears and reads on its own; opening a project does both at once.
    SagaEditor::EditorDiagnosticsService service;
    std::size_t largest = 0;
    const auto subscription = service.Subscribe(
        [&largest](const std::vector<SagaEditor::EditorDiagnostic>& snapshot)
        { largest = std::max(largest, snapshot.size()); });
    std::thread reader([&service]
    {
        for (int round = 0; round < 2000; ++round)
        {
            std::vector<SagaEditor::EditorDiagnostic> batch(3);
            for (auto& diagnostic : batch) diagnostic.message = "from the reader";
            service.ReplaceSource("editor.language-service", std::move(batch));
        }
    });
    for (int round = 0; round < 2000; ++round)
    {
        SagaEditor::EditorDiagnostic own;
        own.source = "editor.customization";
        own.message = "from the editor";
        service.ReplaceSource("editor.customization", {own});
        (void)service.ClearSource("editor.customization");
        (void)service.GetBySeverity(SagaEditor::EditorDiagnosticSeverity::Error);
    }
    reader.join();
    EXPECT_EQ(service.GetAll().size(), 3u);
    EXPECT_LE(largest, 4u);
    EXPECT_TRUE(service.Unsubscribe(subscription));
}

} // namespace
