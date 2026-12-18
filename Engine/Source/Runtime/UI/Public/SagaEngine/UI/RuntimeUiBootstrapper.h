// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeUiBootstrapper.h
/// @brief Backend-neutral runtime UI bootstrap and frame pump.

#pragma once

#include "SagaEngine/UI/IUiActionDispatcher.h"
#include "SagaEngine/UI/UiDataBinding.h"
#include "SagaEngine/UI/IUiBackend.h"
#include "SagaEngine/UI/IUiEventQueue.h"
#include "SagaEngine/UI/IUiInputRouter.h"
#include "SagaEngine/UI/IUiNamedActionHandler.h"
#include "SagaEngine/UI/IUiResourceProvider.h"
#include "SagaEngine/UI/IUiScreenManager.h"
#include "SagaEngine/UI/UiResourceIds.h"
#include "SagaEngine/UI/UiTypes.h"

#include "SagaEngine/Input/Frames/RawInputFrame.h"

#include <functional>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <string>
#include <utility>
#include <vector>

namespace SagaEngine::UI
{

struct UiRuntimeBootstrapResult;

/// Host policy for a single ordered input poll. No native event types cross this boundary.
struct UiInputFrameOptions
{
    UiViewportMapping mapping;
    bool focused = true; ///< False also discards a poll spanning focus loss and regain.
    bool hostMouse = false;
    bool hostKeyboard = false;
    /// Called on initial key-down after host capture. Return true to consume the shortcut.
    std::function<bool(Input::KeyCode)> shortcut;
    /// After host shortcuts, consume an initial Escape while a menu is active.
    bool navigateBackOnEscape = false;
    /// Modal menus exclusively own controllers. Passive screens leave them with gameplay.
    bool gamepadNavigation = false;
    bool hostGamepad = false;
    /// Called once per physical button press, before modal navigation.
    std::function<bool(Input::GamepadButton)> gamepadShortcut;
};

/// Reused by the context. Gameplay coordinates stay in window units.
struct UiInputFrameResult
{
    Input::RawInputFrame gameplay;
    bool wantsTextInput = false;
    struct Pointer
    {
        std::int32_t windowX, windowY, pixelX, pixelY;
    };
    std::optional<Pointer> lastPointer;
    std::size_t uiEvents = 0;
    std::size_t hostEvents = 0;
    std::size_t dispatchFailures = 0;
    /// Last deliberate UI input. Separate from the gameplay action map's preferred device.
    bool gamepadActive = false;
};

/// Package UI mount supplied by runtime/product composition.
struct UiRuntimePackageMount
{
    std::string packageId;
    std::filesystem::path root;
};

/// Runtime UI bootstrap diagnostic codes.
enum class UiRuntimeBootstrapDiagnosticCode : std::uint8_t
{
    None = 0,
    Disabled,
    MissingBackend,
    ContentMountFailed,
    PackageMountFailed,
    BackendInitializeFailed,
    ScreenRegisterFailed,
    ScreenShowFailed,
    InvalidVerifiedResources,
};

/// One runtime UI bootstrap diagnostic.
struct UiRuntimeBootstrapDiagnostic
{
    UiRuntimeBootstrapDiagnosticCode code =
        UiRuntimeBootstrapDiagnosticCode::None;
    UiDiagnosticSeverity severity = UiDiagnosticSeverity::Info;
    std::string message;
    std::filesystem::path path;
    UiScreenId screenId;
    UiDocumentId documentId;
};

/// Runtime UI startup request.
struct UiRuntimeBootstrapRequest
{
    bool enabled = true;
    std::unique_ptr<IUiBackend> backend;
    UiViewport viewport;
    std::string contextName = "SagaRuntimeUi";
    std::filesystem::path contentRoot;
    std::vector<UiRuntimePackageMount> packageMounts;
    UiScreenId startupScreenId =
        UiScreenId::FromString("connect_screen");
    UiDocumentId startupDocumentId =
        UiDocumentId::FromContent("connect_screen");
    bool showStartupScreen = true;
    /// The host owns the renderer and must keep it alive until Shutdown.
    Render::Backend::IRenderOverlaySubmission* overlaySubmission = nullptr;
    std::vector<std::filesystem::path> fontPaths;

    /// When supplied, replaces the legacy single startup screen. Preload entries
    /// are loaded in order. Manual entries remain registered until requested.
    std::vector<UiScreenDescriptor> screens;

    /// Packaged launches pass the host-verified id table and exact file allowlist
    /// together. They cannot be combined with loose content or package mounts.
    std::map<std::string, std::filesystem::path> verifiedDocuments;
    std::vector<std::filesystem::path> verifiedResourcePaths;
    /// Optional source for the verified table. Paths use /mount/name syntax.
    /// The host validates package integrity before supplying the source.
    std::shared_ptr<const Resources::IVirtualFileSystem> virtualFileSystem;
};

/// Owns runtime UI backend, resource provider, and screen manager.
class UiRuntimeContext final
{
public:
    ~UiRuntimeContext();

    UiRuntimeContext(UiRuntimeContext&&) noexcept;
    UiRuntimeContext& operator=(UiRuntimeContext&&) noexcept;

    UiRuntimeContext(const UiRuntimeContext&) = delete;
    UiRuntimeContext& operator=(const UiRuntimeContext&) = delete;

    /// Replace the complete set. Invalid registrations leave the current bindings intact.
    /// Pass an empty set to disconnect. Bound elements have a single writer.
    [[nodiscard]] bool SetBindings(UiBindingSet bindings);
    [[nodiscard]] const UiBindingReport& LastBindingReport() const noexcept;

    /// Refresh bindings before layout. Failed refreshes block rendering until recovery.
    bool Update(double deltaSeconds);

    /// Render the active runtime UI context.
    [[nodiscard]] bool Render();

    /// Release screen and backend state. Safe to call multiple times.
    void Shutdown();

    /// Register and present project-defined HUDs and modal menus.
    [[nodiscard]] IUiScreenManager& Screens() noexcept;

    /// Close the top menu. Returns false when none is open or dismissal fails.
    [[nodiscard]] bool NavigateBack();

    /// Route an input sample once. Forward captured input to the backend;
    /// gameplayBlocked remains authoritative even when the widget ignores it.
    [[nodiscard]] UiInputRoutingResult SubmitInput(const UiInputEvent& event);

    /// Route before resolving gameplay actions. The result is valid until the next poll.
    /// The source frame and returned gameplay frame must be distinct.
    [[nodiscard]] const UiInputFrameResult& RouteInputFrame(
        const Input::RawInputFrame& raw, const UiInputFrameOptions& options = {});

    /// Update runtime UI dimensions and device pixel ratio after a resize.
    void SetViewport(UiViewport viewport);

    /// Resolve the screen's current document for each operation, including after reload.
    [[nodiscard]] bool SetElementText(const UiScreenId& screen,
        std::string_view elementId, std::string_view text);
    [[nodiscard]] std::optional<UiElementBounds> ElementBounds(
        const UiScreenId& screen, std::string_view elementId) const;
    /// Applies to current and future screens. Keeps focus, input and bindings intact.
    [[nodiscard]] bool SetColorScheme(UiColorScheme scheme);
    /// Notify current and future screens without resizing the canvas or rebuilding UI.
    [[nodiscard]] bool SetAccessibility(UiAccessibilityPreferences preferences);
    [[nodiscard]] UiInteractionSnapshot Interaction() const;
    [[nodiscard]] UiRenderStats LastRenderStats() const noexcept;

    /// Return the screen manager snapshot.
    [[nodiscard]] UiScreenSnapshot Snapshot() const;

    /// Return the runtime UI input router.
    [[nodiscard]] IUiInputRouter& InputRouter() noexcept;

    /// Return the runtime UI input router.
    [[nodiscard]] const IUiInputRouter& InputRouter() const noexcept;

    /// Return the runtime UI action dispatcher.
    [[nodiscard]] IUiActionDispatcher& ActionDispatcher() noexcept;

    /// Return the runtime UI action dispatcher.
    [[nodiscard]] const IUiActionDispatcher& ActionDispatcher() const noexcept;

    /// Return the runtime UI named action handler registry.
    [[nodiscard]] IUiNamedActionHandlerRegistry&
    NamedActionHandlerRegistry() noexcept;

    /// Return the runtime UI named action handler registry.
    [[nodiscard]] const IUiNamedActionHandlerRegistry&
    NamedActionHandlerRegistry() const noexcept;

    /// Register one runtime UI action binding.
    [[nodiscard]] UiActionDispatchResult RegisterActionBinding(
        UiActionBinding binding);

    /// Register a runtime UI action map.
    [[nodiscard]] std::vector<UiActionDispatchResult> RegisterActionMap(
        const UiActionMap& actionMap);

    /// Queue one backend-neutral UI event for deterministic tests or demos.
    [[nodiscard]] bool QueueUiEventForTesting(UiEvent event);

    /// Return queued UI events without clearing them.
    [[nodiscard]] std::vector<UiEvent> PollEvents() const;

    /// Return queued UI events and clear the queue.
    [[nodiscard]] std::vector<UiEvent> DrainEvents();

    /// Drain queued UI events and dispatch them through action bindings.
    [[nodiscard]] std::vector<UiActionDispatchResult> DispatchUiEvents();

    /// Return and clear named actions emitted by action dispatch.
    [[nodiscard]] std::vector<UiNamedAction> DrainNamedActions();

    /// Register one runtime UI named action handler.
    [[nodiscard]] UiNamedActionHandlerResult RegisterNamedActionHandler(
        UiActionId actionId,
        std::shared_ptr<IUiNamedActionHandler> handler);

    /// Drain emitted named actions and invoke registered handlers.
    [[nodiscard]] std::vector<UiNamedActionHandlerResult>
    DispatchNamedActions();

    /// Return UI action diagnostics.
    [[nodiscard]] const std::vector<UiActionDiagnostic>& ActionDiagnostics()
        const noexcept;

    /// Clear UI action diagnostics.
    void ClearActionDiagnostics() noexcept;

    /// Return UI named action handler diagnostics.
    [[nodiscard]] const std::vector<UiNamedActionHandlerDiagnostic>&
    NamedActionHandlerDiagnostics() const noexcept;

    /// Clear UI named action handler diagnostics.
    void ClearNamedActionHandlerDiagnostics() noexcept;

    /// Return UI event queue diagnostics.
    [[nodiscard]] const std::vector<UiEventDiagnostic>& EventDiagnostics()
        const noexcept;

    /// Clear UI event queue diagnostics.
    void ClearEventDiagnostics() noexcept;

    /// Return bootstrap diagnostics retained by this context.
    [[nodiscard]] const std::vector<UiRuntimeBootstrapDiagnostic>&
    Diagnostics() const noexcept;

private:
    struct Impl;

    explicit UiRuntimeContext(std::unique_ptr<Impl> impl);

    std::unique_ptr<Impl> impl_;

    friend UiRuntimeBootstrapResult BootstrapRuntimeUi(
        UiRuntimeBootstrapRequest request);
};

/// Runtime UI bootstrap result.
struct UiRuntimeBootstrapResult
{
    std::unique_ptr<UiRuntimeContext> context;
    std::vector<UiRuntimeBootstrapDiagnostic> diagnostics;
    bool disabled = false;

    [[nodiscard]] bool Succeeded() const noexcept
    {
        return disabled || context != nullptr;
    }
};

/// Build and start a runtime UI context.
[[nodiscard]] UiRuntimeBootstrapResult BootstrapRuntimeUi(
    UiRuntimeBootstrapRequest request);

} // namespace SagaEngine::UI
