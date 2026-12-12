// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeUiBootstrapperTests.cpp
/// @brief Focused tests for runtime UI bootstrap.

#include <gtest/gtest.h>

#include "SagaEngine/UI/RuntimeUiBootstrapper.h"

#include "SagaEngine/UI/UiBackendFactory.h"

#include <filesystem>
#include <fstream>

namespace
{

namespace SagaUI = ::SagaEngine::UI;

[[nodiscard]] std::filesystem::path TestRoot(const char* name)
{
    return std::filesystem::temp_directory_path() / "SagaRuntimeUiTests" / name;
}

void WriteConnectScreen(const std::filesystem::path& root)
{
    std::filesystem::create_directories(root / "UI");
    std::ofstream document(root / "UI" / "connect_screen.rml");
    document << "<rml/>";
}

[[nodiscard]] SagaUI::UiRuntimeBootstrapRequest MakeRequest(
    std::filesystem::path contentRoot)
{
    SagaUI::UiRuntimeBootstrapRequest request;
    request.backend = std::make_unique<SagaUI::NullUiBackend>();
    request.viewport = SagaUI::UiViewport{640, 360, 1.0f};
    request.contextName = "RuntimeUiBootstrapperTest";
    request.contentRoot = std::move(contentRoot);
    return request;
}

} // namespace

class RuntimeMenuTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        root = TestRoot(::testing::UnitTest::GetInstance()->current_test_info()->name());
        WriteConnectScreen(root);
        for (const char* name : {"pause", "settings"})
        {
            std::ofstream menu(root / "UI" / (std::string(name) + ".rml"));
            menu << "<rml><head/><body style='width:100%;height:100%'>"
                    "<button id='next' style='position:absolute;left:10px;top:10px;"
                    "width:120dp;height:60dp;background-color:#ffffff'>"
                    "</button></body></rml>";
        }
        auto request = MakeRequest(root);
        request.backend = SagaUI::Backends::CreateRmlUiUiBackend();
        ui = SagaUI::BootstrapRuntimeUi(std::move(request)).context;
        ASSERT_TRUE(ui);
        for (const char* name : {"pause", "settings", "missing"})
        {
            SagaUI::UiScreenDescriptor descriptor;
            descriptor.screenId = Id(name);
            descriptor.documentId = SagaUI::UiDocumentId::FromContent(name);
            descriptor.modal = true;
            ASSERT_TRUE(ui->Screens().RegisterScreen(descriptor).Succeeded());
        }
    }

    void TearDown() override
    {
        ui.reset();
        std::filesystem::remove_all(root);
    }

    static SagaUI::UiScreenId Id(const char* name)
    {
        return SagaUI::UiScreenId::FromString(name);
    }

    void Bind(const char* screen, SagaUI::UiActionType type, const char* target)
    {
        SagaUI::UiActionBinding binding;
        binding.screenId = Id(screen);
        binding.elementId = SagaUI::UiElementId::FromString("next");
        binding.actionId = SagaUI::UiActionId::FromString("next");
        binding.actionType = type;
        binding.targetScreenId = Id(target);
        ASSERT_TRUE(ui->RegisterActionBinding(binding).Succeeded());
    }

    void Click()
    {
        ui->Update(0.016);
        SagaUI::UiInputEvent mouse;
        mouse.type = SagaUI::UiInputEventType::MouseMove;
        mouse.x = 40;
        mouse.y = 35;
        EXPECT_TRUE(ui->SubmitInput(mouse).gameplayBlocked);
        mouse.type = SagaUI::UiInputEventType::MouseButton;
        mouse.mouseButton = SagaEngine::Input::MouseButton::Left;
        mouse.pressed = true;
        EXPECT_TRUE(ui->SubmitInput(mouse).gameplayBlocked);
        mouse.pressed = false;
        EXPECT_TRUE(ui->SubmitInput(mouse).gameplayBlocked);
        (void)ui->DispatchUiEvents();
    }

    std::filesystem::path root;
    std::unique_ptr<SagaUI::UiRuntimeContext> ui;
};

TEST_F(RuntimeMenuTests, DensityChangeRelayoutsWithoutResizeAndMappedClickHitsOnce)
{
    Bind("pause", SagaUI::UiActionType::OpenScreen, "settings");
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    ui->Update(0.016);
    const auto initial = ui->ElementBounds(Id("pause"), "next");
    ASSERT_TRUE(initial);
    SagaUI::UiViewport viewport{640, 360, 1.5f};
    ui->SetViewport(viewport);
    ui->Update(0.016);
    const auto scaled = ui->ElementBounds(Id("pause"), "next");
    ASSERT_TRUE(scaled);
    EXPECT_NEAR(scaled->width - initial->width, 60, 1);
    EXPECT_FLOAT_EQ(scaled->x, initial->x); // px stays physical.
    viewport.scaling.userScale = 4.0f / 3.0f;
    ui->SetViewport(viewport);
    ui->Update(0.016);
    const auto zoomed = ui->ElementBounds(Id("pause"), "next");
    ASSERT_TRUE(zoomed);
    EXPECT_NEAR(zoomed->width - initial->width, 120, 1);

    const auto mapping = SagaUI::UiViewportMapping::Fit(viewport, 320, 180, 640, 360);
    SagaUI::UiInputEvent mouse;
    mouse.type = SagaUI::UiInputEventType::MouseMove;
    mouse.x = 110; // Inside only after zoom.
    mouse.y = 30;
    ASSERT_TRUE(mapping.MapPointer(mouse.x, mouse.y));
    ASSERT_TRUE(ui->SubmitInput(mouse).gameplayBlocked);
    EXPECT_EQ(ui->Interaction().hoveredId, "next");
    mouse.type = SagaUI::UiInputEventType::MouseButton;
    mouse.mouseButton = SagaEngine::Input::MouseButton::Left;
    for (bool pressed : {true, false})
    {
        mouse.pressed = pressed;
        ASSERT_TRUE(ui->SubmitInput(mouse).gameplayBlocked);
    }
    (void)ui->DispatchUiEvents();
    ASSERT_EQ(ui->Screens().MenuStack().size(), 2u);
    EXPECT_EQ(ui->Screens().MenuStack().back(), Id("settings"));
}

TEST_F(RuntimeMenuTests, ColorSchemeRestylesExistingAndLazyDocumentsWithoutReopening)
{
    for (const char* name : {"pause", "settings"})
    {
        std::ofstream menu(root / "UI" / (std::string(name) + ".rml"));
        menu << "<rml><head><style type='text/rcss'>body {width:100%;height:100%;}"
                "button {position:absolute;left:10px;top:10px;width:120dp;height:60dp;} .saga-dark button {width:180dp;}"
                "</style></head><body><button id='next'></button></body></rml>";
    }
    Bind("pause", SagaUI::UiActionType::OpenScreen, "settings");
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    const auto original = ui->Screens().LoadedDocument(Id("pause"));
    ui->Update(0);
    const auto light = ui->ElementBounds(Id("pause"), "next");
    ASSERT_TRUE(light);
    ASSERT_TRUE(ui->SetColorScheme(SagaUI::UiColorScheme::Dark));
    ui->Update(0);
    const auto dark = ui->ElementBounds(Id("pause"), "next");
    ASSERT_TRUE(dark);
    EXPECT_NEAR(dark->width - light->width, 60, 1);
    EXPECT_EQ(ui->Screens().LoadedDocument(Id("pause")), original);
    Click();
    ASSERT_EQ(ui->Screens().MenuStack().size(), 2u);
    ui->Update(0);
    const auto lazy = ui->ElementBounds(Id("settings"), "next");
    ASSERT_TRUE(lazy);
    EXPECT_FLOAT_EQ(lazy->width, dark->width);
    ASSERT_TRUE(ui->SetColorScheme(SagaUI::UiColorScheme::Light));
    ui->Update(0);
    const auto restored = ui->ElementBounds(Id("settings"), "next");
    ASSERT_TRUE(restored);
    EXPECT_FLOAT_EQ(restored->width, light->width);
    EXPECT_TRUE(ui->NavigateBack());
    EXPECT_EQ(ui->Screens().LoadedDocument(Id("pause")), original);
    ui->Shutdown();
    EXPECT_FALSE(ui->SetColorScheme(SagaUI::UiColorScheme::Dark));
}

TEST_F(RuntimeMenuTests, RealPointerClickOpensChildAndBackReturnsToParent)
{
    Bind("pause", SagaUI::UiActionType::OpenScreen, "settings");
    Bind("settings", SagaUI::UiActionType::CloseScreen, "settings");
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    Click();
    ASSERT_EQ(ui->Screens().MenuStack().size(), 2u);
    EXPECT_EQ(ui->Screens().MenuStack().back(), Id("settings"));
    Click();
    ASSERT_EQ(ui->Screens().MenuStack().size(), 1u);
    EXPECT_EQ(ui->Screens().MenuStack().back(), Id("pause"));
    EXPECT_TRUE(ui->NavigateBack());
    EXPECT_FALSE(ui->NavigateBack());
    EXPECT_FALSE(ui->InputRouter().CaptureState().HasAnyCapture());
}

TEST_F(RuntimeMenuTests, NestedMenuPreservesHudAndRestoresPreviousInputOwner)
{
    SagaUI::UiInputCaptureState previous;
    previous.mouseCaptured = true;
    previous.focusedSurface.screenId = Id("connect_screen");
    ui->InputRouter().SetCaptureState(previous);
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    const auto pause = ui->Screens().ActiveMenuDocument();
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("settings")).Succeeded());
    EXPECT_FALSE(ui->Screens().UnloadScreen(Id("pause")).Succeeded());
    EXPECT_FALSE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    EXPECT_TRUE(ui->Screens().ShowScreen(Id("settings")).Succeeded());
    EXPECT_EQ(ui->Screens().MenuStack().size(), 2u);
    const auto snapshot = ui->Snapshot();
    EXPECT_TRUE(snapshot.screens.front().visible);
    for (auto type : {SagaUI::UiInputEventType::Key, SagaUI::UiInputEventType::Text,
                      SagaUI::UiInputEventType::MouseWheel})
    {
        SagaUI::UiInputEvent event;
        event.type = type;
        auto routed = ui->InputRouter().RouteInput(event);
        EXPECT_TRUE(routed.gameplayBlocked);
        EXPECT_EQ(routed.captureState.focusedSurface.screenId, Id("settings"));
    }
    ASSERT_TRUE(ui->NavigateBack());
    EXPECT_EQ(ui->InputRouter().CaptureState().focusedSurface.document, pause);
    ASSERT_TRUE(ui->NavigateBack());
    EXPECT_TRUE(ui->InputRouter().CaptureState().mouseCaptured);
    EXPECT_FALSE(ui->InputRouter().CaptureState().keyboardCaptured);
}

TEST_F(RuntimeMenuTests, MissingResourceKeepsActiveMenuAndCapture)
{
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    EXPECT_FALSE(ui->Screens().ShowScreen(Id("missing")).Succeeded());
    ASSERT_EQ(ui->Screens().MenuStack().size(), 1u);
    EXPECT_EQ(ui->InputRouter().CaptureState().focusedSurface.screenId, Id("pause"));
}

TEST_F(RuntimeMenuTests, QueuedClickCannotActivateDismissedOrReopenedMenu)
{
    Bind("pause", SagaUI::UiActionType::EmitNamedAction, "");
    const auto opened = ui->Screens().ShowScreen(Id("pause"));
    ASSERT_TRUE(opened.Succeeded());
    SagaUI::UiEvent click;
    click.screenId = Id("pause");
    click.elementId = SagaUI::UiElementId::FromString("next");
    click.document = opened.document;
    ASSERT_TRUE(ui->NavigateBack());
    EXPECT_EQ(ui->ActionDispatcher().DispatchEvent(click).code,
              SagaUI::UiActionDiagnosticCode::InactiveMenuEvent);
    ASSERT_TRUE(ui->Screens().ShowScreen(Id("pause")).Succeeded());
    EXPECT_EQ(ui->ActionDispatcher().DispatchEvent(click).code,
              SagaUI::UiActionDiagnosticCode::InactiveMenuEvent);
    EXPECT_TRUE(ui->DrainNamedActions().empty());
    ui->Screens().UnloadAll();
    EXPECT_FALSE(ui->InputRouter().CaptureState().HasAnyCapture());
}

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
