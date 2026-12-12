// SPDX-License-Identifier: MPL-2.0

#include "RuntimeRenderSession.h"

#include "RuntimeEvidenceSession.h"
#include "RuntimeLaunchSession.h"
#include "RuntimeScriptSession.h"
#include "RuntimeUiSession.h"

#include <SagaEngine/ECS/Components/LightComponents.h>

#include <SagaEngine/Input/Backends/IPlatformInputBackend.h>
#include <SagaEngine/Input/Frames/RawInputFrame.h>
#include <SagaEngine/Math/Mat4.h>
#include <SagaEngine/Math/Transform.h>
#include <SagaEngine/Platform/IWindow.h>
#include <SagaEngine/Platform/PlatformFactory.h>
#include <SagaEngine/Render/Assets/CookedRenderAssetLoader.h>
#include <SagaEngine/Render/Backend/RenderBackendFactory.h>
#include <SagaEngine/Render/Scene/RenderEnvironmentPresets.h>
#include <SagaEngine/Render/Scene/RenderView.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace SagaRuntimeApp
{
namespace
{
using Json = nlohmann::json;
namespace Play = SagaRuntime::Play;

std::string LogicalControl(const SagaEngine::Input::KeyCode code)
{
    const auto value = static_cast<std::uint16_t>(code);
    if (value >= static_cast<std::uint16_t>(SagaEngine::Input::KeyCode::A) &&
        value <= static_cast<std::uint16_t>(SagaEngine::Input::KeyCode::Z))
        return std::string(1, static_cast<char>('A' + value - 1));
    switch (code)
    {
        case SagaEngine::Input::KeyCode::Enter: return "Enter";
        case SagaEngine::Input::KeyCode::Space: return "Space";
        case SagaEngine::Input::KeyCode::Escape: return "Escape";
        default: return {};
    }
}

}

struct RuntimeRenderSession::Impl
{
    RuntimeWorld& world;
    const std::map<std::string, std::filesystem::path>& artifacts;
    std::vector<Play::RuntimeDiagnostic>& diagnostics;
    std::unique_ptr<Saga::PlatformFactory> platform;
    std::unique_ptr<Saga::IWindow> window;
    std::unique_ptr<SagaEngine::Platform::IPlatformInputBackend> input;
    std::unique_ptr<SagaEngine::Render::Backend::IRenderBackend> backend;
    std::map<std::string, SagaEngine::Render::World::MeshId> meshes;
    std::map<std::string, SagaEngine::Render::World::MaterialId> materials;
    RuntimeEvidenceSession evidence;
    std::size_t lastDrawCount = 0;
    std::set<std::string> heldActions;
    bool focusLost = false;
    std::uint32_t viewportWidth = 0;
    std::uint32_t viewportHeight = 0;

    Impl(RuntimeWorld& sourceWorld,
         const std::map<std::string, std::filesystem::path>& sourceArtifacts,
         std::vector<Play::RuntimeDiagnostic>& sourceDiagnostics,
         std::filesystem::path capturePath)
        : world(sourceWorld), artifacts(sourceArtifacts), diagnostics(sourceDiagnostics),
          evidence(std::move(capturePath)) {}

    bool Fail(std::string code)
    {
        diagnostics.push_back({std::move(code), "Runtime render session failed.", {}});
        return false;
    }

    bool UploadResources()
    {
        for (const auto& entity : world.Definitions())
        {
            if (!entity.meshRenderer) continue;
            const auto& renderer = *entity.meshRenderer;
            for (const auto& identity : {renderer.mesh, renderer.material})
            {
                const auto found = artifacts.find(identity.logicalId);
                Json artifact;
                try
                {
                    if (found == artifacts.end()) throw std::runtime_error("asset path missing");
                    artifact = Json::parse(RuntimeLaunchSession::ReadFile(found->second));
                }
                catch (const std::exception&) { return Fail("Runtime.Render.AssetHashMismatch"); }
                if (artifact.value("artifactId", std::string{}) != identity.logicalId ||
                    artifact.value("contentHash", std::string{}) != identity.hash)
                    return Fail("Runtime.Render.AssetHashMismatch");
            }
            if (!meshes.contains(renderer.mesh.logicalId))
            {
                const auto loaded = SagaEngine::Render::LoadCookedMeshArtifact(
                    artifacts.at(renderer.mesh.logicalId));
                if (!loaded.Succeeded()) return Fail("Runtime.Render.MeshInvalid");
                const auto handle = backend->CreateMesh(loaded.asset);
                if (handle == SagaEngine::Render::World::MeshId::kInvalid)
                    return Fail("Runtime.Render.MeshUploadFailed");
                meshes.emplace(renderer.mesh.logicalId, handle);
            }
            if (!materials.contains(renderer.material.logicalId))
            {
                const auto loaded = SagaEngine::Render::LoadCookedMaterialArtifact(
                    artifacts.at(renderer.material.logicalId),
                    static_cast<SagaEngine::Render::ShaderTemplateHandle>(1));
                if (!loaded.Succeeded()) return Fail("Runtime.Render.MaterialInvalid");
                const auto handle = backend->CreateMaterial(loaded.material);
                if (handle == SagaEngine::Render::World::MaterialId::kInvalid)
                    return Fail("Runtime.Render.MaterialUploadFailed");
                materials.emplace(renderer.material.logicalId, handle);
            }
        }
        return !meshes.empty() && !materials.empty();
    }

    /// World transform of every entity, by entity id. A destroyed entity has
    /// no transform left and counts as identity; its children are destroyed
    /// with it, so nothing drawn depends on that.
    std::map<std::string, SagaEngine::Math::Transform> WorldTransforms() const
    {
        const auto& entities = world.Definitions();
        std::map<std::string, std::size_t> byId;
        for (std::size_t index = 0; index < entities.size(); ++index)
            byId.emplace(entities[index].entityId, index);
        std::map<std::string, SagaEngine::Math::Transform> result;
        const auto resolve = [&](const auto& self, const std::size_t index)
            -> SagaEngine::Math::Transform
        {
            const auto& entity = entities[index];
            if (const auto found = result.find(entity.entityId); found != result.end()) return found->second;
            const auto* local = world.LocalTransform(index);
            auto value = local != nullptr ? *local : SagaEngine::Math::Transform::Identity();
            if (entity.parentEntityId)
                value = self(self, byId.at(*entity.parentEntityId)).CombineWith(value);
            result.emplace(entity.entityId, value);
            return value;
        };
        for (std::size_t index = 0; index < entities.size(); ++index) (void)resolve(resolve, index);
        return result;
    }
};

RuntimeRenderSession::RuntimeRenderSession(RuntimeWorld& world,
    const std::map<std::string, std::filesystem::path>& artifacts,
    std::vector<Play::RuntimeDiagnostic>& diagnostics, std::filesystem::path capturePath)
    : impl_(std::make_unique<Impl>(world, artifacts, diagnostics, std::move(capturePath))) {}

RuntimeRenderSession::~RuntimeRenderSession() { Shutdown(); }

bool RuntimeRenderSession::Initialize()
{
    impl_->platform = Saga::CreateSDLPlatformFactory();
    impl_->window = impl_->platform ? impl_->platform->CreateWindow() : nullptr;
    Saga::WindowDesc windowDesc;
    windowDesc.title = "SagaRuntime Play";
    windowDesc.width = 1280;
    windowDesc.height = 720;
    windowDesc.vsync = true;
    windowDesc.resizable = true;
    if (!impl_->window || !impl_->window->Init(windowDesc))
        return impl_->Fail("Runtime.Render.WindowInitFailed");
    impl_->input = SagaEngine::Platform::CreateSDLInputBackend(impl_->window->GetNativeHandle());
    if (!impl_->input || !impl_->input->Initialize())
        return impl_->Fail("Runtime.Input.BackendInitFailed");
    SagaEngine::Render::Backend::RenderBackendConfig config;
    config.preferredAPI = SagaEngine::Render::Backend::GraphicsBackendAPI::kNativePortable;
    impl_->backend = SagaEngine::Render::Backend::CreateRenderBackend(config);
    SagaEngine::Render::Backend::SwapchainDesc swapchain;
    swapchain.nativeWindow = impl_->window->GetOSNativeHandle();
    swapchain.width = impl_->window->GetWidth();
    swapchain.height = impl_->window->GetHeight();
    swapchain.vsync = true;
    if (!impl_->backend || !impl_->backend->Initialize(swapchain))
        return impl_->Fail("Runtime.Render.BackendInitFailed");
    impl_->viewportWidth = swapchain.width;
    impl_->viewportHeight = swapchain.height;
    impl_->window->SetRHIOwnsPresent(true);
    auto* session = impl_.get();
    impl_->window->SetOnResize([session](std::uint32_t width, std::uint32_t height)
    {
        if (!width || !height) return;
        session->viewportWidth = width;
        session->viewportHeight = height;
        session->backend->OnResize(width, height);
    });
    impl_->window->SetOnFocusChanged([session](const bool focused)
    {
        if (focused) return;
        session->focusLost = true;
        session->heldActions.clear();
        if (session->input)
        {
            session->input->SetCursorLocked(false);
            session->input->SetCursorVisible(true);
        }
    });
    return impl_->UploadResources();
}

void RuntimeRenderSession::Shutdown()
{
    if (!impl_) return;
    if (impl_->window)
    {
        impl_->window->SetOnResize({});
        impl_->window->SetOnFocusChanged({});
    }
    if (impl_->backend)
    {
        for (const auto& [_, mesh] : impl_->meshes) impl_->backend->DestroyMesh(mesh);
        for (const auto& [_, material] : impl_->materials) impl_->backend->DestroyMaterial(material);
        impl_->backend->Shutdown();
        impl_->backend.reset();
    }
    if (impl_->input) { impl_->input->Shutdown(); impl_->input.reset(); }
    if (impl_->window) { impl_->window->Shutdown(); impl_->window.reset(); }
    impl_->platform.reset();
}

bool RuntimeRenderSession::ShouldClose() const noexcept
{ return !impl_->window || impl_->window->ShouldClose(); }

std::vector<std::string> RuntimeRenderSession::PollLogicalActions(
    const Play::RuntimeInputMapArtifact& inputMap,
    const std::string_view injectedAction)
{
    impl_->window->PollEvents();
    SagaEngine::Input::RawInputFrame raw;
    impl_->input->PollRawEvents(raw);
    std::vector<std::string> actions;
    const auto applyKey = [&](std::string_view control, bool pressed, bool repeat)
    {
        if (control.empty()) return;
        for (const auto& action : inputMap.actions)
            for (const auto& binding : action.bindings)
            {
                if (binding.device != "Keyboard" || binding.control != control) continue;
                if (pressed)
                {
                    impl_->heldActions.insert(action.actionId);
                    if (!repeat) actions.push_back(action.actionId);
                }
                else impl_->heldActions.erase(action.actionId);
            }
    };
    for (const auto& key : raw.keys)
        applyKey(LogicalControl(key.code), key.pressed, key.repeat);

    // Smoke input uses the same binding resolution without posting an OS event.
    if (!injectedAction.empty())
    {
        for (const auto& action : inputMap.actions)
        {
            if (action.actionId != injectedAction || action.bindings.empty()) continue;
            const auto& binding = action.bindings.front();
            if (binding.device == "Keyboard") applyKey(binding.control, true, false);
            break;
        }
    }
    return actions;
}

const std::set<std::string>& RuntimeRenderSession::HeldLogicalActions() const noexcept
{
    return impl_->heldActions;
}

bool RuntimeRenderSession::ConsumeFocusLost() noexcept
{
    const bool value = impl_->focusLost;
    impl_->focusLost = false;
    return value;
}

void RuntimeRenderSession::ReleaseCursor() noexcept
{
    if (!impl_->input) return;
    impl_->input->SetCursorLocked(false);
    impl_->input->SetCursorVisible(true);
}

SagaEngine::Render::Backend::IRenderOverlaySubmission*
RuntimeRenderSession::OverlaySubmission() noexcept
{
    return dynamic_cast<SagaEngine::Render::Backend::IRenderOverlaySubmission*>(impl_->backend.get());
}

std::uint32_t RuntimeRenderSession::Width() const noexcept
{ return impl_->window ? impl_->viewportWidth : 0; }
std::uint32_t RuntimeRenderSession::Height() const noexcept
{ return impl_->window ? impl_->viewportHeight : 0; }

bool RuntimeRenderSession::RequestResize(const std::uint32_t width, const std::uint32_t height)
{
    if (!impl_->window || !impl_->window->SetSize(width, height)) return false;
    impl_->window->PollEvents();
    return impl_->viewportWidth == width && impl_->viewportHeight == height;
}

namespace
{
// Spot lights shine along their local -Y, like the directional light.
void AddLocalLight(SagaEngine::Render::Scene::RenderView& view,
    const SagaEngine::ECS::LocalLightComponent& source, const SagaEngine::Math::Transform& transform)
{
    constexpr double degreesToRadians = 3.14159265358979323846 / 180.0;
    SagaEngine::Render::Scene::LocalLightData light;
    light.type = source.spot ? SagaEngine::Render::Scene::LocalLightType::Spot
                             : SagaEngine::Render::Scene::LocalLightType::Point;
    light.position = transform.position;
    light.direction = transform.rotation.Rotate({0.0f, -1.0f, 0.0f});
    light.color = {static_cast<float>(source.color[0]), static_cast<float>(source.color[1]),
        static_cast<float>(source.color[2])};
    light.intensity = static_cast<float>(source.intensity);
    light.range = static_cast<float>(source.range);
    light.innerConeCos = static_cast<float>(
        std::cos(static_cast<double>(source.innerConeDegrees) * 0.5 * degreesToRadians));
    light.outerConeCos = static_cast<float>(
        std::cos(static_cast<double>(source.outerConeDegrees) * 0.5 * degreesToRadians));
    view.lighting.localLights.push_back(light);
}
} // namespace

bool RuntimeRenderSession::RenderFrame(
    RuntimeUiSession* ui, const RuntimeEvidenceCaptureRequest* evidence)
{
    const auto transforms = impl_->WorldTransforms();
    SagaEngine::Render::Scene::RenderView view;
    view.environment = SagaEngine::Render::Scene::MakeOutdoorEnvironment();
    std::uint32_t nextEntity = 0;
    const auto& world = impl_->world;
    const auto& entities = world.Definitions();
    const RuntimeEntityDefinition* cameraEntity = nullptr;
    const RuntimeEntityDefinition* lightEntity = nullptr;
    const SagaEngine::ECS::DirectionalLightComponent* directional = nullptr;
    for (std::size_t index = 0; index < entities.size(); ++index)
    {
        const auto& entity = entities[index];
        // A destroyed entity is neither a camera nor a light any more.
        if (world.IsDestroyed(index)) continue;
        const bool active = world.IsActive(index);
        if (entity.primaryCamera) cameraEntity = &entity;
        if (const auto* light = world.DirectionalLight(index))
        {
            lightEntity = &entity;
            directional = light;
        }
        if (const auto* local = world.LocalLight(index); active && local != nullptr)
            AddLocalLight(view, *local, transforms.at(entity.entityId));
        if (!active || !world.IsVisible(index) || !entity.meshRenderer) continue;
        SagaEngine::Render::Scene::DrawItem item;
        item.entity = static_cast<SagaEngine::Render::World::RenderEntityId>(nextEntity++);
        item.mesh = impl_->meshes.at(entity.meshRenderer->mesh.logicalId);
        item.material = impl_->materials.at(entity.meshRenderer->material.logicalId);
        item.model = SagaEngine::Math::Mat4::FromTransform(transforms.at(entity.entityId));
        const auto tint = world.Tint(index);
        for (std::size_t channel = 0; channel < 4; ++channel)
            item.tint[channel] = tint[channel];
        view.drawItems.push_back(item);
    }
    if (!cameraEntity) return impl_->Fail("Runtime.Render.PrimaryCameraMissing");
    const auto& transform = transforms.at(cameraEntity->entityId);
    SagaEngine::Render::Scene::Camera camera;
    camera.position = transform.position;
    const auto forward = transform.rotation.Rotate({0.0f, 0.0f, -1.0f});
    const auto up = transform.rotation.Rotate({0.0f, 1.0f, 0.0f});
    camera.view = SagaEngine::Math::Mat4::LookAtRH(camera.position, camera.position + forward, up);
    constexpr float pi = 3.14159265358979323846f;
    camera.projection = SagaEngine::Math::Mat4::PerspectiveRH_ZO(
        static_cast<float>(cameraEntity->verticalFovDegrees) * pi / 180.0f,
        Height() ? static_cast<float>(Width()) / Height() : 1.0f,
        static_cast<float>(cameraEntity->nearClip), static_cast<float>(cameraEntity->farClip));
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    if (lightEntity)
    {
        const auto& lightTransform = transforms.at(lightEntity->entityId);
        view.lighting.directionalEnabled = true;
        view.lighting.shadowsEnabled = directional->castsShadows;
        view.lighting.shadow = SagaEngine::Render::Scene::MakeGameShadowSettings();
        view.lighting.directional.direction = lightTransform.rotation.Rotate({0.0f, -1.0f, 0.0f});
        view.lighting.directional.color = {directional->color[0], directional->color[1],
            directional->color[2]};
        view.lighting.directional.intensity = directional->intensity;
        view.lighting.ambient = {{1.0f, 1.0f, 1.0f}, 0.12f};
    }
    impl_->backend->BeginFrame();
    impl_->backend->Submit(camera, view);
    if (ui && !ui->PrepareLayout(Width(), Height(), 1.0F, 1.0 / 60.0))
        return impl_->Fail("Runtime.UI.RenderFailed");
    if (evidence)
    {
        if (!ui) return impl_->Fail("Runtime.Render.EvidenceUiMissing");
        auto frameEvidence = *evidence;
        const auto bounds = ui->PromptBounds();
        if (!bounds || !impl_->evidence.BeginNamedFrame(
                *impl_->backend, frameEvidence, *bounds, ui->PixelRatio()))
            return impl_->Fail("Runtime.Render.PreOverlayEvidenceCaptureFailed");
    }
    if (ui && !ui->SubmitOverlay()) return impl_->Fail("Runtime.UI.RenderFailed");
    if (evidence && !impl_->evidence.EndNamedFrame(
            *impl_->backend, ui->LastDrawCallCount()))
        return impl_->Fail("Runtime.Render.PostOverlayEvidenceCaptureFailed");
    impl_->backend->EndFrame();
    impl_->lastDrawCount = view.DrawCount();
    return true;
}

bool RuntimeRenderSession::HasMeaningfulPixels() const noexcept
{ return impl_->evidence.HasMeaningfulPixels(); }
std::size_t RuntimeRenderSession::LastDrawCount() const noexcept { return impl_->lastDrawCount; }
const std::vector<RuntimeEvidenceCaptureRecord>&
RuntimeRenderSession::EvidenceRecords() const noexcept { return impl_->evidence.Records(); }

} // namespace SagaRuntimeApp
