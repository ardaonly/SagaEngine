// SPDX-License-Identifier: MPL-2.0
/// @file IUiScreenManager.h
/// @brief Backend-neutral runtime UI screen management contract.

#pragma once

#include "SagaEngine/UI/IUiBackend.h"
#include "SagaEngine/UI/UiResourceIds.h"
#include "SagaEngine/UI/UiTypes.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace SagaEngine::UI
{

/// Loading policy declared by a screen descriptor.
enum class UiScreenLoadPolicy : std::uint8_t
{
    Manual = 0,
    Preload,
};

/// Runtime state tracked by the screen manager.
enum class UiScreenState : std::uint8_t
{
    Unregistered = 0,
    Registered,
    LoadedHidden,
    Visible,
    Suspended, ///< A requested gameplay overlay is covered by the modal stack.
};

/// Stable screen manager diagnostic codes.
enum class UiScreenDiagnosticCode : std::uint8_t
{
    None = 0,
    InvalidScreenId,
    InvalidDocumentId,
    DuplicateRegistration,
    ScreenNotRegistered,
    DuplicateLoad,
    BackendLoadFailed,
    BackendOperationFailed,
    InvalidStateTransition,
    InvalidPresentation,
    BackBlocked,
    NotInMenuStack,
};

/// Result of one screen manager operation.
struct UiScreenOperationResult
{
    UiScreenDiagnosticCode code = UiScreenDiagnosticCode::None;
    UiDiagnosticSeverity severity = UiDiagnosticSeverity::Info;
    std::string message;
    UiScreenId screenId;
    UiDocumentId documentId;
    UiDocumentHandle document = UiDocumentHandle::kInvalid;

    [[nodiscard]] bool Succeeded() const noexcept
    {
        return code == UiScreenDiagnosticCode::None;
    }
};

/// Passive displays never become input owners or participate in back navigation.
enum class UiOverlayPolicy : std::uint8_t
{
    None = 0,
    Persistent,   ///< Stays visible with or without a menu.
    GameplayOnly, ///< Suspended while any modal is open. Explicit hide cancels restoration.
};

/// Runtime screen registration descriptor.
struct UiScreenDescriptor
{
    UiScreenId screenId;
    UiDocumentId documentId;
    UiScreenLoadPolicy loadPolicy = UiScreenLoadPolicy::Manual;
    bool showOnLoad = false;
    bool modal = false; ///< An open menu captures input until dismissed.
    UiOverlayPolicy overlay = UiOverlayPolicy::None;
    bool dismissOnBack = true; ///< A dialog may require an explicit CloseScreen action.
};

/// Snapshot row for one registered screen.
struct UiScreenSnapshotEntry
{
    UiScreenId screenId;
    UiDocumentId documentId;
    UiScreenState state = UiScreenState::Unregistered;
    UiDocumentHandle document = UiDocumentHandle::kInvalid;
    bool documentHandleValid = false;
    bool visible = false;
    std::size_t diagnosticCount = 0;
    UiOverlayPolicy overlay = UiOverlayPolicy::None;
    bool modal = false;
    bool dismissOnBack = true;
};

/// Backend-neutral screen manager snapshot.
struct UiScreenSnapshot
{
    std::vector<UiScreenSnapshotEntry> screens;
    std::size_t diagnosticCount = 0;
    std::vector<UiScreenId> menuStack; ///< Bottom to top, independent of the live stack.
};

/// Owns runtime UI screen registration and backend document handles.
class IUiScreenManager
{
public:
    virtual ~IUiScreenManager() = default;

    [[nodiscard]] virtual UiScreenOperationResult RegisterScreen(
        UiScreenDescriptor descriptor) = 0;

    [[nodiscard]] virtual UiScreenOperationResult LoadScreen(
        const UiScreenId& screenId) = 0;

    [[nodiscard]] virtual UiScreenOperationResult ShowScreen(
        const UiScreenId& screenId) = 0;

    [[nodiscard]] virtual UiScreenOperationResult HideScreen(
        const UiScreenId& screenId) = 0;

    [[nodiscard]] virtual UiScreenOperationResult UnloadScreen(
        const UiScreenId& screenId) = 0;

    virtual void UnloadAll() = 0;

    [[nodiscard]] virtual UiScreenSnapshot Snapshot() const = 0;

    [[nodiscard]] virtual const std::vector<UiScreenOperationResult>&
    Diagnostics() const noexcept = 0;

    virtual void ClearDiagnostics() noexcept = 0;

    /// Open modal screens in presentation order. The last screen owns input.
    [[nodiscard]] virtual std::span<const UiScreenId> MenuStack() const noexcept = 0;

    /// Pop the top menu, respecting its dismissal policy.
    [[nodiscard]] virtual UiScreenOperationResult NavigateBack() = 0;

    /// Reveal an existing ancestor. Check the entire route before closing any menu.
    [[nodiscard]] virtual UiScreenOperationResult ReturnToMenu(const UiScreenId& target) = 0;

    /// Resolve event ownership before dispatch, including events queued before dismissal.
    [[nodiscard]] virtual bool AcceptsEvent(const UiScreenId& source,
                                             UiDocumentHandle document) const = 0;

    /// Includes a HUD suspended by the modal stack. No snapshot allocation.
    [[nodiscard]] virtual bool WantsVisible(const UiScreenId& screenId) const noexcept = 0;

    /// Query the current handle without loading the screen or retaining a stale handle.
    [[nodiscard]] virtual UiDocumentHandle LoadedDocument(
        const UiScreenId& screenId) const noexcept = 0;

    /// Check visibility and identity together before restoring a prior input owner.
    [[nodiscard]] virtual bool IsVisible(const UiScreenId& screenId,
                                         UiDocumentHandle document) const noexcept = 0;

    /// Only between frames, outside input dispatch.
    [[nodiscard]] virtual bool ReloadActiveMenu() { return false; }

    [[nodiscard]] virtual UiDocumentHandle ActiveMenuDocument() const noexcept = 0;
};

/// Create the default backend-neutral runtime UI screen manager.
[[nodiscard]] std::unique_ptr<IUiScreenManager> CreateUiScreenManager(
    IUiBackend& backend);

} // namespace SagaEngine::UI
