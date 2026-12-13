// SPDX-License-Identifier: MPL-2.0
/// @file UiScreenManagerTests.cpp
/// @brief Focused tests for backend-neutral runtime UI screen management.

#include <gtest/gtest.h>

#include "SagaEngine/UI/IUiScreenManager.h"

#include <memory>
#include <unordered_map>

namespace
{

namespace SagaUI = ::SagaEngine::UI;

class CountingUiBackend final : public SagaUI::IUiBackend
{
public:
    [[nodiscard]] bool Initialize(const SagaUI::UiBackendConfig& config) override
    {
        (void)config;
        initialized = true;
        return true;
    }

    void Shutdown() override
    {
        documents.clear();
        initialized = false;
    }

    void SetViewport(SagaUI::UiViewport viewport) override
    {
        (void)viewport;
    }

    [[nodiscard]] SagaUI::UiDocumentHandle LoadDocument(
        const SagaUI::UiDocumentRequest& request) override
    {
        ++loadCount;
        lastRequest = request;
        if (!initialized || failLoad)
        {
            return SagaUI::UiDocumentHandle::kInvalid;
        }

        const SagaUI::UiDocumentHandle handle =
            static_cast<SagaUI::UiDocumentHandle>(nextHandle++);
        documents.emplace(handle, request.showImmediately);
        return handle;
    }

    [[nodiscard]] bool UnloadDocument(SagaUI::UiDocumentHandle handle) override
    {
        ++unloadCount;
        unloaded.push_back(handle);
        return !failUnload && documents.erase(handle) > 0;
    }

    [[nodiscard]] bool ShowDocument(SagaUI::UiDocumentHandle handle) override
    {
        ++showCount;
        const auto it = documents.find(handle);
        if (it == documents.end() || failShow)
        {
            return false;
        }

        it->second = true;
        return true;
    }

    [[nodiscard]] bool HideDocument(SagaUI::UiDocumentHandle handle) override
    {
        ++hideCount;
        const auto it = documents.find(handle);
        if (it == documents.end() || failHide)
        {
            return false;
        }

        it->second = false;
        return true;
    }

    void Update(double deltaSeconds) override
    {
        (void)deltaSeconds;
    }

    [[nodiscard]] bool Render() override
    {
        return initialized;
    }

    [[nodiscard]] bool SubmitInput(const SagaUI::UiInputEvent& event) override
    {
        (void)event;
        return initialized;
    }

    [[nodiscard]] const std::vector<SagaUI::UiDiagnostic>& Diagnostics()
        const noexcept override
    {
        return diagnostics;
    }

    void ClearDiagnostics() noexcept override
    {
        diagnostics.clear();
    }

    [[nodiscard]] SagaUI::UiRenderStats LastRenderStats()
        const noexcept override
    {
        return {};
    }

    bool initialized = false;
    bool failLoad = false;
    bool failShow = false;
    bool failHide = false;
    bool failModal = false;
    bool failUnload = false;
    std::vector<SagaUI::UiDocumentHandle> unloaded;

    bool ShowModalDocument(SagaUI::UiDocumentHandle handle) override
    {
        return !failModal && ShowDocument(handle);
    }

    bool ShowOverlayDocument(SagaUI::UiDocumentHandle handle) override
    {
        return ShowDocument(handle);
    }
    std::uint32_t nextHandle = 1;
    int loadCount = 0;
    int showCount = 0;
    int hideCount = 0;
    int unloadCount = 0;
    SagaUI::UiDocumentRequest lastRequest;
    std::unordered_map<SagaUI::UiDocumentHandle, bool> documents;
    std::vector<SagaUI::UiDiagnostic> diagnostics;
};

[[nodiscard]] SagaUI::UiScreenDescriptor MakeDescriptor(
    const char* screenId = "connect_screen")
{
    SagaUI::UiScreenDescriptor descriptor;
    descriptor.screenId = SagaUI::UiScreenId::FromString(screenId);
    descriptor.documentId =
        SagaUI::UiDocumentId::FromContent("connect_screen");
    return descriptor;
}

} // namespace

TEST(UiScreenManagerTests, RegistersScreenWithLogicalDocumentId)
{
    CountingUiBackend backend;
    ASSERT_TRUE(backend.Initialize({}));
    std::unique_ptr<SagaUI::IUiScreenManager> manager =
        SagaUI::CreateUiScreenManager(backend);

    const SagaUI::UiScreenOperationResult result =
        manager->RegisterScreen(MakeDescriptor());

    EXPECT_TRUE(result.Succeeded());
    const SagaUI::UiScreenSnapshot snapshot = manager->Snapshot();
    ASSERT_EQ(snapshot.screens.size(), 1u);
    EXPECT_EQ(snapshot.screens.front().screenId.value, "connect_screen");
    EXPECT_EQ(snapshot.screens.front().state, SagaUI::UiScreenState::Registered);
    EXPECT_FALSE(snapshot.screens.front().documentHandleValid);
}

TEST(UiScreenManagerTests, DuplicateRegistrationDoesNotReplaceDescriptor)
{
    CountingUiBackend backend;
    ASSERT_TRUE(backend.Initialize({}));
    std::unique_ptr<SagaUI::IUiScreenManager> manager =
        SagaUI::CreateUiScreenManager(backend);

    ASSERT_TRUE(manager->RegisterScreen(MakeDescriptor()).Succeeded());

    SagaUI::UiScreenDescriptor replacement = MakeDescriptor();
    replacement.documentId = SagaUI::UiDocumentId::FromContent("replacement");
    const SagaUI::UiScreenOperationResult duplicate =
        manager->RegisterScreen(replacement);

    EXPECT_EQ(
        duplicate.code,
        SagaUI::UiScreenDiagnosticCode::DuplicateRegistration);
    const SagaUI::UiScreenSnapshot snapshot = manager->Snapshot();
    ASSERT_EQ(snapshot.screens.size(), 1u);
    EXPECT_EQ(snapshot.screens.front().documentId.name, "connect_screen");
}

TEST(UiScreenManagerTests, LoadStoresOneBackendHandle)
{
    CountingUiBackend backend;
    ASSERT_TRUE(backend.Initialize({}));
    std::unique_ptr<SagaUI::IUiScreenManager> manager =
        SagaUI::CreateUiScreenManager(backend);
    ASSERT_TRUE(manager->RegisterScreen(MakeDescriptor()).Succeeded());

    const SagaUI::UiScreenOperationResult result =
        manager->LoadScreen(SagaUI::UiScreenId::FromString("connect_screen"));

    EXPECT_TRUE(result.Succeeded());
    EXPECT_EQ(backend.loadCount, 1);
    EXPECT_TRUE(result.documentId.IsSet());
    EXPECT_EQ(backend.lastRequest.documentId.name, "connect_screen");
    EXPECT_FALSE(backend.lastRequest.showImmediately);

    const SagaUI::UiScreenSnapshot snapshot = manager->Snapshot();
    ASSERT_EQ(snapshot.screens.size(), 1u);
    EXPECT_EQ(snapshot.screens.front().state, SagaUI::UiScreenState::LoadedHidden);
    EXPECT_TRUE(snapshot.screens.front().documentHandleValid);
}

TEST(UiScreenManagerTests, PreloadPolicyLoadsDuringRegistration)
{
    CountingUiBackend backend;
    ASSERT_TRUE(backend.Initialize({}));
    std::unique_ptr<SagaUI::IUiScreenManager> manager =
        SagaUI::CreateUiScreenManager(backend);

    SagaUI::UiScreenDescriptor descriptor = MakeDescriptor();
    descriptor.loadPolicy = SagaUI::UiScreenLoadPolicy::Preload;
    descriptor.showOnLoad = true;

    const SagaUI::UiScreenOperationResult result =
        manager->RegisterScreen(descriptor);

    EXPECT_TRUE(result.Succeeded());
    EXPECT_EQ(backend.loadCount, 1);
    EXPECT_TRUE(backend.lastRequest.showImmediately);
    const SagaUI::UiScreenSnapshot snapshot = manager->Snapshot();
    ASSERT_EQ(snapshot.screens.size(), 1u);
    EXPECT_EQ(snapshot.screens.front().state, SagaUI::UiScreenState::Visible);
}

TEST(UiScreenManagerTests, DuplicateLoadDoesNotLoadBackendTwice)
{
    CountingUiBackend backend;
    ASSERT_TRUE(backend.Initialize({}));
    std::unique_ptr<SagaUI::IUiScreenManager> manager =
        SagaUI::CreateUiScreenManager(backend);
    ASSERT_TRUE(manager->RegisterScreen(MakeDescriptor()).Succeeded());
    ASSERT_TRUE(
        manager->LoadScreen(SagaUI::UiScreenId::FromString("connect_screen"))
            .Succeeded());

    const SagaUI::UiScreenOperationResult duplicate =
        manager->LoadScreen(SagaUI::UiScreenId::FromString("connect_screen"));

    EXPECT_EQ(duplicate.code, SagaUI::UiScreenDiagnosticCode::DuplicateLoad);
    EXPECT_EQ(backend.loadCount, 1);
}

TEST(UiScreenManagerTests, ShowHideUnloadTransitionsAreDeterministic)
{
    CountingUiBackend backend;
    ASSERT_TRUE(backend.Initialize({}));
    std::unique_ptr<SagaUI::IUiScreenManager> manager =
        SagaUI::CreateUiScreenManager(backend);
    ASSERT_TRUE(manager->RegisterScreen(MakeDescriptor()).Succeeded());

    EXPECT_TRUE(
        manager->ShowScreen(SagaUI::UiScreenId::FromString("connect_screen"))
            .Succeeded());
    EXPECT_EQ(backend.loadCount, 1);
    EXPECT_EQ(backend.showCount, 0);
    EXPECT_TRUE(manager->Snapshot().screens.front().visible);

    EXPECT_TRUE(
        manager->HideScreen(SagaUI::UiScreenId::FromString("connect_screen"))
            .Succeeded());
    EXPECT_EQ(backend.hideCount, 1);
    EXPECT_EQ(
        manager->Snapshot().screens.front().state,
        SagaUI::UiScreenState::LoadedHidden);

    EXPECT_TRUE(
        manager->ShowScreen(SagaUI::UiScreenId::FromString("connect_screen"))
            .Succeeded());
    EXPECT_EQ(backend.showCount, 1);

    EXPECT_TRUE(
        manager->UnloadScreen(SagaUI::UiScreenId::FromString("connect_screen"))
            .Succeeded());
    EXPECT_EQ(backend.unloadCount, 1);
    const SagaUI::UiScreenSnapshot snapshot = manager->Snapshot();
    ASSERT_EQ(snapshot.screens.size(), 1u);
    EXPECT_EQ(snapshot.screens.front().state, SagaUI::UiScreenState::Registered);
    EXPECT_FALSE(snapshot.screens.front().documentHandleValid);
}

TEST(UiScreenManagerTests, MissingScreenReturnsDiagnosticWithoutBackendCall)
{
    CountingUiBackend backend;
    ASSERT_TRUE(backend.Initialize({}));
    std::unique_ptr<SagaUI::IUiScreenManager> manager =
        SagaUI::CreateUiScreenManager(backend);

    const SagaUI::UiScreenOperationResult result =
        manager->ShowScreen(SagaUI::UiScreenId::FromString("missing"));

    EXPECT_EQ(result.code, SagaUI::UiScreenDiagnosticCode::ScreenNotRegistered);
    EXPECT_EQ(backend.loadCount, 0);
    ASSERT_FALSE(manager->Diagnostics().empty());
}

TEST(UiScreenManagerTests, BackendLoadFailureLeavesScreenRegistered)
{
    CountingUiBackend backend;
    ASSERT_TRUE(backend.Initialize({}));
    backend.failLoad = true;
    std::unique_ptr<SagaUI::IUiScreenManager> manager =
        SagaUI::CreateUiScreenManager(backend);
    ASSERT_TRUE(manager->RegisterScreen(MakeDescriptor()).Succeeded());

    const SagaUI::UiScreenOperationResult result =
        manager->LoadScreen(SagaUI::UiScreenId::FromString("connect_screen"));

    EXPECT_EQ(result.code, SagaUI::UiScreenDiagnosticCode::BackendLoadFailed);
    const SagaUI::UiScreenSnapshot snapshot = manager->Snapshot();
    ASSERT_EQ(snapshot.screens.size(), 1u);
    EXPECT_EQ(snapshot.screens.front().state, SagaUI::UiScreenState::Registered);
    EXPECT_FALSE(snapshot.screens.front().documentHandleValid);
}

TEST(UiScreenManagerTests, SnapshotReportsRegisteredLoadedVisibleAndUnloadedStates)
{
    CountingUiBackend backend;
    ASSERT_TRUE(backend.Initialize({}));
    std::unique_ptr<SagaUI::IUiScreenManager> manager =
        SagaUI::CreateUiScreenManager(backend);
    ASSERT_TRUE(manager->RegisterScreen(MakeDescriptor("registered")).Succeeded());
    ASSERT_TRUE(manager->RegisterScreen(MakeDescriptor("loaded")).Succeeded());
    ASSERT_TRUE(manager->RegisterScreen(MakeDescriptor("visible")).Succeeded());
    ASSERT_TRUE(manager->RegisterScreen(MakeDescriptor("unloaded")).Succeeded());

    ASSERT_TRUE(
        manager->LoadScreen(SagaUI::UiScreenId::FromString("loaded"))
            .Succeeded());
    ASSERT_TRUE(
        manager->ShowScreen(SagaUI::UiScreenId::FromString("visible"))
            .Succeeded());
    ASSERT_TRUE(
        manager->ShowScreen(SagaUI::UiScreenId::FromString("unloaded"))
            .Succeeded());
    ASSERT_TRUE(
        manager->UnloadScreen(SagaUI::UiScreenId::FromString("unloaded"))
            .Succeeded());

    const SagaUI::UiScreenSnapshot snapshot = manager->Snapshot();
    ASSERT_EQ(snapshot.screens.size(), 4u);
    EXPECT_EQ(snapshot.screens[0].screenId.value, "loaded");
    EXPECT_EQ(snapshot.screens[0].state, SagaUI::UiScreenState::LoadedHidden);
    EXPECT_EQ(snapshot.screens[1].screenId.value, "registered");
    EXPECT_EQ(snapshot.screens[1].state, SagaUI::UiScreenState::Registered);
    EXPECT_EQ(snapshot.screens[2].screenId.value, "unloaded");
    EXPECT_EQ(snapshot.screens[2].state, SagaUI::UiScreenState::Registered);
    EXPECT_EQ(snapshot.screens[3].screenId.value, "visible");
    EXPECT_EQ(snapshot.screens[3].state, SagaUI::UiScreenState::Visible);
}

namespace
{
class UiNavigationTests : public ::testing::Test
{
protected:
    CountingUiBackend backend;
    std::unique_ptr<SagaUI::IUiScreenManager> screens;
    const SagaUI::UiScreenId hud{"hud"}, menu{"menu"}, child{"child"}, dialog{"dialog"};

    void SetUp() override
    {
        ASSERT_TRUE(backend.Initialize({}));
        screens = SagaUI::CreateUiScreenManager(backend);
        for (const auto& id : {menu, child, dialog})
        {
            auto entry = MakeDescriptor(id.value.c_str());
            entry.modal = true;
            entry.dismissOnBack = id != dialog;
            ASSERT_TRUE(screens->RegisterScreen(entry).Succeeded());
        }
        auto overlay = MakeDescriptor("hud");
        overlay.overlay = SagaUI::UiOverlayPolicy::GameplayOnly;
        overlay.loadPolicy = SagaUI::UiScreenLoadPolicy::Preload;
        overlay.showOnLoad = true;
        ASSERT_TRUE(screens->RegisterScreen(overlay).Succeeded());
    }

    SagaUI::UiScreenState HudState() const
    {
        for (const auto& entry : screens->Snapshot().screens)
            if (entry.screenId == hud) return entry.state;
        return SagaUI::UiScreenState::Unregistered;
    }
};
} // namespace

TEST_F(UiNavigationTests, NestedMenusSuspendHudOnceAndRestoreItsOriginalHandle)
{
    const auto original = screens->LoadedDocument(hud);
    ASSERT_TRUE(screens->ShowScreen(menu).Succeeded());
    ASSERT_TRUE(screens->ShowScreen(child).Succeeded());
    EXPECT_EQ(backend.hideCount, 1);
    EXPECT_EQ(HudState(), SagaUI::UiScreenState::Suspended);
    const auto snapshot = screens->Snapshot();
    ASSERT_TRUE(screens->NavigateBack().Succeeded());
    EXPECT_EQ(HudState(), SagaUI::UiScreenState::Suspended);
    ASSERT_TRUE(screens->NavigateBack().Succeeded());
    EXPECT_TRUE(screens->IsVisible(hud, original));
    EXPECT_TRUE(backend.documents.at(original));
    EXPECT_EQ(snapshot.menuStack, (std::vector<SagaUI::UiScreenId>{menu, child}));
    EXPECT_TRUE(screens->MenuStack().empty());
}

TEST_F(UiNavigationTests, HideOrUnloadWhileSuspendedCancelsRestoration)
{
    ASSERT_TRUE(screens->ShowScreen(menu).Succeeded());
    ASSERT_TRUE(screens->HideScreen(hud).Succeeded());
    ASSERT_TRUE(screens->NavigateBack().Succeeded());
    EXPECT_EQ(HudState(), SagaUI::UiScreenState::LoadedHidden);
    ASSERT_TRUE(screens->ShowScreen(menu).Succeeded());
    ASSERT_TRUE(screens->ShowScreen(hud).Succeeded());
    EXPECT_EQ(HudState(), SagaUI::UiScreenState::Suspended);
    ASSERT_TRUE(screens->UnloadScreen(hud).Succeeded());
    ASSERT_TRUE(screens->NavigateBack().Succeeded());
    EXPECT_EQ(HudState(), SagaUI::UiScreenState::Registered);
}

TEST_F(UiNavigationTests, ProtectedAncestorBlocksEntireRouteUntilExplicitClose)
{
    ASSERT_TRUE(screens->ShowScreen(menu).Succeeded());
    const auto parent = screens->ActiveMenuDocument();
    ASSERT_TRUE(screens->ShowScreen(dialog).Succeeded());
    ASSERT_TRUE(screens->ShowScreen(child).Succeeded());
    EXPECT_EQ(screens->ReturnToMenu(hud).code, SagaUI::UiScreenDiagnosticCode::NotInMenuStack);
    EXPECT_EQ(screens->ReturnToMenu(menu).code, SagaUI::UiScreenDiagnosticCode::BackBlocked);
    EXPECT_EQ(backend.unloadCount, 0);
    ASSERT_TRUE(screens->NavigateBack().Succeeded());
    EXPECT_EQ(screens->NavigateBack().code, SagaUI::UiScreenDiagnosticCode::BackBlocked);
    ASSERT_TRUE(screens->HideScreen(dialog).Succeeded());
    EXPECT_EQ(screens->ActiveMenuDocument(), parent);
}

TEST_F(UiNavigationTests, FailedTransitionsKeepTheOriginalInputOwnerAndHud)
{
    backend.failHide = true;
    EXPECT_FALSE(screens->ShowScreen(menu).Succeeded());
    EXPECT_TRUE(screens->MenuStack().empty());
    EXPECT_EQ(HudState(), SagaUI::UiScreenState::Visible);
    backend.failHide = false;
    backend.failModal = true;
    EXPECT_FALSE(screens->ShowScreen(menu).Succeeded());
    EXPECT_EQ(HudState(), SagaUI::UiScreenState::Visible);
    backend.failModal = false;
    ASSERT_TRUE(screens->ShowScreen(menu).Succeeded());
    const auto handle = screens->ActiveMenuDocument();
    backend.failShow = true;
    EXPECT_FALSE(screens->NavigateBack().Succeeded());
    EXPECT_EQ(screens->ActiveMenuDocument(), handle);
    backend.failShow = false;
    backend.failUnload = true;
    EXPECT_FALSE(screens->NavigateBack().Succeeded());
    EXPECT_EQ(HudState(), SagaUI::UiScreenState::Suspended);
    EXPECT_EQ(screens->ActiveMenuDocument(), handle);
    backend.failUnload = false;
    EXPECT_TRUE(screens->NavigateBack().Succeeded());
}

TEST_F(UiNavigationTests, TeardownUnloadsFromTheTopWithoutReopeningTheHud)
{
    ASSERT_TRUE(screens->ShowScreen(menu).Succeeded());
    ASSERT_TRUE(screens->ShowScreen(dialog).Succeeded());
    const auto count = backend.showCount;
    const std::vector expected{screens->LoadedDocument(dialog), screens->LoadedDocument(menu),
                               screens->LoadedDocument(hud)};
    screens->UnloadAll();
    EXPECT_EQ(backend.unloaded, expected);
    EXPECT_EQ(backend.showCount, count);
    EXPECT_TRUE(backend.documents.empty());
}

TEST_F(UiNavigationTests, RejectsContradictoryPoliciesAndRetiredDocumentEvents)
{
    auto screen = MakeDescriptor("plain");
    screen.modal = true;
    screen.overlay = SagaUI::UiOverlayPolicy::Persistent;
    EXPECT_EQ(screens->RegisterScreen(screen).code, SagaUI::UiScreenDiagnosticCode::InvalidPresentation);
    screen.modal = false;
    screen.overlay = SagaUI::UiOverlayPolicy::None;
    ASSERT_TRUE(screens->RegisterScreen(screen).Succeeded());
    const auto& id = screen.screenId;
    const auto old = screens->ShowScreen(id).document;
    ASSERT_TRUE(screens->AcceptsEvent(id, old));
    ASSERT_TRUE(screens->HideScreen(id).Succeeded());
    EXPECT_FALSE(screens->AcceptsEvent(id, old));
    ASSERT_TRUE(screens->UnloadScreen(id).Succeeded());
    ASSERT_TRUE(screens->ShowScreen(id).Succeeded());
    EXPECT_FALSE(screens->AcceptsEvent(id, old));
}
