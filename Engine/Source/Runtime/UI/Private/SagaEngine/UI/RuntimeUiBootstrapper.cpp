// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeUiBootstrapper.cpp
/// @brief Backend-neutral runtime UI bootstrap implementation.

#include "SagaEngine/UI/RuntimeUiBootstrapper.h"

#include "UiInputStream.h"
#include "UiDataBindings.h"

#include <algorithm>
#include <utility>

namespace SagaEngine::UI
{
namespace
{

void AddDiagnostic(
    std::vector<UiRuntimeBootstrapDiagnostic>& diagnostics,
    UiRuntimeBootstrapDiagnosticCode code,
    UiDiagnosticSeverity severity,
    std::string message,
    std::filesystem::path path = {},
    UiScreenId screenId = {},
    UiDocumentId documentId = {})
{
    diagnostics.push_back(UiRuntimeBootstrapDiagnostic{
        code,
        severity,
        std::move(message),
        std::move(path),
        std::move(screenId),
        std::move(documentId),
    });
}

void AddScreenDiagnostic(
    std::vector<UiRuntimeBootstrapDiagnostic>& diagnostics,
    UiRuntimeBootstrapDiagnosticCode code,
    const UiScreenOperationResult& screenResult)
{
    AddDiagnostic(
        diagnostics,
        code,
        screenResult.severity,
        screenResult.message,
        {},
        screenResult.screenId,
        screenResult.documentId);
}

bool ValidateVerifiedResources(UiRuntimeBootstrapRequest& request)
{
    auto& paths = request.verifiedResourcePaths;
    if (paths.empty() && request.verifiedDocuments.empty()) return !request.virtualFileSystem;
    if (request.verifiedDocuments.empty() || paths.empty() ||
        !request.contentRoot.empty() || !request.packageMounts.empty())
        return false;

    // The launch host has already checked the hashes. Preserve its exact set
    // for RML, relative stylesheet references and font loading.
    if (request.virtualFileSystem)
    {
        for (const auto& path : paths)
            if (!UiBackendConfig::IsVirtualResourcePath(path)) return false;
    }
    std::sort(paths.begin(), paths.end());
    if (paths.front().empty() || std::adjacent_find(paths.begin(), paths.end()) != paths.end())
        return false;
    const auto allowed = [&](const auto& path)
    {
        return std::binary_search(paths.begin(), paths.end(), path);
    };
    for (const auto& [id, path] : request.verifiedDocuments)
        if (!ValidateUiResourceName(id).Succeeded() || !allowed(path))
            return false;
    return std::all_of(request.fontPaths.begin(), request.fontPaths.end(), allowed);
}

} // namespace

struct UiRuntimeContext::Impl
{
    std::unique_ptr<IUiBackend> backend;
    std::shared_ptr<IUiResourceProvider> resourceProvider;
    std::unique_ptr<IUiScreenManager> screenManager;
    std::unique_ptr<IUiInputRouter> inputRouter;
    std::unique_ptr<IUiActionDispatcher> actionDispatcher;
    std::unique_ptr<IUiNamedActionHandlerRegistry> namedActionHandlers;
    std::shared_ptr<IUiEventQueue> eventQueue;
    std::vector<UiRuntimeBootstrapDiagnostic> diagnostics;
    UiInputStream inputStream;
    UiDataBindings bindings;
    bool shutdown = false;
};

UiRuntimeContext::UiRuntimeContext(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl))
{
}

UiRuntimeContext::~UiRuntimeContext()
{
    Shutdown();
}

UiRuntimeContext::UiRuntimeContext(UiRuntimeContext&&) noexcept = default;

UiRuntimeContext& UiRuntimeContext::operator=(
    UiRuntimeContext&&) noexcept = default;

bool UiRuntimeContext::SetBindings(UiBindingSet bindings)
{
    return impl_ && !impl_->shutdown &&
        impl_->bindings.Configure(std::move(bindings), *impl_->screenManager);
}

const UiBindingReport& UiRuntimeContext::LastBindingReport() const noexcept
{
    static const UiBindingReport empty;
    return impl_ ? impl_->bindings.report : empty;
}

bool UiRuntimeContext::Update(double deltaSeconds)
{
    if (!impl_ || !impl_->backend || impl_->shutdown) return false;
    if (!impl_->bindings.Apply(*impl_->screenManager, *impl_->backend)) return false;
    impl_->backend->Update(deltaSeconds);
    return true;
}

bool UiRuntimeContext::Render()
{
    if (!impl_ || !impl_->backend || impl_->shutdown)
    {
        return false;
    }

    return impl_->bindings.ready && impl_->backend->Render();
}

void UiRuntimeContext::Shutdown()
{
    if (!impl_ || impl_->shutdown)
    {
        return;
    }

    if (impl_->screenManager)
    {
        impl_->bindings = {};
        impl_->screenManager->UnloadAll();
        impl_->namedActionHandlers.reset();
        impl_->actionDispatcher.reset();
        impl_->screenManager.reset();
    }

    if (impl_->backend)
    {
        impl_->backend->Shutdown();
        impl_->backend.reset();
    }

    impl_->resourceProvider.reset();
    impl_->inputRouter.reset();
    impl_->eventQueue.reset();
    impl_->shutdown = true;
}

IUiScreenManager& UiRuntimeContext::Screens() noexcept
{
    return *impl_->screenManager;
}

bool UiRuntimeContext::NavigateBack()
{
    if (!impl_ || !impl_->screenManager || impl_->screenManager->MenuStack().empty())
        return false;
    return impl_->screenManager->NavigateBack().Succeeded();
}

UiInputRoutingResult UiRuntimeContext::SubmitInput(const UiInputEvent& event)
{
    if (!impl_ || !impl_->inputRouter || !impl_->backend)
        return {};
    const auto result = impl_->inputRouter->RouteInput(event);
    if (result.uiReceivesInput)
        (void)impl_->backend->SubmitInput(event);
    return result;
}

const UiInputFrameResult& UiRuntimeContext::RouteInputFrame(
    const Input::RawInputFrame& raw, const UiInputFrameOptions& options)
{
    static const UiInputFrameResult empty;
    if (!impl_ || impl_->shutdown) return empty;
    return impl_->inputStream.Route(*this, *impl_->backend, raw, options);
}

void UiRuntimeContext::SetViewport(UiViewport viewport)
{
    if (impl_ && impl_->backend)
        impl_->backend->SetViewport(viewport);
}

bool UiRuntimeContext::SetElementText(const UiScreenId& screen,
    std::string_view elementId, std::string_view text)
{
    if (!impl_ || !impl_->screenManager) return false;
    const auto document = impl_->screenManager->LoadedDocument(screen);
    return IsValid(document) && !impl_->bindings.OwnsElement(screen, elementId) &&
           impl_->backend->SetDocumentElementText(document, elementId, text);
}

std::optional<UiElementBounds> UiRuntimeContext::ElementBounds(
    const UiScreenId& screen, std::string_view elementId) const
{
    if (!impl_ || !impl_->screenManager) return std::nullopt;
    const auto document = impl_->screenManager->LoadedDocument(screen);
    if (!IsValid(document)) return std::nullopt;
    return impl_->backend->GetDocumentElementBounds(document, elementId);
}

bool UiRuntimeContext::SetAccessibility(UiAccessibilityPreferences preferences)
{
    return impl_ && !impl_->shutdown && impl_->backend && impl_->backend->SetAccessibility(preferences);
}

bool UiRuntimeContext::SetColorScheme(UiColorScheme scheme)
{
    return impl_ && impl_->backend && impl_->backend->SetColorScheme(scheme);
}

UiInteractionSnapshot UiRuntimeContext::Interaction() const
{
    return impl_ && impl_->backend ? impl_->backend->Interaction() : UiInteractionSnapshot{};
}

UiRenderStats UiRuntimeContext::LastRenderStats() const noexcept
{
    return impl_ && impl_->backend ? impl_->backend->LastRenderStats() : UiRenderStats{};
}

UiScreenSnapshot UiRuntimeContext::Snapshot() const
{
    if (!impl_ || !impl_->screenManager)
    {
        return {};
    }

    return impl_->screenManager->Snapshot();
}

IUiInputRouter& UiRuntimeContext::InputRouter() noexcept
{
    return *impl_->inputRouter;
}

const IUiInputRouter& UiRuntimeContext::InputRouter() const noexcept
{
    return *impl_->inputRouter;
}

IUiActionDispatcher& UiRuntimeContext::ActionDispatcher() noexcept
{
    return *impl_->actionDispatcher;
}

const IUiActionDispatcher& UiRuntimeContext::ActionDispatcher() const noexcept
{
    return *impl_->actionDispatcher;
}

IUiNamedActionHandlerRegistry&
UiRuntimeContext::NamedActionHandlerRegistry() noexcept
{
    return *impl_->namedActionHandlers;
}

const IUiNamedActionHandlerRegistry&
UiRuntimeContext::NamedActionHandlerRegistry() const noexcept
{
    return *impl_->namedActionHandlers;
}

UiActionDispatchResult UiRuntimeContext::RegisterActionBinding(
    UiActionBinding binding)
{
    if (!impl_ || !impl_->actionDispatcher)
    {
        UiActionDispatchResult result;
        result.code = UiActionDiagnosticCode::InvalidBinding;
        result.severity = UiDiagnosticSeverity::Error;
        result.message = "Runtime UI action dispatcher is unavailable.";
        result.actionId = std::move(binding.actionId);
        result.actionType = binding.actionType;
        result.targetScreenId = std::move(binding.targetScreenId);
        return result;
    }

    return impl_->actionDispatcher->RegisterBinding(std::move(binding));
}

std::vector<UiActionDispatchResult> UiRuntimeContext::RegisterActionMap(
    const UiActionMap& actionMap)
{
    if (!impl_ || !impl_->actionDispatcher)
    {
        return {};
    }

    return impl_->actionDispatcher->RegisterActionMap(actionMap);
}

bool UiRuntimeContext::QueueUiEventForTesting(UiEvent event)
{
    if (!impl_ || !impl_->eventQueue)
    {
        return false;
    }

    return impl_->eventQueue->PushEvent(std::move(event));
}

std::vector<UiEvent> UiRuntimeContext::PollEvents() const
{
    if (!impl_ || !impl_->eventQueue)
    {
        return {};
    }

    return impl_->eventQueue->PollEvents();
}

std::vector<UiEvent> UiRuntimeContext::DrainEvents()
{
    if (!impl_ || !impl_->eventQueue)
    {
        return {};
    }

    return impl_->eventQueue->DrainEvents();
}

std::vector<UiActionDispatchResult> UiRuntimeContext::DispatchUiEvents()
{
    if (!impl_ || !impl_->eventQueue || !impl_->actionDispatcher)
    {
        return {};
    }

    return impl_->actionDispatcher->DispatchEvents(
        impl_->eventQueue->DrainEvents());
}

std::vector<UiNamedAction> UiRuntimeContext::DrainNamedActions()
{
    if (!impl_ || !impl_->actionDispatcher)
    {
        return {};
    }

    return impl_->actionDispatcher->DrainNamedActions();
}

UiNamedActionHandlerResult UiRuntimeContext::RegisterNamedActionHandler(
    UiActionId actionId,
    std::shared_ptr<IUiNamedActionHandler> handler)
{
    if (!impl_ || !impl_->namedActionHandlers)
    {
        UiNamedActionHandlerResult result;
        result.code = UiNamedActionHandlerDiagnosticCode::InvalidAction;
        result.severity = UiDiagnosticSeverity::Error;
        result.message =
            "Runtime UI named action handler registry is unavailable.";
        result.context.actionId = std::move(actionId);
        return result;
    }

    return impl_->namedActionHandlers->RegisterHandler(
        std::move(actionId),
        std::move(handler));
}

std::vector<UiNamedActionHandlerResult>
UiRuntimeContext::DispatchNamedActions()
{
    if (!impl_ || !impl_->actionDispatcher || !impl_->namedActionHandlers)
    {
        return {};
    }

    return impl_->namedActionHandlers->DispatchNamedActions(
        impl_->actionDispatcher->DrainNamedActions());
}

const std::vector<UiActionDiagnostic>&
UiRuntimeContext::ActionDiagnostics() const noexcept
{
    static const std::vector<UiActionDiagnostic> kEmptyDiagnostics;
    if (!impl_ || !impl_->actionDispatcher)
    {
        return kEmptyDiagnostics;
    }

    return impl_->actionDispatcher->Diagnostics();
}

void UiRuntimeContext::ClearActionDiagnostics() noexcept
{
    if (impl_ && impl_->actionDispatcher)
    {
        impl_->actionDispatcher->ClearDiagnostics();
    }
}

const std::vector<UiNamedActionHandlerDiagnostic>&
UiRuntimeContext::NamedActionHandlerDiagnostics() const noexcept
{
    static const std::vector<UiNamedActionHandlerDiagnostic> kEmptyDiagnostics;
    if (!impl_ || !impl_->namedActionHandlers)
    {
        return kEmptyDiagnostics;
    }

    return impl_->namedActionHandlers->Diagnostics();
}

void UiRuntimeContext::ClearNamedActionHandlerDiagnostics() noexcept
{
    if (impl_ && impl_->namedActionHandlers)
    {
        impl_->namedActionHandlers->ClearDiagnostics();
    }
}

const std::vector<UiEventDiagnostic>&
UiRuntimeContext::EventDiagnostics() const noexcept
{
    static const std::vector<UiEventDiagnostic> kEmptyDiagnostics;
    if (!impl_ || !impl_->eventQueue)
    {
        return kEmptyDiagnostics;
    }

    return impl_->eventQueue->Diagnostics();
}

void UiRuntimeContext::ClearEventDiagnostics() noexcept
{
    if (impl_ && impl_->eventQueue)
    {
        impl_->eventQueue->ClearDiagnostics();
    }
}

const std::vector<UiRuntimeBootstrapDiagnostic>&
UiRuntimeContext::Diagnostics() const noexcept
{
    return impl_->diagnostics;
}

UiRuntimeBootstrapResult BootstrapRuntimeUi(
    UiRuntimeBootstrapRequest request)
{
    UiRuntimeBootstrapResult result;
    if (!request.enabled)
    {
        result.disabled = true;
        AddDiagnostic(
            result.diagnostics,
            UiRuntimeBootstrapDiagnosticCode::Disabled,
            UiDiagnosticSeverity::Info,
            "Runtime UI bootstrap is disabled.");
        return result;
    }

    if (!request.backend)
    {
        AddDiagnostic(
            result.diagnostics,
            UiRuntimeBootstrapDiagnosticCode::MissingBackend,
            UiDiagnosticSeverity::Error,
            "Runtime UI bootstrap requires a UI backend.");
        return result;
    }

    if (!ValidateVerifiedResources(request))
    {
        AddDiagnostic(result.diagnostics, UiRuntimeBootstrapDiagnosticCode::InvalidVerifiedResources,
            UiDiagnosticSeverity::Error, "Invalid or mixed verified UI resources.");
        return result;
    }

    if (request.screens.empty())
    {
        request.screens.push_back({request.startupScreenId, request.startupDocumentId,
            UiScreenLoadPolicy::Preload, request.showStartupScreen});
    }
    const auto& first = request.screens.front();
    UiBackendConfig backendConfig;
    if (!request.verifiedDocuments.empty())
    {
        const auto initial = request.verifiedDocuments.find(first.documentId.name);
        backendConfig.virtualFileSystem = std::move(request.virtualFileSystem);
        if (!backendConfig.virtualFileSystem && initial != request.verifiedDocuments.end())
            backendConfig.assetRoot = initial->second.parent_path();
        backendConfig.verifiedResourcePaths = std::move(request.verifiedResourcePaths);
    }
    else if (!request.contentRoot.empty())
        backendConfig.assetRoot = request.contentRoot / "UI";

    std::unique_ptr<UiRuntimeContext::Impl> impl =
        std::make_unique<UiRuntimeContext::Impl>();
    impl->backend = std::move(request.backend);
    impl->resourceProvider = CreateDefaultUiResourceProvider(std::move(request.verifiedDocuments));
    impl->eventQueue = CreateUiEventQueue();
    impl->namedActionHandlers = CreateUiNamedActionHandlerRegistry();

    if (!request.contentRoot.empty())
    {
        const UiResourceMountResult mountResult =
            impl->resourceProvider->MountContentRoot(request.contentRoot);
        if (!mountResult.Succeeded())
        {
            AddDiagnostic(
                result.diagnostics,
                UiRuntimeBootstrapDiagnosticCode::ContentMountFailed,
                UiDiagnosticSeverity::Error,
                mountResult.diagnostic,
                request.contentRoot,
                first.screenId,
                first.documentId);
            return result;
        }
    }

    for (const UiRuntimePackageMount& mount : request.packageMounts)
    {
        const UiResourceMountResult mountResult =
            impl->resourceProvider->MountPackageRoot(mount.packageId, mount.root);
        if (!mountResult.Succeeded())
        {
            AddDiagnostic(
                result.diagnostics,
                UiRuntimeBootstrapDiagnosticCode::PackageMountFailed,
                UiDiagnosticSeverity::Error,
                mountResult.diagnostic,
                mount.root,
                first.screenId,
                first.documentId);
            return result;
        }
    }

    backendConfig.viewport = request.viewport;
    backendConfig.overlaySubmission = request.overlaySubmission;
    backendConfig.fontPaths = std::move(request.fontPaths);
    backendConfig.resourceProvider = impl->resourceProvider;
    backendConfig.eventSink = impl->eventQueue;
    backendConfig.contextName = request.contextName;

    // Keep the original bootstrap code and screen identity while surfacing the
    // resource that failed, including dependencies opened inside a document.
    const auto explainReadFailure = [&]
    {
        const auto& messages = impl->backend->Diagnostics();
        for (auto it = messages.rbegin(); it != messages.rend(); ++it)
        {
            if (it->code != UiDiagnosticCode::ResourceReadFailed) continue;
            auto& failure = result.diagnostics.back();
            failure.path = it->path;
            failure.message += " " + it->message + " (" + it->path.generic_string() + ")";
            break;
        }
    };

    if (!impl->backend->Initialize(backendConfig))
    {
        AddDiagnostic(
            result.diagnostics,
            UiRuntimeBootstrapDiagnosticCode::BackendInitializeFailed,
            UiDiagnosticSeverity::Error,
            "Runtime UI backend failed to initialize.",
            {},
            first.screenId,
            first.documentId);
        explainReadFailure();
        return result;
    }

    impl->screenManager = CreateUiScreenManager(*impl->backend);
    impl->inputRouter = CreateUiInputRouter(*impl->screenManager, impl->backend.get());
    impl->actionDispatcher = CreateUiActionDispatcher(*impl->screenManager);

    for (auto& screen : request.screens)
    {
        const auto registration = impl->screenManager->RegisterScreen(std::move(screen));
        if (registration.Succeeded()) continue;
        const bool loadFailed = registration.code == UiScreenDiagnosticCode::BackendLoadFailed ||
                                registration.code == UiScreenDiagnosticCode::BackendOperationFailed;
        AddScreenDiagnostic(result.diagnostics,
            loadFailed ? UiRuntimeBootstrapDiagnosticCode::ScreenShowFailed
                       : UiRuntimeBootstrapDiagnosticCode::ScreenRegisterFailed,
            registration);
        if (loadFailed) explainReadFailure();
        impl->screenManager->UnloadAll();
        impl->backend->Shutdown();
        return result;
    }

    impl->diagnostics = result.diagnostics;
    result.context = std::unique_ptr<UiRuntimeContext>(
        new UiRuntimeContext(std::move(impl)));
    return result;
}

} // namespace SagaEngine::UI
