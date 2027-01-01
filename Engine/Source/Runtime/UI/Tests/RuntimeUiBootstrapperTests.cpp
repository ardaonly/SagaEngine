// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeUiBootstrapperTests.cpp
/// @brief Focused tests for runtime UI bootstrap.

#include <gtest/gtest.h>
#include "RuntimeUiBootstrapperTestsSupport.h"

#include "SagaEngine/UI/RuntimeUiBootstrapper.h"

#include "SagaEngine/UI/UiBackendFactory.h"
#include "SagaEngine/Input/Mapping/DigitalActionMap.h"

#include <filesystem>
#include <fstream>
using namespace RuntimeUiBootstrapperTestsSupport;


TEST(RuntimeUiBootstrapperTests, BootsConnectScreenThroughScreenManager)
{
    const std::filesystem::path root = TestRoot("BootsConnectScreen");
    std::filesystem::remove_all(root);
    WriteConnectScreen(root);

    SagaUI::UiRuntimeBootstrapResult result =
        SagaUI::BootstrapRuntimeUi(MakeRequest(root));

    ASSERT_TRUE(result.Succeeded());
    ASSERT_NE(result.context, nullptr);
    EXPECT_TRUE(result.diagnostics.empty());

    const SagaUI::UiScreenSnapshot snapshot = result.context->Snapshot();
    ASSERT_EQ(snapshot.screens.size(), 1u);
    EXPECT_EQ(snapshot.screens.front().screenId.value, "connect_screen");
    EXPECT_EQ(snapshot.screens.front().state, SagaUI::UiScreenState::Visible);
    EXPECT_TRUE(snapshot.screens.front().documentHandleValid);

    result.context->Update(1.0 / 60.0);
    EXPECT_TRUE(result.context->Render());
    result.context->Shutdown();

    std::filesystem::remove_all(root);
}

TEST(RuntimeUiBootstrapperTests, DisabledBootstrapSucceedsWithoutContext)
{
    SagaUI::UiRuntimeBootstrapRequest request;
    request.enabled = false;
    request.backend = std::make_unique<SagaUI::NullUiBackend>();

    SagaUI::UiRuntimeBootstrapResult result =
        SagaUI::BootstrapRuntimeUi(std::move(request));

    EXPECT_TRUE(result.Succeeded());
    EXPECT_TRUE(result.disabled);
    EXPECT_EQ(result.context, nullptr);
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics.front().code,
        SagaUI::UiRuntimeBootstrapDiagnosticCode::Disabled);
}

TEST(RuntimeUiBootstrapperTests, MissingDocumentReportsDeterministicDiagnostic)
{
    const std::filesystem::path root = TestRoot("MissingDocument");
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "UI");

    SagaUI::UiRuntimeBootstrapResult result =
        SagaUI::BootstrapRuntimeUi(MakeRequest(root));

    EXPECT_FALSE(result.Succeeded());
    EXPECT_EQ(result.context, nullptr);
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(
        result.diagnostics.back().code,
        SagaUI::UiRuntimeBootstrapDiagnosticCode::ScreenShowFailed);
    EXPECT_EQ(result.diagnostics.back().screenId.value, "connect_screen");
    EXPECT_EQ(result.diagnostics.back().documentId.name, "connect_screen");

    std::filesystem::remove_all(root);
}

TEST(RuntimeUiBootstrapperTests, MissingBackendFailsBeforeMounting)
{
    SagaUI::UiRuntimeBootstrapRequest request;
    request.contentRoot = TestRoot("MissingBackend");

    SagaUI::UiRuntimeBootstrapResult result =
        SagaUI::BootstrapRuntimeUi(std::move(request));

    EXPECT_FALSE(result.Succeeded());
    EXPECT_EQ(result.context, nullptr);
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics.front().code,
        SagaUI::UiRuntimeBootstrapDiagnosticCode::MissingBackend);
}

TEST(RuntimeUiBootstrapperTests, ExplicitScreensSupportHudAndLazyMenuWithoutConnectScreen)
{
    const auto root = TestRoot("ExplicitScreens");
    std::filesystem::create_directories(root / "UI");
    std::ofstream(root / "UI/hud.rml") << "<rml/>";
    std::ofstream(root / "UI/menu.rml") << "<rml/>";
    auto request = MakeRequest(root);
    const auto hud = SagaUI::UiScreenId::FromString("hud");
    const auto menu = SagaUI::UiScreenId::FromString("menu");
    request.screens = {
        {hud, SagaUI::UiDocumentId::FromContent("hud"), SagaUI::UiScreenLoadPolicy::Preload, true},
        {menu, SagaUI::UiDocumentId::FromContent("menu"), SagaUI::UiScreenLoadPolicy::Manual, false, true}
    };
    auto result = SagaUI::BootstrapRuntimeUi(std::move(request));
    ASSERT_TRUE(result.context);
    auto& ui = *result.context;
    ASSERT_EQ(ui.Snapshot().screens.size(), 2U);
    EXPECT_TRUE(ui.SetElementText(hud, "score", "3"));
    EXPECT_FALSE(ui.SetElementText(menu, "title", "Pause"));
    ASSERT_TRUE(ui.Screens().ShowScreen(menu).Succeeded());
    const auto original = ui.Screens().LoadedDocument(menu);
    EXPECT_TRUE(ui.SetElementText(menu, "title", "Pause"));
    ASSERT_TRUE(ui.NavigateBack());
    EXPECT_FALSE(ui.SetElementText(menu, "title", "Old"));
    ASSERT_TRUE(ui.Screens().ShowScreen(menu).Succeeded());
    EXPECT_NE(original, ui.Screens().LoadedDocument(menu));
    EXPECT_TRUE(ui.SetElementText(menu, "title", "New"));
    ui.Update(0.016);
    ASSERT_TRUE(ui.Render());
    EXPECT_EQ(ui.LastRenderStats().frameIndex, 1U);
    ui.Shutdown();
    ui.Shutdown();
    EXPECT_FALSE(ui.SetElementText(hud, "score", "4"));
    EXPECT_FALSE(ui.ElementBounds(hud, "score"));
    EXPECT_EQ(ui.LastRenderStats().frameIndex, 0U);
    std::filesystem::remove_all(root);
}

TEST(RuntimeUiBootstrapperTests, VerifiedIdsResolveExactPathsAndStartHidden)
{
    const auto root = TestRoot("VerifiedDocuments");
    std::filesystem::create_directories(root / "nested");
    const auto path = root / "nested/different-name.rml";
    std::ofstream(path) << "<rml/>";
    const auto id = SagaUI::UiScreenId::FromString("arena.hud");
    auto request = MakeRequest({});
    request.verifiedDocuments.emplace("arena.hud.document", path);
    request.verifiedResourcePaths = {path};
    request.screens.push_back({id, SagaUI::UiDocumentId::FromContent("arena.hud.document"),
        SagaUI::UiScreenLoadPolicy::Preload, false});
    auto result = SagaUI::BootstrapRuntimeUi(std::move(request));
    ASSERT_TRUE(result.context);
    auto& ui = *result.context;
    const auto snapshot = ui.Snapshot();
    ASSERT_EQ(snapshot.screens.size(), 1U);
    EXPECT_EQ(snapshot.screens.front().state, SagaUI::UiScreenState::LoadedHidden);
    EXPECT_TRUE(ui.SetElementText(id, "score", "4"));
    EXPECT_TRUE(ui.Screens().ShowScreen(id).Succeeded());
    EXPECT_TRUE(ui.Screens().HideScreen(id).Succeeded());
    EXPECT_TRUE(ui.Screens().HideScreen(id).Succeeded());
    EXPECT_EQ(ui.Screens().LoadedDocument(id), snapshot.screens.front().document);
    const auto unknown = SagaUI::UiScreenId::FromString("unknown");
    ASSERT_TRUE(ui.Screens().RegisterScreen(
        {unknown, SagaUI::UiDocumentId::FromContent("nested/different-name")}).Succeeded());
    EXPECT_FALSE(ui.Screens().ShowScreen(unknown).Succeeded());
    ui.Shutdown();
    std::filesystem::remove_all(root);
}

TEST(RuntimeUiBootstrapperTests, RejectsIncompleteDuplicateAndMixedResourceLists)
{
    const auto base = TestRoot("VerifiedBoundary");
    const auto doc = base / "hud.rml";
    const auto font = base / "font.ttf";
    auto reject = [&](auto configure)
    {
        auto request = MakeRequest({});
        request.verifiedDocuments.emplace("hud", doc);
        request.verifiedResourcePaths = {doc, font};
        request.fontPaths = {font};
        configure(request);
        auto result = SagaUI::BootstrapRuntimeUi(std::move(request));
        EXPECT_FALSE(result.context);
        ASSERT_FALSE(result.diagnostics.empty());
        EXPECT_EQ(result.diagnostics.front().code,
            SagaUI::UiRuntimeBootstrapDiagnosticCode::InvalidVerifiedResources);
    };
    reject([&](auto& request) { request.contentRoot = base; });
    reject([&](auto& request) { request.packageMounts.push_back({"other", base}); });
    reject([&](auto& request) { request.verifiedResourcePaths = {doc}; });
    reject([&](auto& request) { request.verifiedResourcePaths = {font}; });
    reject([&](auto& request) { request.verifiedResourcePaths.push_back(doc); });
    reject([](auto& request) { request.verifiedDocuments.clear(); });
    reject([](auto& request) { request.verifiedResourcePaths.clear(); });
}

TEST(RuntimeUiBootstrapperTests, ReportsSecondScreenOnPartialStartupFailure)
{
    const auto root = TestRoot("PartialScreenFailure");
    std::filesystem::create_directories(root / "UI");
    std::ofstream(root / "UI/hud.rml") << "<rml/>";
    auto request = MakeRequest(root);
    for (const char* id : {"hud", "missing"})
        request.screens.push_back({SagaUI::UiScreenId::FromString(id),
            SagaUI::UiDocumentId::FromContent(id), SagaUI::UiScreenLoadPolicy::Preload, true});
    auto result = SagaUI::BootstrapRuntimeUi(std::move(request));
    EXPECT_FALSE(result.context);
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(result.diagnostics.back().screenId.value, "missing");
    EXPECT_EQ(result.diagnostics.back().code, SagaUI::UiRuntimeBootstrapDiagnosticCode::ScreenShowFailed);
    std::filesystem::remove_all(root);
}
