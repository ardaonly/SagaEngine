// SPDX-License-Identifier: MPL-2.0

#include "RuntimeRenderSession.h"

#include "RuntimeEvidenceSession.h"
#include "RuntimeLaunchSession.h"
#include "RuntimeScriptSession.h"
#include "RuntimeSpeechBubbles.h"
#include "RuntimeUiSession.h"

#include <SagaEngine/ECS/Components/LightComponents.h>

#include <SagaEngine/Input/Backends/IPlatformInputBackend.h>
#include <SagaEngine/Input/Haptics/HapticMixer.h>
#include <SagaEngine/Input/Mapping/DigitalActionMap.h>
#include <SagaEngine/Math/Mat4.h>
#include <SagaEngine/Math/Transform.h>
#include <SagaEngine/Platform/IWindow.h>
#include <SagaEngine/Platform/PlatformFactory.h>
#include <SagaEngine/Render/Assets/CookedRenderAssetLoader.h>
#include <SagaEngine/Render/Backend/DebugFont.h>
#include <SagaEngine/Render/Backend/RenderBackendFactory.h>
#include <SagaEngine/Render/Scene/RenderEnvironmentPresets.h>
#include <SagaEngine/Render/Scene/RenderView.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <thread>

namespace SagaRuntimeApp
{
namespace
{
using Json = nlohmann::json;
namespace Play = SagaRuntime::Play;

namespace Input = SagaEngine::Input;
}

struct RuntimeRenderSession::Impl
{
    RuntimeWorld* world;
    const std::map<std::string, std::filesystem::path>& artifacts;
    std::vector<Play::RuntimeDiagnostic>& diagnostics;
    std::unique_ptr<Saga::PlatformFactory> platform;
    std::unique_ptr<Saga::IWindow> window;
    std::unique_ptr<SagaEngine::Platform::IPlatformInputBackend> input;
    std::unique_ptr<SagaEngine::Render::Backend::IRenderBackend> backend;
    std::map<std::string, SagaEngine::Render::World::MeshId> meshes;
    std::map<std::string, SagaEngine::Render::World::MaterialId> materials;
    std::vector<SagaEngine::Render::TextureHandle> albedoTextures;
    RuntimeEvidenceSession evidence;
    std::size_t lastDrawCount = 0;
    Input::RawInputFrame raw;
    bool focused = true;
    bool focusLost = false;
    Saga::WindowMetrics metrics;
    /// When the previous frame was drawn, for auto exposure's easing.
    std::optional<std::chrono::steady_clock::time_point> lastFrame;
    /// The entity whose camera drew the previous frame: a switch to another
    /// one is a cut, so nothing of the old view lingers in the new one.
    std::optional<std::size_t> lastCamera;
    /// Speech bubbles: the lines objects say, drawn over the scene.
    SagaEngine::DebugDraw::Recorder speech{4096};
    RuntimeSpeechClock speechClock;
    std::vector<RuntimeSpeechLine> speechLines;
    /// Baked once, on the first bubble; its texture is uploaded again for
    /// each scene, because the scene's UI releases every overlay texture.
    std::optional<RuntimeSpeechFont> speechPixels;
    bool speechFontBaked = false;
    std::shared_ptr<SagaEngine::Render::Backend::DebugFont> speechFont;

    void RefreshSurface()
    {
        const auto next = window->GetMetrics();
        if (next.Drawable() && (next.pixelWidth != metrics.pixelWidth ||
                                next.pixelHeight != metrics.pixelHeight))
            backend->OnResize(next.pixelWidth, next.pixelHeight);
        metrics = next;
    }

    Impl(RuntimeWorld& sourceWorld,
         const std::map<std::string, std::filesystem::path>& sourceArtifacts,
         std::vector<Play::RuntimeDiagnostic>& sourceDiagnostics,
         std::filesystem::path capturePath)
        : world(&sourceWorld), artifacts(sourceArtifacts), diagnostics(sourceDiagnostics),
          evidence(std::move(capturePath)) {}

    void DropSpeechFont()
    {
        if (speechFont && backend)
            SagaEngine::Render::Backend::DestroyBackendOverlayTexture(*backend, speechFont->atlas);
        speechFont.reset();
        speechClock.Clear();
    }

    [[nodiscard]] bool EnsureSpeechFont()
    {
        if (speechFont) return true;
        if (!speechFontBaked)
        {
            speechFontBaked = true;
            const auto fonts = SystemSpeechFonts();
            const float ratio = metrics.ScaleX() > 0 ? metrics.ScaleX() : 1.0F;
            speechPixels = BuildSpeechFont(fonts, std::round(RuntimeSpeechStyle{}.textHeight * ratio));
        }
        if (!speechPixels || !backend) return false;
        SagaEngine::Render::Backend::RenderOverlayTextureDesc desc;
        desc.width = speechPixels->width;
        desc.height = speechPixels->height;
        desc.rowPitchBytes = speechPixels->width * 4U;
        const auto atlas = SagaEngine::Render::Backend::CreateBackendOverlayTexture(
            *backend, desc, speechPixels->rgba.data());
        if (!atlas) return false;
        auto font = std::make_shared<SagaEngine::Render::Backend::DebugFont>();
        font->metrics = speechPixels->metrics;
        font->atlas = atlas;
        speechFont = std::move(font);
        return true;
    }

    /// Puts a bubble over each shown object that is saying something.
    void AddSpeech(SagaEngine::Render::Scene::RenderView& view,
        const SagaEngine::Render::Scene::Camera& camera,
        const std::vector<SagaEngine::Math::AffineTransform>& transforms,
        const std::vector<SagaEngine::ECS::HierarchyState>& states,
        const std::uint32_t width, const std::uint32_t height)
    {
        speechLines.clear();
        const auto now = RuntimeSpeechClock::Clock::now();
        const auto& script = world->Script();
        for (std::size_t index = 0; index < transforms.size() && index < states.size(); ++index)
        {
            if (world->IsDestroyed(index) || !states[index].visible) continue;
            const auto* said = script.SpeechOf(RuntimeWorld::HandleAt(index));
            if (said == nullptr ||
                !speechClock.Showing(index, said->revision, said->seconds, now)) continue;
            const auto& transform = transforms[index];
            // Just above the top of an object of its own size.
            const float top = 0.5F * transform.yAxis.Length() + 0.25F;
            speechLines.push_back({transform.position + SagaEngine::Math::Vec3{0.0F, top, 0.0F},
                said->text});
            if (speechLines.size() == 64) break;
        }
        if (speechLines.empty() || !EnsureSpeechFont() || !speech.BeginFrame(0.0F)) return;
        (void)RecordSpeechBubbles(speech, speechLines, camera.viewProj,
            {static_cast<float>(width), static_cast<float>(height)}, speechFont->metrics,
            metrics.ScaleX());
        view.debugDraw = speech.Seal();
        view.debugFont = speechFont;
    }

    bool Fail(std::string code)
    {
        diagnostics.push_back({std::move(code), "Runtime render session failed.", {}});
        return false;
    }

    bool UploadResources()
    {
        for (const auto& entity : world->Definitions())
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
                auto loaded = SagaEngine::Render::LoadCookedMaterialArtifact(
                    artifacts.at(renderer.material.logicalId),
                    static_cast<SagaEngine::Render::ShaderTemplateHandle>(1));
                if (!loaded.Succeeded()) return Fail("Runtime.Render.MaterialInvalid");
                if (!loaded.UploadAlbedo(*backend, albedoTextures))
                    return Fail("Runtime.Render.AlbedoUploadFailed");
                const auto handle = backend->CreateMaterial(loaded.material);
                if (handle == SagaEngine::Render::World::MaterialId::kInvalid)
                    return Fail("Runtime.Render.MaterialUploadFailed");
                materials.emplace(renderer.material.logicalId, handle);
            }
        }
        return !meshes.empty() && !materials.empty();
    }
};

RuntimeRenderSession::RuntimeRenderSession(RuntimeWorld& world,
    const std::map<std::string, std::filesystem::path>& artifacts,
    std::vector<Play::RuntimeDiagnostic>& diagnostics, std::filesystem::path capturePath)
    : impl_(std::make_unique<Impl>(world, artifacts, diagnostics, std::move(capturePath))) {}

RuntimeRenderSession::~RuntimeRenderSession() { Shutdown(); }

bool RuntimeRenderSession::Initialize()
{
    impl_->raw.desktopOrder.emplace();
    impl_->focused = true;
    impl_->focusLost = false;
    impl_->platform = Saga::CreateSDLPlatformFactory();
    impl_->window = impl_->platform ? impl_->platform->CreateWindow() : nullptr;
    Saga::WindowDesc windowDesc;
    windowDesc.title = "SagaRuntime Play";
    windowDesc.width = 1280;
    windowDesc.height = 720;
    windowDesc.vsync = true;
    windowDesc.resizable = true;
    windowDesc.highDPI = true;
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
    impl_->metrics = impl_->window->GetMetrics();
    swapchain.width = impl_->metrics.pixelWidth;
    swapchain.height = impl_->metrics.pixelHeight;
    swapchain.vsync = true;
    if (!impl_->backend || !impl_->backend->Initialize(swapchain))
        return impl_->Fail("Runtime.Render.BackendInitFailed");
    impl_->window->SetRHIOwnsPresent(true);
    auto* session = impl_.get();
    impl_->window->SetOnFocusChanged([session](const bool focused)
    {
        session->focused = focused;
        if (focused) return;
        session->focusLost = true;
        if (session->input)
        {
            if (auto* mixer = session->input->Haptics()) mixer->SetFocused(false);
            session->input->SetCursorLocked(false);
            session->input->SetCursorVisible(true);
        }
    });
    return impl_->UploadResources();
}

bool RuntimeRenderSession::SetWorld(RuntimeWorld* world)
{
    impl_->DropSpeechFont();
    impl_->world = world;
    return !world || impl_->UploadResources();
}

void RuntimeRenderSession::Shutdown()
{
    if (!impl_) return;
    if (impl_->window)
    {
        impl_->window->SetOnFocusChanged({});
    }
    if (impl_->backend)
    {
        impl_->DropSpeechFont();
        for (const auto& [_, mesh] : impl_->meshes) impl_->backend->DestroyMesh(mesh);
        for (const auto& [_, material] : impl_->materials) impl_->backend->DestroyMaterial(material);
        for (auto texture : impl_->albedoTextures)
            impl_->backend->DestroyTexture(texture);
        impl_->albedoTextures.clear();
        impl_->backend->Shutdown();
        impl_->backend.reset();
    }
    if (impl_->input) { impl_->input->Shutdown(); impl_->input.reset(); }
    if (impl_->window) { impl_->window->Shutdown(); impl_->window.reset(); }
    impl_->platform.reset();
}

bool RuntimeRenderSession::ShouldClose() const noexcept
{ return !impl_->window || impl_->window->ShouldClose(); }

const Input::InputActionSet& RuntimeRenderSession::PollLogicalActions(
    RuntimeScriptInputPort& port, const std::string_view injectedAction, RuntimeUiSession* ui)
{
    impl_->window->PollEvents();
    impl_->RefreshSurface();
    // Discard a poll spanning focus loss and regain before resolving actions.
    const auto& metrics = impl_->metrics;
    const bool inactive = !impl_->focused || impl_->focusLost;
    if (auto* mixer = Haptics()) mixer->SetFocused(!inactive && metrics.Drawable());
    impl_->input->PollRawEvents(impl_->raw);
    if (!ui) return port.Poll(impl_->raw, inactive, injectedAction);

    SagaEngine::UI::UiInputFrameOptions options;
    options.focused = !inactive && metrics.Drawable();
    // The settings listener owns input for the whole capture frame.
    options.hostKeyboard = options.hostMouse = options.hostGamepad = port.Capturing();
    options.gamepadNavigation = true;
    options.navigateBackOnEscape = true;
    options.mapping = SagaEngine::UI::UiViewportMapping::Fit(
        {metrics.pixelWidth, metrics.pixelHeight}, metrics.width, metrics.height,
        metrics.pixelWidth, metrics.pixelHeight);
    const auto& routed = ui->RouteInput(impl_->raw, options);
    impl_->input->SetTextInputEnabled(routed.wantsTextInput);
    return port.Poll(routed.gameplay, !options.focused, injectedAction, &impl_->raw, ui->ButtonActions());
}

bool RuntimeRenderSession::ConsumeFocusLost() noexcept
{
    const bool value = impl_->focusLost;
    impl_->focusLost = false;
    return value;
}

Input::HapticMixer* RuntimeRenderSession::Haptics() noexcept
{
    return impl_->input ? impl_->input->Haptics() : nullptr;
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
{ return impl_->window ? impl_->metrics.pixelWidth : 0; }
std::uint32_t RuntimeRenderSession::Height() const noexcept
{ return impl_->window ? impl_->metrics.pixelHeight : 0; }

float RuntimeRenderSession::PixelRatio() const noexcept
{ return impl_->metrics.ScaleX(); }

bool RuntimeRenderSession::RequestResize(const std::uint32_t width, const std::uint32_t height)
{
    if (!impl_->window || !impl_->window->SetSize(width, height)) return false;
    // SetSize takes window units. PollLogicalActions refreshes the drawable.
    const auto size = impl_->window->GetMetrics();
    return size.width == width && size.height == height;
}

namespace
{
// Spot lights shine along their local -Y, like the directional light.
void AddLocalLight(SagaEngine::Render::Scene::RenderView& view,
    const SagaEngine::ECS::LocalLightComponent& source, const SagaEngine::Math::AffineTransform& transform)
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
    // Keep the event loop alive while minimized, without submitting a zero-sized target.
    if (!impl_->metrics.Drawable())
    {
        if (evidence) return impl_->Fail("Runtime.Render.EvidenceSurfaceUnavailable");
        // No present/vsync to pace this frame.
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
        return true;
    }
    SagaEngine::Render::Scene::RenderView view;
    view.environment = SagaEngine::Render::Scene::MakeOutdoorEnvironment();
    const auto now = std::chrono::steady_clock::now();
    if (impl_->lastFrame)
        view.frameSeconds = std::chrono::duration<float>(now - *impl_->lastFrame).count();
    impl_->lastFrame = now;
    std::uint32_t nextEntity = 0;
    if (!impl_->world) return impl_->Fail("Runtime.Render.WorldMissing");
    const auto& world = *impl_->world;
    const auto transforms = world.WorldTransforms();
    const auto states = world.WorldStates();
    const auto& entities = world.Definitions();
    const RuntimeEntityDefinition* cameraEntity = nullptr;
    std::size_t cameraIndex = 0;
    std::size_t lightIndex = 0;
    const SagaEngine::ECS::DirectionalLightComponent* directional = nullptr;
    for (std::size_t index = 0; index < entities.size(); ++index)
    {
        const auto& entity = entities[index];
        // the viewport still needs its camera if a script switches off the whole room
        if (entity.primaryCamera && !world.IsDestroyed(index))
        {
            cameraEntity = &entity;
            cameraIndex = index;
        }
        if (!states[index].visible) continue;
        if (const auto* light = world.DirectionalLight(index))
        {
            lightIndex = index;
            directional = light;
        }
        if (const auto* local = world.LocalLight(index))
            AddLocalLight(view, *local, transforms[index]);
        if (!entity.meshRenderer) continue;
        SagaEngine::Render::Scene::DrawItem item;
        item.entity = static_cast<SagaEngine::Render::World::RenderEntityId>(nextEntity++);
        item.mesh = impl_->meshes.at(entity.meshRenderer->mesh.logicalId);
        item.material = impl_->materials.at(entity.meshRenderer->material.logicalId);
        item.model = SagaEngine::Math::Mat4::FromAffine(transforms[index]);
        const auto tint = world.Tint(index);
        for (std::size_t channel = 0; channel < 4; ++channel)
            item.tint[channel] = tint[channel];
        view.drawItems.push_back(item);
    }
    if (!cameraEntity) return impl_->Fail("Runtime.Render.PrimaryCameraMissing");
    view.cameraCut = impl_->lastCamera && *impl_->lastCamera != cameraIndex;
    impl_->lastCamera = cameraIndex;
    const auto& transform = transforms[cameraIndex];
    SagaEngine::Render::Scene::Camera camera;
    camera.position = transform.position;
    const auto forward = transform.rotation.Rotate({0.0f, 0.0f, -1.0f});
    const auto up = transform.rotation.Rotate({0.0f, 1.0f, 0.0f});
    camera.view = SagaEngine::Math::Mat4::LookAtRH(camera.position, camera.position + forward, up);
    constexpr float pi = 3.14159265358979323846f;
    const float aspect = Height() ? static_cast<float>(Width()) / Height() : 1.0f;
    if (cameraEntity->orthographicSize > 0.0)
    {
        // A 2D camera shows a fixed height; the width follows the window.
        const auto halfHeight = static_cast<float>(cameraEntity->orthographicSize);
        camera.projection = SagaEngine::Math::Mat4::OrthoRH_ZO(
            -halfHeight * aspect, halfHeight * aspect, -halfHeight, halfHeight,
            static_cast<float>(cameraEntity->nearClip), static_cast<float>(cameraEntity->farClip));
    }
    else
        camera.projection = SagaEngine::Math::Mat4::PerspectiveRH_ZO(
            static_cast<float>(cameraEntity->verticalFovDegrees) * pi / 180.0f, aspect,
            static_cast<float>(cameraEntity->nearClip), static_cast<float>(cameraEntity->farClip));
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    if (directional)
    {
        const auto& lightTransform = transforms[lightIndex];
        view.lighting.directionalEnabled = true;
        view.lighting.shadowsEnabled = directional->castsShadows;
        view.lighting.directional.direction = lightTransform.rotation.Rotate({0.0f, -1.0f, 0.0f});
        view.lighting.directional.color = {directional->color[0], directional->color[1],
            directional->color[2]};
        view.lighting.directional.intensity = directional->intensity;
        view.lighting.ambient = {{1.0f, 1.0f, 1.0f}, 0.12f};
    }
    impl_->AddSpeech(view, camera, transforms, states, Width(), Height());
    impl_->backend->BeginFrame();
    impl_->backend->Submit(camera, view);
    if (ui && !ui->PrepareLayout(Width(), Height(), PixelRatio(), 1.0 / 60.0))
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
