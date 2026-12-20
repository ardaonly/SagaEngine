// SPDX-License-Identifier: MPL-2.0
/// @file UiScreenManager.cpp
/// @brief Backend-neutral runtime UI screen manager implementation.

#include "SagaEngine/UI/IUiScreenManager.h"

#include <algorithm>
#include <unordered_map>
#include <utility>

namespace SagaEngine::UI
{
namespace
{

[[nodiscard]] UiScreenOperationResult MakeSuccess(
    UiScreenId screenId,
    UiDocumentId documentId,
    UiDocumentHandle document = UiDocumentHandle::kInvalid)
{
    UiScreenOperationResult result;
    result.screenId = std::move(screenId);
    result.documentId = std::move(documentId);
    result.document = document;
    return result;
}

[[nodiscard]] UiScreenOperationResult MakeDiagnostic(
    UiScreenDiagnosticCode code,
    UiDiagnosticSeverity severity,
    std::string message,
    UiScreenId screenId = {},
    UiDocumentId documentId = {},
    UiDocumentHandle document = UiDocumentHandle::kInvalid)
{
    UiScreenOperationResult result;
    result.code = code;
    result.severity = severity;
    result.message = std::move(message);
    result.screenId = std::move(screenId);
    result.documentId = std::move(documentId);
    result.document = document;
    return result;
}

[[nodiscard]] bool IsValidScreenId(const UiScreenId& id)
{
    return id.IsSet() && ValidateUiResourceName(id.value).Succeeded();
}

class UiScreenManager final : public IUiScreenManager
{
public:
    explicit UiScreenManager(IUiBackend& backend)
        : backend_(backend)
    {
    }

    [[nodiscard]] UiScreenOperationResult RegisterScreen(
        UiScreenDescriptor descriptor) override
    {
        if (!IsValidScreenId(descriptor.screenId))
        {
            return AddDiagnostic(MakeDiagnostic(
                UiScreenDiagnosticCode::InvalidScreenId,
                UiDiagnosticSeverity::Error,
                "UI screen id is invalid.",
                descriptor.screenId,
                descriptor.documentId));
        }

        const UiResourceIdValidationResult documentResult =
            ValidateUiDocumentId(descriptor.documentId);
        if (!documentResult.Succeeded())
        {
            return AddDiagnostic(MakeDiagnostic(
                UiScreenDiagnosticCode::InvalidDocumentId,
                UiDiagnosticSeverity::Error,
                documentResult.diagnostic,
                descriptor.screenId,
                descriptor.documentId));
        }

        if ((descriptor.modal && descriptor.overlay != UiOverlayPolicy::None) ||
            (!descriptor.modal && !descriptor.dismissOnBack))
            return AddDiagnostic(MakeDiagnostic(UiScreenDiagnosticCode::InvalidPresentation,
                UiDiagnosticSeverity::Error, "A passive overlay cannot be modal. Only menus have a back policy.",
                descriptor.screenId, descriptor.documentId));

        if (screens_.find(descriptor.screenId.value) != screens_.end())
        {
            return AddDiagnostic(MakeDiagnostic(
                UiScreenDiagnosticCode::DuplicateRegistration,
                UiDiagnosticSeverity::Warning,
                "UI screen is already registered.",
                descriptor.screenId,
                descriptor.documentId));
        }

        const UiScreenId screenId = descriptor.screenId;
        const UiDocumentId documentId = descriptor.documentId;
        screens_.emplace(
            screenId.value,
            ScreenEntry{std::move(descriptor), UiScreenState::Registered});

        if (screens_.at(screenId.value).descriptor.overlay == UiOverlayPolicy::GameplayOnly)
            gameplayOverlays_.push_back(screenId);

        if (screens_.at(screenId.value).descriptor.loadPolicy ==
            UiScreenLoadPolicy::Preload)
        {
            return LoadScreen(screenId);
        }

        return MakeSuccess(screenId, documentId);
    }

    [[nodiscard]] UiScreenOperationResult LoadScreen(
        const UiScreenId& screenId) override
    {
        ScreenEntry* screen = FindScreen(screenId);
        if (!screen)
        {
            return LastDiagnostic();
        }

        return LoadScreen(*screen, screen->descriptor.showOnLoad);
    }

    [[nodiscard]] UiScreenOperationResult ShowScreen(
        const UiScreenId& screenId) override
    {
        ScreenEntry* screen = FindScreen(screenId);
        if (!screen)
        {
            return LastDiagnostic();
        }

        if (screen->state == UiScreenState::Registered)
        {
            return LoadScreen(*screen, true);
        }

        if (screen->state == UiScreenState::Visible)
        {
            if (screen->descriptor.modal && menuStack_.back() != screenId)
                return AddDiagnostic(MakeDiagnostic(UiScreenDiagnosticCode::InvalidStateTransition,
                    UiDiagnosticSeverity::Error, "Menu is already below the active menu.", screenId));
            return MakeSuccess(
                screen->descriptor.screenId,
                screen->descriptor.documentId,
                screen->document);
        }

        if (screen->descriptor.overlay == UiOverlayPolicy::GameplayOnly && !menuStack_.empty())
        {
            screen->state = UiScreenState::Suspended;
            return MakeSuccess(screenId, screen->descriptor.documentId, screen->document);
        }
        if (screen->state != UiScreenState::LoadedHidden &&
            screen->state != UiScreenState::Suspended)
        {
            return AddDiagnostic(MakeDiagnostic(
                UiScreenDiagnosticCode::InvalidStateTransition,
                UiDiagnosticSeverity::Error,
                "UI screen cannot be shown from its current state.",
                screen->descriptor.screenId,
                screen->descriptor.documentId,
                screen->document));
        }

        const bool entering = screen->descriptor.modal && menuStack_.empty();
        if (entering && !SetGameplaySuspended(true)) return LastDiagnostic();

        bool presented;
        if (screen->descriptor.modal)
            presented = backend_.ShowModalDocument(screen->document);
        else if (screen->descriptor.overlay != UiOverlayPolicy::None)
            presented = backend_.ShowOverlayDocument(screen->document);
        else
            presented = backend_.ShowDocument(screen->document);
        if (!presented)
        {
            if (entering) (void)SetGameplaySuspended(false);
            return AddDiagnostic(MakeDiagnostic(
                UiScreenDiagnosticCode::BackendOperationFailed,
                UiDiagnosticSeverity::Error,
                "UI backend failed to show the screen document.",
                screen->descriptor.screenId,
                screen->descriptor.documentId,
                screen->document));
        }

        if (screen->descriptor.modal)
        {
            menuStack_.push_back(screenId);
        }
        screen->state = UiScreenState::Visible;
        return MakeSuccess(
            screen->descriptor.screenId,
            screen->descriptor.documentId,
            screen->document);
    }

    [[nodiscard]] UiScreenOperationResult HideScreen(
        const UiScreenId& screenId) override
    {
        ScreenEntry* screen = FindScreen(screenId);
        if (!screen)
        {
            return LastDiagnostic();
        }

        if (screen->state == UiScreenState::Registered)
        {
            return AddDiagnostic(MakeDiagnostic(
                UiScreenDiagnosticCode::InvalidStateTransition,
                UiDiagnosticSeverity::Error,
                "UI screen cannot be hidden before it is loaded.",
                screen->descriptor.screenId,
                screen->descriptor.documentId));
        }

        if (screen->state == UiScreenState::LoadedHidden ||
            screen->state == UiScreenState::Suspended)
        {
            screen->state = UiScreenState::LoadedHidden;
            return MakeSuccess(
                screen->descriptor.screenId,
                screen->descriptor.documentId,
                screen->document);
        }

        if (screen->descriptor.modal)
        {
            // Retire the handle so queued clicks cannot reach a reopened menu.
            return UnloadScreen(screenId);
        }

        if (!backend_.HideDocument(screen->document))
        {
            return AddDiagnostic(MakeDiagnostic(
                UiScreenDiagnosticCode::BackendOperationFailed,
                UiDiagnosticSeverity::Error,
                "UI backend failed to hide the screen document.",
                screen->descriptor.screenId,
                screen->descriptor.documentId,
                screen->document));
        }

        screen->state = UiScreenState::LoadedHidden;
        return MakeSuccess(
            screen->descriptor.screenId,
            screen->descriptor.documentId,
            screen->document);
    }

    [[nodiscard]] UiScreenOperationResult UnloadScreen(
        const UiScreenId& screenId) override
    {
        ScreenEntry* screen = FindScreen(screenId);
        if (!screen)
        {
            return LastDiagnostic();
        }

        if (screen->state == UiScreenState::Registered)
        {
            return MakeSuccess(
                screen->descriptor.screenId,
                screen->descriptor.documentId);
        }

        if (screen->descriptor.modal && screen->state == UiScreenState::Visible &&
            menuStack_.back() != screenId)
        {
            return AddDiagnostic(MakeDiagnostic(UiScreenDiagnosticCode::InvalidStateTransition,
                UiDiagnosticSeverity::Error, "Dismiss the active menu first.", screenId));
        }

        // Keep the last modal alive until the HUD has been restored successfully.
        const bool leaving = screen->descriptor.modal && screen->state == UiScreenState::Visible &&
            menuStack_.size() == 1;
        if (leaving && !SetGameplaySuspended(false)) return LastDiagnostic();
        const UiDocumentHandle document = screen->document;
        if (!backend_.UnloadDocument(document))
        {
            if (leaving) (void)SetGameplaySuspended(true);
            return AddDiagnostic(MakeDiagnostic(
                UiScreenDiagnosticCode::BackendOperationFailed,
                UiDiagnosticSeverity::Error,
                "UI backend failed to unload the screen document.",
                screen->descriptor.screenId,
                screen->descriptor.documentId,
                document));
        }

        if (screen->descriptor.modal && screen->state == UiScreenState::Visible)
        {
            menuStack_.pop_back();
            if (!menuStack_.empty()) backend_.RestoreModalFocus(ActiveMenuDocument());
        }
        screen->document = UiDocumentHandle::kInvalid;
        screen->state = UiScreenState::Registered;
        return MakeSuccess(
            screen->descriptor.screenId,
            screen->descriptor.documentId,
            document);
    }

    std::span<const UiScreenId> MenuStack() const noexcept override
    {
        return menuStack_;
    }

    UiScreenOperationResult NavigateBack() override
    {
        if (menuStack_.empty())
            return AddDiagnostic(MakeDiagnostic(UiScreenDiagnosticCode::NotInMenuStack,
                UiDiagnosticSeverity::Info, "No menu is open."));
        // Copy before unloading. The caller may also be borrowing MenuStack().back().
        const auto top = menuStack_.back();
        if (!screens_.at(top.value).descriptor.dismissOnBack) return Blocked(top);
        return UnloadScreen(top);
    }

    UiScreenOperationResult ReturnToMenu(const UiScreenId& target) override
    {
        const auto found = std::find(menuStack_.begin(), menuStack_.end(), target);
        if (found == menuStack_.end())
            return AddDiagnostic(MakeDiagnostic(UiScreenDiagnosticCode::NotInMenuStack,
                UiDiagnosticSeverity::Error, "Navigation target is not an open menu.", target));

        const auto depth = static_cast<std::size_t>(found - menuStack_.begin()) + 1;
        for (auto i = menuStack_.size(); i > depth; --i)
        {
            const auto& id = menuStack_[i - 1];
            if (!screens_.at(id.value).descriptor.dismissOnBack) return Blocked(id);
        }
        while (menuStack_.size() > depth)
        {
            auto result = NavigateBack();
            if (!result.Succeeded()) return result;
        }
        const auto& screen = screens_.at(target.value);
        return MakeSuccess(target, screen.descriptor.documentId, screen.document);
    }

    bool WantsVisible(const UiScreenId& screenId) const noexcept override
    {
        const auto it = screens_.find(screenId.value);
        return it != screens_.end() && (it->second.state == UiScreenState::Visible ||
                                      it->second.state == UiScreenState::Suspended);
    }

    UiDocumentHandle LoadedDocument(const UiScreenId& screenId) const noexcept override
    {
        const auto it = screens_.find(screenId.value);
        return it == screens_.end() ? UiDocumentHandle::kInvalid : it->second.document;
    }

    bool IsVisible(const UiScreenId& id, UiDocumentHandle document) const noexcept override
    {
        if (!id.IsSet())
            return std::any_of(screens_.begin(), screens_.end(), [document](const auto& item)
            {
                return item.second.state == UiScreenState::Visible && item.second.document == document;
            });
        const auto it = screens_.find(id.value);
        return it != screens_.end() && it->second.state == UiScreenState::Visible &&
            it->second.document == document;
    }

    bool ReloadActiveMenu() override
    {
        if (menuStack_.empty()) return false;
        auto& screen = screens_.at(menuStack_.back().value);
        const auto next = backend_.ReloadModalDocument(screen.document);
        if (!IsValid(next)) return false;
        screen.document = next;
        return true;
    }

    UiDocumentHandle ActiveMenuDocument() const noexcept override
    {
        return menuStack_.empty() ? UiDocumentHandle::kInvalid
            : screens_.at(menuStack_.back().value).document;
    }

    bool AcceptsEvent(const UiScreenId& source, UiDocumentHandle document) const override
    {
        if (!menuStack_.empty())
            return source == menuStack_.back() && document == ActiveMenuDocument();

        const auto it = screens_.find(source.value);
        // Handle-free events are also used by synthetic action maps.
        if (it == screens_.end())
        {
            if (!IsValid(document)) return true;
            if (source.IsSet()) return false;
            return std::any_of(screens_.begin(), screens_.end(), [document](const auto& entry)
            {
                const auto& item = entry.second;
                return item.document == document && item.state == UiScreenState::Visible &&
                       item.descriptor.overlay == UiOverlayPolicy::None;
            });
        }
        const auto& screen = it->second;
        if (screen.descriptor.modal || screen.descriptor.overlay != UiOverlayPolicy::None)
            return false;
        return !IsValid(document) || IsVisible(source, document);
    }

    void UnloadAll() override
    {
        // Teardown bypasses back policies and never reopens a suspended HUD.
        while (!menuStack_.empty())
        {
            auto& screen = screens_.at(menuStack_.back().value);
            (void)backend_.UnloadDocument(screen.document);
            screen.document = UiDocumentHandle::kInvalid;
            screen.state = UiScreenState::Registered;
            menuStack_.pop_back();
        }
        for (auto& [id, screen] : screens_)
        {
            (void)id;
            if (IsValid(screen.document))
            {
                (void)backend_.UnloadDocument(screen.document);
            }
            screen.document = UiDocumentHandle::kInvalid;
            screen.state = UiScreenState::Registered;
        }
    }

    [[nodiscard]] UiScreenSnapshot Snapshot() const override
    {
        UiScreenSnapshot snapshot;
        snapshot.diagnosticCount = diagnostics_.size();
        snapshot.menuStack = menuStack_;
        snapshot.screens.reserve(screens_.size());

        for (const auto& [id, screen] : screens_)
        {
            (void)id;
            snapshot.screens.push_back(UiScreenSnapshotEntry{
                screen.descriptor.screenId,
                screen.descriptor.documentId,
                screen.state,
                screen.document,
                IsValid(screen.document),
                screen.state == UiScreenState::Visible,
                diagnostics_.size(),
                screen.descriptor.overlay,
                screen.descriptor.modal,
                screen.descriptor.dismissOnBack,
            });
        }

        std::sort(
            snapshot.screens.begin(),
            snapshot.screens.end(),
            [](const UiScreenSnapshotEntry& lhs, const UiScreenSnapshotEntry& rhs)
            {
                return lhs.screenId.value < rhs.screenId.value;
            });

        return snapshot;
    }

    [[nodiscard]] const std::vector<UiScreenOperationResult>& Diagnostics()
        const noexcept override
    {
        return diagnostics_;
    }

    void ClearDiagnostics() noexcept override
    {
        diagnostics_.clear();
    }

private:
    struct ScreenEntry
    {
        UiScreenDescriptor descriptor;
        UiScreenState state = UiScreenState::Registered;
        UiDocumentHandle document = UiDocumentHandle::kInvalid;
    };

    UiScreenOperationResult Blocked(const UiScreenId& id)
    {
        return AddDiagnostic(MakeDiagnostic(UiScreenDiagnosticCode::BackBlocked,
            UiDiagnosticSeverity::Info, "This menu requires an explicit close action.", id));
    }

    bool SetGameplaySuspended(bool suspend)
    {
        const auto from = suspend ? UiScreenState::Visible : UiScreenState::Suspended;
        const auto to = suspend ? UiScreenState::Suspended : UiScreenState::Visible;
        std::vector<ScreenEntry*> changed;
        for (const auto& id : gameplayOverlays_)
        {
            auto& item = screens_.at(id.value);
            if (item.state != from) continue;
            const bool ok = suspend ? backend_.HideDocument(item.document)
                                    : backend_.ShowOverlayDocument(item.document);
            if (!ok)
            {
                for (auto it = changed.rbegin(); it != changed.rend(); ++it)
                {
                    auto& prior = **it;
                    const bool restored = suspend ? backend_.ShowOverlayDocument(prior.document)
                                                  : backend_.HideDocument(prior.document);
                    if (restored) prior.state = from;
                    else (void)OverlayFailure(prior);
                }
                (void)OverlayFailure(item);
                return false;
            }
            item.state = to;
            changed.push_back(&item);
        }
        return true;
    }

    UiScreenOperationResult OverlayFailure(const ScreenEntry& item)
    {
        return AddDiagnostic(MakeDiagnostic(UiScreenDiagnosticCode::BackendOperationFailed,
            UiDiagnosticSeverity::Error, "Failed to change gameplay overlay visibility.",
            item.descriptor.screenId, item.descriptor.documentId, item.document));
    }

    [[nodiscard]] ScreenEntry* FindScreen(const UiScreenId& screenId)
    {
        const auto it = screens_.find(screenId.value);
        if (it == screens_.end())
        {
            (void)AddDiagnostic(MakeDiagnostic(
                UiScreenDiagnosticCode::ScreenNotRegistered,
                UiDiagnosticSeverity::Error,
                "UI screen is not registered.",
                screenId));
            return nullptr;
        }

        return &it->second;
    }

    [[nodiscard]] UiScreenOperationResult LoadScreen(
        ScreenEntry& screen,
        bool showImmediately)
    {
        if (IsValid(screen.document))
        {
            return AddDiagnostic(MakeDiagnostic(
                UiScreenDiagnosticCode::DuplicateLoad,
                UiDiagnosticSeverity::Warning,
                "UI screen document is already loaded.",
                screen.descriptor.screenId,
                screen.descriptor.documentId,
                screen.document));
        }

        const UiDocumentHandle document = backend_.LoadDocument(
            UiDocumentRequest::FromDocumentId(
                screen.descriptor.documentId,
                showImmediately && !screen.descriptor.modal &&
                    screen.descriptor.overlay == UiOverlayPolicy::None,
                screen.descriptor.screenId));
        if (!IsValid(document))
        {
            return AddDiagnostic(MakeDiagnostic(
                UiScreenDiagnosticCode::BackendLoadFailed,
                UiDiagnosticSeverity::Error,
                "UI backend failed to load the screen document.",
                screen.descriptor.screenId,
                screen.descriptor.documentId));
        }

        screen.document = document;
        if (showImmediately && (screen.descriptor.modal ||
            screen.descriptor.overlay != UiOverlayPolicy::None))
        {
            screen.state = UiScreenState::LoadedHidden;
            return ShowScreen(screen.descriptor.screenId);
        }
        screen.state =
            showImmediately ? UiScreenState::Visible : UiScreenState::LoadedHidden;
        return MakeSuccess(
            screen.descriptor.screenId,
            screen.descriptor.documentId,
            document);
    }

    [[nodiscard]] UiScreenOperationResult AddDiagnostic(
        UiScreenOperationResult diagnostic)
    {
        diagnostics_.push_back(diagnostic);
        return diagnostic;
    }

    [[nodiscard]] UiScreenOperationResult LastDiagnostic() const
    {
        if (!diagnostics_.empty())
        {
            return diagnostics_.back();
        }

        return MakeDiagnostic(
            UiScreenDiagnosticCode::ScreenNotRegistered,
            UiDiagnosticSeverity::Error,
            "UI screen is not registered.");
    }

    std::vector<UiScreenId> gameplayOverlays_;
    std::vector<UiScreenId> menuStack_;
    IUiBackend& backend_;
    std::unordered_map<std::string, ScreenEntry> screens_;
    std::vector<UiScreenOperationResult> diagnostics_;
};

} // namespace

std::unique_ptr<IUiScreenManager> CreateUiScreenManager(IUiBackend& backend)
{
    return std::make_unique<UiScreenManager>(backend);
}

} // namespace SagaEngine::UI
