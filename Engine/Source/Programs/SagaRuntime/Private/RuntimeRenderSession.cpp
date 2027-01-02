// SPDX-License-Identifier: MPL-2.0

#include "RuntimeRenderSession.h"
#include "RuntimeAudioSession.h"

#include "RuntimeEvidenceSession.h"
#include "RuntimeLaunchSession.h"
#include "RuntimePlayWarnings.h"
#include "RuntimeCamera2D.h"
#include "RuntimeCameraRig.h"
#include "RuntimeCharacters.h"
#include "RuntimeGraphics.h"
#include "RuntimeScreenFit.h"
#include "RuntimeScriptSession.h"
#include "RuntimeSpriteAnimator.h"
#include "RuntimeUiSession.h"

#include <SagaEngine/ECS/Components/LightComponents.h>
#include <SagaEngine/Core/Platform/ProcessPaths.h>

#include <SagaEngine/Input/Backends/IPlatformInputBackend.h>
#include <SagaEngine/Input/Haptics/HapticMixer.h>
#include <SagaEngine/Input/Mapping/DigitalActionMap.h>
#include <SagaEngine/Math/Mat4.h>
#include <SagaEngine/Math/Transform.h>
#include <SagaEngine/Platform/IWindow.h>
#include <SagaEngine/Platform/PlatformFactory.h>
#include <SagaEngine/Render/Assets/CookedRenderAssetLoader.h>
#include <SagaEngine/Render/Backend/RenderBackendFactory.h>
#include <SagaEngine/Render/Scene/RenderEnvironmentPresets.h>
#include <SagaEngine/Render/Scene/RenderView.h>
#include <SagaEngine/Render/Scene/SpriteFacing.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>

namespace SagaRuntimeApp
{
namespace
{
/// The draw order of a sprite seen from above, standing at height `y`:
/// lower on the screen is drawn over higher up, a centimeter at a time, and
/// its own order only breaks ties.
[[nodiscard]] std::int32_t OrderSeenFromAbove(const double y, const std::int32_t order) noexcept
{
    const auto centimeters = std::isfinite(y) ? std::clamp(std::round(-y * 100.0), -3.0e7, 3.0e7) : 0.0;
    return static_cast<std::int32_t>(centimeters) * 64 + std::clamp(order, -31, 31);
}

using Json = nlohmann::json;
namespace Play = SagaRuntime::Play;

namespace Input = SagaEngine::Input;

// Editor Play has no adjacent export settings. Only a packaged runtime
// reads identity from beside its own bin directory, never from the cwd.
void ApplyGameIdentity(Saga::WindowDesc& window)
{
    const auto binary = SagaEngine::Core::CurrentExecutablePath();
    if (binary.empty()) return;
    const auto data = binary.parent_path().parent_path();
    const auto file = data / "StandaloneRun.saga.json";
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error) ||
        std::filesystem::file_size(file, error) > 65536 || error) return;
    std::ifstream input(file, std::ios::binary);
    if (!input) return;
    const auto run = Json::parse(input, nullptr, false);
    if (!run.is_object() || !run.contains("schemaVersion") || run.at("schemaVersion") != 1) return;
    if (const auto title = run.find("title"); title != run.end() && title->is_string())
    {
        const auto& value = title->get_ref<const std::string&>();
        if (!value.empty() && value.size() <= 256 && value.find('\0') == std::string::npos)
            window.title = value;
    }
#ifdef _WIN32
    if (const auto icon = run.find("iconExecutable"); icon != run.end() && icon->is_string())
    {
        const auto& name = icon->get_ref<const std::string&>();
        if (name.empty() || name.size() > 132 || !name.ends_with(".exe") ||
            name.find_first_of("/\\:") != std::string::npos || name.find('\0') != std::string::npos) return;
        const auto image = data.parent_path() / SagaEngine::Core::PathFromUtf8(name);
        if (std::filesystem::is_regular_file(std::filesystem::symlink_status(image, error)))
            window.iconExecutable = SagaEngine::Core::PathToUtf8(image);
    }
#endif
}
}

struct RuntimeRenderSession::Impl
{
    RuntimeWorld* world;
    const std::map<std::string, std::filesystem::path>& artifacts;
    std::shared_ptr<const Play::ContentPack> contentPack;
    std::vector<Play::RuntimeDiagnostic>& diagnostics;
    std::unique_ptr<Saga::PlatformFactory> platform;
    std::unique_ptr<Saga::IWindow> window;
    std::unique_ptr<SagaEngine::Platform::IPlatformInputBackend> input;
    std::unique_ptr<SagaEngine::Render::Backend::IRenderBackend> backend;
    std::map<std::string, SagaEngine::Render::World::MeshId> meshes;
    std::map<std::string, SagaEngine::Render::World::MaterialId> materials;
    std::vector<SagaEngine::Render::TextureHandle> albedoTextures;
    /// The picture of each material that has one, by its logical id.
    std::map<std::string, SagaEngine::Render::TextureHandle> materialPictures;
    /// A round spot for decals without a picture; made when first needed.
    SagaEngine::Render::TextureHandle spot = SagaEngine::Render::TextureHandle::kInvalid;
    RuntimeEvidenceSession evidence;
    std::size_t lastDrawCount = 0;
    Input::RawInputFrame raw;
    bool focused = true;
    bool focusLost = false;
    /// Whether this session holds the cursor in the window for a script.
    bool cursorLocked = false;
    Saga::WindowMetrics metrics;
    /// Set by UseGraphicsSettings; the choice is made in Initialize.
    bool useGraphicsSettings = false;
    std::filesystem::path graphicsFile;
    RuntimeGraphicsOptions graphicsOptions;
    std::optional<RuntimeGraphicsChoice> graphics;
    /// The project's screen, set by UseScreen.
    std::optional<SagaRuntime::Play::GameScreenSettings> screen;
    /// When the previous frame was drawn, for auto exposure's easing.
    std::optional<std::chrono::steady_clock::time_point> lastFrame;
    /// Each entity's place in its sprite flipbook, by entity index.
    /// Where each 2D camera looks from, by entity index.
    std::vector<SagaRuntime::Play::RuntimeCamera2DState> cameras2D;
    /// What the Camera package asks for, when the game uses it.
    const RuntimeCameraRig* cameraRig = nullptr;
    /// What the Graphics package asks for, when the game uses it.
    RuntimeGraphics* look = nullptr;
    WebcamOverlay webcamOverlay;
    // Additional views own their swap chains and device-specific resource IDs.
    // The game, its input, animation clock and overlays have a single owner.
    std::array<std::unique_ptr<RuntimeRenderSession>, RuntimeWindows::kViews> views;
    int slot = 0;
    RuntimeGraphics::Entity cameraOverride{};
    std::vector<Play::RuntimeSpriteFrame> spriteFrames;
    /// The animated characters; every view draws the same ones.
    std::shared_ptr<RuntimeCharacters> characters = std::make_shared<RuntimeCharacters>();
    /// When a script last changed the player's settings. They are saved once
    /// they rest, so dragging a slider does not write a file every frame.
    std::optional<std::chrono::steady_clock::time_point> settingsChanged;
    /// The entity whose camera drew the previous frame: a switch to another
    /// one is a cut, so nothing of the old view lingers in the new one.
    std::optional<std::size_t> lastCamera;
    /// The camera that drew the previous frame, as a click needs it: what the
    /// player clicked on is what they saw.
    struct ClickCamera
    {
        std::array<float, 3> position{}, forward{}, up{}, right{};
        float tanHalfFov = 0.0f; ///< 0 for an orthographic camera.
        float orthoHalfHeight = 0.0f;
        float aspect = 1.0f;
        float nearClip = 0.0f;
        float farClip = 0.0f;
    };
    std::optional<ClickCamera> clickCamera;
    /// Where the last poll's first left click went down, in window points.
    std::optional<std::array<float, 2>> click;

    /// The color over the screen as the game goes from one scene to the
    /// next: how much of it covers the picture, and since when it clears.
    struct ScreenFade
    {
        float amount = 0.0f;
        std::array<float, 3> color{0.0f, 0.0f, 0.0f};
        /// The seconds the leaving scene gave its arrival.
        float leavingFadeIn = 0.0f;
        std::optional<std::chrono::steady_clock::time_point> clearingSince;
        float clearingSeconds = 0.0f;
    };
    ScreenFade fade;
    /// A square over the whole view, drawn in the fade's color.
    std::optional<SagaEngine::Render::World::MeshId> fadeMesh;
    std::optional<SagaEngine::Render::World::MaterialId> fadeMaterial;

    /// How much of the fade covers the screen now.
    float FadeAmount(const std::chrono::steady_clock::time_point now)
    {
        if (!fade.clearingSince) return fade.amount;
        const auto passed = std::chrono::duration<float>(now - *fade.clearingSince).count();
        const auto left = 1.0f - passed / fade.clearingSeconds;
        if (left > 0.0f) return std::min(left, 1.0f);
        fade.clearingSince.reset();
        fade.amount = 0.0f;
        return 0.0f;
    }

    /// Uploads the fade's square once: a flat, unlit, see-through square
    /// from -1 to 1, drawn from both sides and never written to depth.
    bool MakeFadeSquare()
    {
        if (fadeMesh && fadeMaterial) return true;
        SagaEngine::Render::MeshAsset square;
        square.meshId = 0x5A6AFADEull;
        square.debugName = "saga.screen-fade";
        square.castsShadows = false;
        auto& lod = square.lods[0];
        constexpr float corners[4][2] = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}};
        for (const auto& corner : corners)
        {
            SagaEngine::Render::MeshVertex vertex{};
            vertex.position = {corner[0], corner[1], 0.0f};
            vertex.normal = {0.0f, 0.0f, 1.0f};
            vertex.tangent = {1.0f, 0.0f, 0.0f};
            vertex.uv0 = {(corner[0] + 1.0f) * 0.5f, (1.0f - corner[1]) * 0.5f};
            lod.vertices.push_back(vertex);
        }
        lod.indices = {0, 1, 2, 0, 2, 3};
        lod.vertexCountHint = 4;
        lod.indexCountHint = 6;
        lod.approxGpuBytes = 4 * sizeof(SagaEngine::Render::MeshVertex) + 6 * sizeof(std::uint32_t);
        lod.submeshes = {{0u, 6u, 0u, "saga.screen-fade"}};
        square.lodCount = 1;
        square.rootBounds.halfExtents = {1.0f, 1.0f, 0.01f};
        const auto mesh = backend->CreateMesh(square);
        if (mesh == SagaEngine::Render::World::MeshId::kInvalid) return false;

        SagaEngine::Render::MaterialRuntime paint;
        paint.materialId = 0x5A6AFADEull;
        paint.shaderHandle = static_cast<SagaEngine::Render::ShaderTemplateHandle>(1);
        paint.shadingModel = SagaEngine::Render::OpaqueShadingModel::Unlit;
        paint.renderQueue = SagaEngine::Render::MaterialRenderQueue::Transparent;
        paint.cullMode = SagaEngine::Render::MaterialCullMode::None;
        paint.writesDepth = false;
        paint.receivesShadows = false;
        paint.castsShadows = false;
        paint.receivesDecals = false;
        paint.baseColor = {1.0f, 1.0f, 1.0f, 1.0f};
        paint.vectors[0] = paint.baseColor;
        const auto material = backend->CreateMaterial(paint);
        if (material == SagaEngine::Render::World::MaterialId::kInvalid) return false;
        fadeMesh = mesh;
        fadeMaterial = material;
        return true;
    }

    void NoteClick(const Input::RawInputFrame& frame)
    {
        click.reset();
        for (const auto& button : frame.mouseButtons)
            if (button.button == Input::MouseButton::Left && button.pressed && !button.cancelled)
            {
                // A locked cursor aims with the middle of the view.
                click = cursorLocked
                    ? std::array<float, 2>{metrics.width * 0.5f, metrics.height * 0.5f}
                    : std::array<float, 2>{static_cast<float>(button.x), static_cast<float>(button.y)};
                return;
            }
    }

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
         std::filesystem::path capturePath, std::shared_ptr<const Play::ContentPack> pack)
        : world(&sourceWorld), artifacts(sourceArtifacts), contentPack(std::move(pack)), diagnostics(sourceDiagnostics),
          evidence(std::move(capturePath)) {}

    bool Fail(std::string code)
    {
        // A failed auxiliary view must not mark the whole play session as failed.
        if (slot)
        {
            WarnPlay("windows", std::move(code), "An extra view could not be drawn.", std::to_string(slot));
            return false;
        }
        diagnostics.push_back({std::move(code), "Runtime render session failed.", {}});
        return false;
    }

    bool UploadResources()
    {
        cameras2D.assign(world->Definitions().size(), {});
        if (!characters->Load(*world, artifacts, contentPack.get())) return Fail("Runtime.Render.CharacterInvalid");
        std::vector<const SagaRuntime::Play::RuntimeMeshRenderer*> pictures;
        for (const auto& entity : world->Definitions())
        {
            if (entity.meshRenderer) pictures.push_back(&*entity.meshRenderer);
            // A flipbook's frames are uploaded with the scene, so a frame
            // never waits for its picture.
            if (entity.meshRenderer && entity.spriteAnimation)
                for (const auto& clip : entity.spriteAnimation->clips)
                    for (const auto& frame : clip.frames) pictures.push_back(&frame);
        }
        // Many entities and animation frames share the same object. Verify
        // and decode it once per upload, but check every referencing hash.
        std::map<std::string, std::string> checked;
        for (const auto* picture : pictures)
        {
            const auto& renderer = *picture;
            if (renderer.mesh.logicalId == renderer.material.logicalId)
                return Fail("Runtime.Render.AssetHashMismatch");
            std::string meshBytes, materialBytes;
            for (const auto& identity : {renderer.mesh, renderer.material})
            {
                const auto [prior, first] = checked.emplace(identity.logicalId, identity.hash);
                if (!first)
                {
                    if (prior->second != identity.hash ||
                        (identity.logicalId == renderer.mesh.logicalId
                            ? !meshes.contains(identity.logicalId) : !materials.contains(identity.logicalId)))
                        return Fail("Runtime.Render.AssetHashMismatch");
                    continue;
                }
                const auto found = artifacts.find(identity.logicalId);
                Json artifact;
                try
                {
                    if (found == artifacts.end()) throw std::runtime_error("asset path missing");
                    auto& bytes = identity.logicalId == renderer.mesh.logicalId ? meshBytes : materialBytes;
                    if (contentPack)
                    {
                        std::error_code error;
                        bytes = contentPack->Read(found->second, error);
                        if (error) return Fail("Runtime.Render.AssetHashMismatch");
                    }
                    else bytes = RuntimeLaunchSession::ReadFile(found->second);
                    artifact = Json::parse(bytes);
                }
                catch (const std::exception&) { return Fail("Runtime.Render.AssetHashMismatch"); }
                if (artifact.value("artifactId", std::string{}) != identity.logicalId ||
                    artifact.value("contentHash", std::string{}) != identity.hash)
                    return Fail("Runtime.Render.AssetHashMismatch");
            }
            if (!meshes.contains(renderer.mesh.logicalId))
            {
                const auto loaded = SagaEngine::Render::LoadCookedMeshArtifact(
                    artifacts.at(renderer.mesh.logicalId), meshBytes);
                if (!loaded.Succeeded()) return Fail("Runtime.Render.MeshInvalid");
                const auto handle = backend->CreateMesh(loaded.asset);
                if (handle == SagaEngine::Render::World::MeshId::kInvalid)
                    return Fail("Runtime.Render.MeshUploadFailed");
                meshes.emplace(renderer.mesh.logicalId, handle);
                characters->Note(renderer.mesh.logicalId, loaded.asset);
            }
            if (!materials.contains(renderer.material.logicalId))
            {
                auto loaded = SagaEngine::Render::LoadCookedMaterialArtifact(
                    artifacts.at(renderer.material.logicalId),
                    static_cast<SagaEngine::Render::ShaderTemplateHandle>(1), materialBytes);
                if (!loaded.Succeeded()) return Fail("Runtime.Render.MaterialInvalid");
                if (!loaded.UploadAlbedo(*backend, albedoTextures))
                    return Fail("Runtime.Render.AlbedoUploadFailed");
                const auto handle = backend->CreateMaterial(loaded.material);
                if (handle == SagaEngine::Render::World::MaterialId::kInvalid)
                    return Fail("Runtime.Render.MaterialUploadFailed");
                materials.emplace(renderer.material.logicalId, handle);
                const auto picture = loaded.material.textures[
                    static_cast<std::size_t>(SagaEngine::Render::MaterialTextureSlot::Albedo)];
                if (picture != SagaEngine::Render::TextureHandle::kInvalid)
                    materialPictures.emplace(renderer.material.logicalId, picture);
            }
        }
        return !meshes.empty() && !materials.empty();
    }

    /// White, and see-through towards its round edge.
    [[nodiscard]] SagaEngine::Render::TextureHandle Spot()
    {
        if (spot != SagaEngine::Render::TextureHandle::kInvalid) return spot;
        constexpr std::uint32_t size = 128;
        std::vector<std::uint8_t> pixels(std::size_t{size} * size * 4, 255);
        for (std::uint32_t y = 0; y < size; ++y)
            for (std::uint32_t x = 0; x < size; ++x)
            {
                const float across = (static_cast<float>(x) + 0.5f) * 2.0f / size - 1.0f;
                const float down = (static_cast<float>(y) + 0.5f) * 2.0f / size - 1.0f;
                const float inside = std::clamp((0.95f - std::hypot(across, down)) / 0.25f, 0.0f, 1.0f);
                pixels[(std::size_t{y} * size + x) * 4 + 3] =
                    static_cast<std::uint8_t>(255.0f * inside * inside * (3.0f - 2.0f * inside) + 0.5f);
            }
        SagaEngine::Render::Backend::TextureUploadDesc upload{};
        upload.width = upload.height = size;
        upload.rgba = pixels.data();
        spot = backend->UploadTexture(upload);
        if (spot != SagaEngine::Render::TextureHandle::kInvalid) albedoTextures.push_back(spot);
        return spot;
    }

    /// Takes over what a script's settings menu chose.
    void FollowPlayerSettings()
    {
        using namespace std::chrono_literals;
        if (look == nullptr) return;
        if (const auto chosen = look->TakeSettings())
        {
            const auto before = graphics ? graphics->settings : RuntimeGraphicsSettings{};
            if (backend->QualityReport().supported &&
                (chosen->quality != before.quality || chosen->renderScale != before.renderScale))
                backend->SetQualitySettings(ToRenderQuality(*chosen));
            if (chosen->vsync != before.vsync) backend->SetVSync(chosen->vsync);
            if (chosen->fullscreen != before.fullscreen) window->SetFullscreen(chosen->fullscreen);
            graphics = RuntimeGraphicsChoice{*chosen, RuntimeQualitySource::Saved, false};
            settingsChanged = std::chrono::steady_clock::now();
        }
        if (settingsChanged && std::chrono::steady_clock::now() - *settingsChanged > 1s) SaveChangedSettings();
    }

    void SaveChangedSettings()
    {
        if (!std::exchange(settingsChanged, std::nullopt) || !useGraphicsSettings || graphicsFile.empty() || !graphics)
            return;
        if (!SaveRuntimeGraphicsSettings(graphicsFile, graphics->settings))
            std::printf("[graphics] Could not save the settings to %s\n", graphicsFile.string().c_str());
    }
};

RuntimeRenderSession::RuntimeRenderSession(RuntimeWorld& world,
    const std::map<std::string, std::filesystem::path>& artifacts,
    std::vector<Play::RuntimeDiagnostic>& diagnostics, std::filesystem::path capturePath,
    std::shared_ptr<const Play::ContentPack> pack)
    : impl_(std::make_unique<Impl>(world, artifacts, diagnostics, std::move(capturePath), std::move(pack))) {}

RuntimeRenderSession::~RuntimeRenderSession() { Shutdown(); }

void RuntimeRenderSession::UseGraphicsSettings(std::filesystem::path settingsFile,
    const RuntimeGraphicsOptions& options)
{
    impl_->useGraphicsSettings = true;
    impl_->graphicsFile = std::move(settingsFile);
    impl_->graphicsOptions = options;
}

void RuntimeRenderSession::UseScreen(const SagaRuntime::Play::GameScreenSettings& screen)
{
    impl_->screen = screen;
}

const std::optional<RuntimeGraphicsChoice>& RuntimeRenderSession::Graphics() const noexcept
{
    return impl_->graphics;
}

bool RuntimeRenderSession::Initialize()
{
    return InitializeTarget(nullptr);
}

bool RuntimeRenderSession::InitializeTarget(RuntimeRenderSession* owner)
{
    impl_->raw.desktopOrder.emplace();
    impl_->focused = true;
    impl_->focusLost = false;
    impl_->platform = Saga::CreateSDLPlatformFactory();
    impl_->window = impl_->platform ? impl_->platform->CreateWindow() : nullptr;
    // Fullscreen and vsync are needed before the renderer exists; the level
    // it recommends is known only after it starts.
    // The project says whether the game starts filling the screen; a
    // player's own choice wins over it.
    const auto& screen = impl_->screen;
    const bool projectFullscreen =
        screen && screen->window == SagaRuntime::Play::GameWindowMode::Fullscreen;
    const auto saved = impl_->useGraphicsSettings
        ? LoadRuntimeGraphicsSettings(impl_->graphicsFile) : std::nullopt;
    auto graphics = impl_->useGraphicsSettings
        ? ChooseRuntimeGraphicsSettings(saved, impl_->graphicsOptions, RuntimeQualityPreset::High,
                                        projectFullscreen)
        : RuntimeGraphicsChoice{};
    if (!impl_->useGraphicsSettings) graphics.settings.fullscreen = projectFullscreen;
    Saga::WindowDesc windowDesc;
    windowDesc.title = "SagaRuntime Play";
    ApplyGameIdentity(windowDesc);
    windowDesc.width = screen ? screen->width : 1280;
    windowDesc.height = screen ? screen->height : 720;
    windowDesc.vsync = graphics.settings.vsync;
    windowDesc.fullscreen = graphics.settings.fullscreen;
    windowDesc.resizable = !screen || screen->resizable;
    windowDesc.highDPI = true;
    windowDesc.preferX11 = true;
    if (impl_->slot)
    {
        const auto& view = impl_->look->Windows().At(impl_->slot);
        if (!view.size) return impl_->Fail("Runtime.Windows.NoSize");
        windowDesc.title += " - View " + std::to_string(impl_->slot);
        windowDesc.width = view.size->x;
        windowDesc.height = view.size->y;
        windowDesc.borderless = view.borderless.value_or(false);
        windowDesc.vsync = false;
    }
    if (!impl_->window || !impl_->window->Init(windowDesc))
        return impl_->Fail("Runtime.Render.WindowInitFailed");
    if (!impl_->slot)
    {
        impl_->input = SagaEngine::Platform::CreateSDLInputBackend(impl_->window->GetNativeHandle());
        if (!impl_->input || !impl_->input->Initialize())
            return impl_->Fail("Runtime.Input.BackendInitFailed");
    }
    SagaEngine::Render::Backend::RenderBackendConfig config;
    config.preferredAPI = SagaEngine::Render::Backend::GraphicsBackendAPI::kNativePortable;
    impl_->backend = SagaEngine::Render::Backend::CreateRenderBackend(config);
    SagaEngine::Render::Backend::SwapchainDesc swapchain;
    swapchain.nativeWindow = impl_->window->GetOSNativeHandle();
    impl_->metrics = impl_->window->GetMetrics();
    swapchain.width = impl_->metrics.pixelWidth;
    swapchain.height = impl_->metrics.pixelHeight;
    swapchain.vsync = windowDesc.vsync;
    if (!impl_->backend || !(owner
        ? impl_->backend->InitializeView(swapchain, *owner->impl_->backend)
        : impl_->backend->Initialize(swapchain)))
        return impl_->Fail("Runtime.Render.BackendInitFailed");
    if (impl_->useGraphicsSettings)
    {
        const auto report = impl_->backend->QualityReport();
        graphics = ChooseRuntimeGraphicsSettings(saved, impl_->graphicsOptions,
            report.supported ? report.recommended : RuntimeQualityPreset::High, projectFullscreen);
        if (report.supported) impl_->backend->SetQualitySettings(ToRenderQuality(graphics.settings));
        std::printf("[graphics] %s\n", DescribeRuntimeGraphics(graphics).c_str());
        if (graphics.save && !impl_->graphicsFile.empty())
        {
            if (SaveRuntimeGraphicsSettings(impl_->graphicsFile, graphics.settings))
                std::printf("[graphics] Saved for the next run: %s\n",
                    impl_->graphicsFile.string().c_str());
            else
                std::printf("[graphics] Could not save the settings to %s\n",
                    impl_->graphicsFile.string().c_str());
        }
        std::fflush(stdout);
        impl_->graphics = graphics;
    }
    impl_->window->SetRHIOwnsPresent(true);
    if (impl_->slot) return impl_->UploadResources();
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
        session->cursorLocked = false;
    });
    return impl_->UploadResources();
}

void RuntimeRenderSession::LeaveScene(
    const SagaRuntime::Play::RuntimeSceneFade& fade, const float progress) noexcept
{
    auto& screen = impl_->fade;
    screen.clearingSince.reset();
    screen.amount = std::clamp(progress, 0.0f, 1.0f);
    for (std::size_t channel = 0; channel < 3; ++channel)
        screen.color[channel] = static_cast<float>(fade.color[channel]);
    screen.leavingFadeIn = static_cast<float>(fade.fadeIn);
}

void RuntimeRenderSession::ArriveInScene(const SagaRuntime::Play::RuntimeSceneFade* fade) noexcept
{
    auto& screen = impl_->fade;
    if (fade)
    {
        for (std::size_t channel = 0; channel < 3; ++channel)
            screen.color[channel] = static_cast<float>(fade->color[channel]);
        screen.amount = 1.0f;
    }
    const float seconds = fade ? static_cast<float>(fade->fadeIn) : screen.leavingFadeIn;
    screen.leavingFadeIn = 0.0f;
    if (screen.amount <= 0.0f || seconds <= 0.0f)
    {
        screen.amount = 0.0f;
        screen.clearingSince.reset();
        return;
    }
    screen.clearingSince = std::chrono::steady_clock::now();
    screen.clearingSeconds = seconds;
}

bool RuntimeRenderSession::SetWorld(RuntimeWorld* world)
{
    for (auto& view : impl_->views) view.reset();
    impl_->world = world;
    return !world || impl_->UploadResources();
}

void RuntimeRenderSession::Shutdown()
{
    if (!impl_) return;
    for (auto& view : impl_->views) view.reset();
    impl_->SaveChangedSettings();
    if (impl_->window)
    {
        impl_->window->SetOnFocusChanged({});
    }
    if (impl_->backend)
    {
        for (const auto& [_, mesh] : impl_->meshes) impl_->backend->DestroyMesh(mesh);
        for (const auto& [_, material] : impl_->materials) impl_->backend->DestroyMaterial(material);
        for (auto texture : impl_->albedoTextures)
            impl_->backend->DestroyTexture(texture);
        impl_->albedoTextures.clear();
        impl_->materialPictures.clear();
        impl_->spot = SagaEngine::Render::TextureHandle::kInvalid;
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
    PollViews();
    impl_->RefreshSurface();
    // Discard a poll spanning focus loss and regain before resolving actions.
    const auto& metrics = impl_->metrics;
    const bool inactive = !impl_->focused || impl_->focusLost;
    if (auto* mixer = Haptics()) mixer->SetFocused(!inactive && metrics.Drawable());
    impl_->input->PollRawEvents(impl_->raw);
    // A script locks the cursor for mouse look; the window holds it only while
    // it has focus, so another window can still be clicked, and takes it back on return.
    if (const bool lock = port.CursorLockWanted() && !inactive && metrics.Drawable();
        lock != impl_->cursorLocked)
    {
        impl_->input->SetCursorLocked(lock);
        impl_->input->SetCursorVisible(!lock);
        impl_->cursorLocked = lock;
    }
    if (!ui)
    {
        if (!inactive) impl_->NoteClick(impl_->raw); else impl_->click.reset();
        return port.Poll(impl_->raw, inactive, injectedAction);
    }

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
    // A click on a button of the game's screen is the screen's, not the world's.
    if (options.focused) impl_->NoteClick(routed.gameplay); else impl_->click.reset();
    return port.Poll(routed.gameplay, !options.focused, injectedAction, &impl_->raw, ui->ButtonActions());
}

std::optional<RuntimeRenderSession::ClickRay> RuntimeRenderSession::TakeClick() noexcept
{
    const auto click = impl_->click;
    impl_->click.reset();
    const auto& metrics = impl_->metrics;
    if (!click || !impl_->clickCamera || metrics.width == 0 || metrics.height == 0)
        return std::nullopt;
    const auto& aim = *impl_->clickCamera;
    // The click in the view's terms: -1 at the left and bottom edges, 1 at the others.
    const float x = 2.0f * (*click)[0] / static_cast<float>(metrics.width) - 1.0f;
    const float y = 1.0f - 2.0f * (*click)[1] / static_cast<float>(metrics.height);
    ClickRay ray;
    std::array<float, 3> direction{};
    if (aim.tanHalfFov > 0.0f)
    {
        const float sideways = x * aim.tanHalfFov * aim.aspect;
        const float upward = y * aim.tanHalfFov;
        for (std::size_t i = 0; i < 3; ++i)
        {
            direction[i] = aim.forward[i] + aim.right[i] * sideways + aim.up[i] * upward;
            ray.origin[i] = aim.position[i];
        }
    }
    else
    {
        // An orthographic camera looks the same way everywhere; the ray moves instead.
        const float sideways = x * aim.orthoHalfHeight * aim.aspect;
        const float upward = y * aim.orthoHalfHeight;
        for (std::size_t i = 0; i < 3; ++i)
        {
            direction[i] = aim.forward[i];
            ray.origin[i] = aim.position[i] + aim.right[i] * sideways + aim.up[i] * upward +
                aim.forward[i] * aim.nearClip;
        }
    }
    const float size = std::sqrt(direction[0] * direction[0] + direction[1] * direction[1] +
                                 direction[2] * direction[2]);
    if (!(size > 0.0f) || !std::isfinite(size)) return std::nullopt;
    for (std::size_t i = 0; i < 3; ++i) ray.direction[i] = direction[i] / size;
    // Along a slanted ray the far plane is further away than straight ahead.
    const float ahead = ray.direction[0] * aim.forward[0] + ray.direction[1] * aim.forward[1] +
                        ray.direction[2] * aim.forward[2];
    ray.length = ahead > 0.0f ? aim.farClip / ahead : aim.farClip;
    if (!std::isfinite(ray.length) || ray.length <= 0.0f) return std::nullopt;
    return ray;
}

bool RuntimeRenderSession::PollPlayerDevices(RuntimeAudioSession* audio)
{
    const bool focused = impl_->focused && !impl_->focusLost && impl_->metrics.Drawable() &&
        !ShouldClose() && impl_->window->HasFocus();
    const auto pressed = [this](Input::KeyCode code) {
        return std::any_of(impl_->raw.keys.begin(), impl_->raw.keys.end(),
            [code](const auto& key) { return key.code == code && key.pressed && !key.repeat; });
    };
    bool prompted = false;
    if (audio)
    {
        const bool listening = audio->PollMicrophone(focused, pressed(Input::KeyCode::F8), [&] {
            // The window cannot process focus loss or F9 during a modal prompt.
            if (impl_->look && impl_->look->Webcam().Active())
            {
                impl_->look->Webcam().Poll(false, pressed(Input::KeyCode::F9), {});
                impl_->window->SetWebcamActive(false);
                if (auto* overlay = OverlaySubmission()) impl_->webcamOverlay.Release(*overlay);
            }
            ReleaseCursor();
            prompted = true;
            return impl_->window->ConfirmMicrophone();
        });
        impl_->window->SetMicrophoneActive(listening);
    }
    if (impl_->look)
    {
        auto& webcam = impl_->look->Webcam();
        webcam.Poll(focused && !prompted, pressed(Input::KeyCode::F9), [&] {
            if (audio)
            {
                audio->PollMicrophone(false, false, {});
                impl_->window->SetMicrophoneActive(false);
            }
            ReleaseCursor();
            prompted = true;
            return impl_->window->ConfirmWebcam();
        });
        impl_->window->SetWebcamActive(webcam.Active());
        if (!webcam.Active())
        {
            if (auto* overlay = OverlaySubmission()) impl_->webcamOverlay.Release(*overlay);
        }
    }
    return prompted;
}

void RuntimeRenderSession::CloseWebcam()
{
    if (impl_->look) impl_->look->Webcam().Reset();
    if (auto* overlay = OverlaySubmission()) impl_->webcamOverlay.Release(*overlay);
    if (impl_->window) impl_->window->SetWebcamActive(false);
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
    impl_->cursorLocked = false;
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
/// What an object fills, for a graphics volume: its collider, its trigger
/// or, with neither, a box one meter wide before its scale.
[[nodiscard]] RuntimeGraphics::Box FilledBox(const RuntimeEntityDefinition& entity,
    const SagaEngine::Math::AffineTransform& transform)
{
    std::array<double, 3> size{1.0, 1.0, 1.0};
    std::array<double, 3> center{};
    if (entity.collider)
    {
        size = entity.collider->size;
        center = entity.collider->center;
    }
    else if (entity.triggerVolume) size = entity.triggerVolume->bounds;
    RuntimeGraphics::Box box;
    box.center = transform.position + transform.TransformVector({static_cast<float>(center[0]),
        static_cast<float>(center[1]), static_cast<float>(center[2])});
    box.rotation = transform.rotation;
    box.half = {0.5f * static_cast<float>(size[0]) * transform.xAxis.Length(),
        0.5f * static_cast<float>(size[1]) * transform.yAxis.Length(),
        0.5f * static_cast<float>(size[2]) * transform.zAxis.Length()};
    return box;
}

/// Whether reflections and indirect light show an object. They are drawn now
/// and then, so what walks or falls would leave its picture behind, as would
/// anything it carries.
[[nodiscard]] bool StandsStill(const RuntimeWorld& world, std::size_t index)
{
    const auto& entities = world.Definitions();
    if (entities[index].sprite) return false;
    for (std::size_t depth = 0; depth < entities.size(); ++depth)
    {
        const auto& entity = entities[index];
        if (entity.characterAnimation || entity.triggerParticipant || (entity.rigidBody && entity.rigidBody->bodyType != "Static")) return false;
        const auto parent = world.Script().Parent(RuntimeWorld::HandleAt(index));
        const auto at = parent.IsValid() ? world.IndexOf(parent) : std::nullopt;
        if (!at || *at >= entities.size()) return true;
        index = *at;
    }
    return true;
}

// Spot lights shine along their local -Y, like the directional light.
void AddLocalLight(SagaEngine::Render::Scene::RenderView& view,
    const SagaEngine::ECS::LocalLightComponent& source, const SagaEngine::Math::AffineTransform& transform,
    const bool castsShadows)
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
    light.castsShadows = castsShadows;
    view.lighting.localShadowsEnabled = view.lighting.localShadowsEnabled || castsShadows;
    view.lighting.localLights.push_back(light);
}
} // namespace

float RuntimeRenderSession::GameAspect() const noexcept
{
    return static_cast<float>(FitGameScreen(Width(), Height(), impl_->screen ? &*impl_->screen : nullptr).gameAspect);
}

void RuntimeRenderSession::UseCameraRig(const RuntimeCameraRig* rig) noexcept { impl_->cameraRig = rig; }

void RuntimeRenderSession::UseGraphics(RuntimeGraphics* graphics) noexcept
{
    impl_->look = graphics;
    if (!graphics) return;
    const auto report = impl_->backend ? impl_->backend->QualityReport()
        : SagaEngine::Render::Quality::RenderQualityReport{};
    graphics->ShowSettings(impl_->graphics ? impl_->graphics->settings : RuntimeGraphicsSettings{},
        report.supported ? report.recommended : RuntimeQualityPreset::High);
}

void RuntimeRenderSession::PollViews()
{
    if (!impl_->look || !impl_->look->Windows().InUse()) return;
    auto& windows = impl_->look->Windows();
    windows.At(0).Observe(*impl_->window);
    for (int slot = 1; slot <= RuntimeWindows::kViews; ++slot)
    {
        auto& child = impl_->views[slot - 1];
        auto& view = windows.At(slot);
        if (!child) continue;
        if (child->ShouldClose())
        {
            child.reset();
            view = {};
        }
        else if (view.ready) view.Observe(*child->impl_->window);
    }
}

bool RuntimeRenderSession::RenderFrame(
    RuntimeUiSession* ui, const RuntimeEvidenceCaptureRequest* evidence, const double gameSpeed)
{
    if (!impl_->look || !impl_->look->Windows().InUse())
        return DrawView(ui, evidence, gameSpeed, nullptr);

    auto& windows = impl_->look->Windows();
    Impl* shared = nullptr;
    if (impl_->metrics.Drawable() || evidence)
    {
        if (!DrawView(ui, evidence, gameSpeed, nullptr)) return false;
        if (impl_->metrics.Drawable()) shared = impl_.get();
    }
    for (int slot = 1; slot <= RuntimeWindows::kViews; ++slot)
    {
        auto& child = impl_->views[slot - 1];
        auto& view = windows.At(slot);
        if (!view.open || !view.ready) child.reset();
        if (!view.open) continue;
        if (!child)
        {
            child = std::make_unique<RuntimeRenderSession>(*impl_->world, impl_->artifacts,
                impl_->diagnostics, std::filesystem::path{}, impl_->contentPack);
            child->impl_->slot = slot;
            child->impl_->look = impl_->look;
            child->impl_->characters = impl_->characters;
            if (!child->InitializeTarget(this))
            {
                child.reset();
                view = {};
                continue;
            }
            view.size.reset(); // Init already fitted the size to the available desktop.
        }
        auto& target = *child->impl_;
        view.Apply(*target.window);
        target.RefreshSurface();
        if (!target.metrics.Drawable()) continue;
        if (view.camera.IsValid())
        {
            const auto camera = impl_->world->IndexOf(view.camera);
            if (!camera || impl_->world->IsDestroyed(*camera)) view.camera = {};
        }
        target.cameraOverride = view.camera;
        target.cameraRig = view.camera.IsValid() ? nullptr : impl_->cameraRig;
        if (!child->DrawView(nullptr, nullptr, gameSpeed, shared))
        {
            view = {};
            child.reset();
        }
        else if (!shared) shared = &target;
    }
    if (!impl_->metrics.Drawable()) std::this_thread::sleep_for(std::chrono::milliseconds(16));
    return true;
}

bool RuntimeRenderSession::DrawView(RuntimeUiSession* ui, const RuntimeEvidenceCaptureRequest* evidence,
                                    const double gameSpeed, Impl* shared)
{
    // Keep the event loop alive while minimized, without submitting a zero-sized target.
    if (!impl_->metrics.Drawable())
    {
        if (evidence) return impl_->Fail("Runtime.Render.EvidenceSurfaceUnavailable");
        // No present/vsync to pace this frame.
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
        return true;
    }
    if (!impl_->slot) impl_->FollowPlayerSettings();
    SagaEngine::Render::Scene::RenderView view;
    // A 2D scene shows its sprites in their own colors, sharp; a 3D one is
    // outdoors.
    view.environment = impl_->world && impl_->world->TwoDimensional()
        ? SagaEngine::Render::Scene::MakeFlatEnvironment()
        : SagaEngine::Render::Scene::MakeOutdoorEnvironment();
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
    const bool multiple = impl_->look && impl_->look->Windows().InUse();
    if (!shared && multiple) impl_->spriteFrames.resize(entities.size());
    if (!shared) impl_->characters->Advance(*impl_->world, states, view.frameSeconds * gameSpeed);
    if (impl_->cameras2D.size() < entities.size()) impl_->cameras2D.resize(entities.size());
    // Draws that move less than the world with the camera, as far away
    // things do, by their place in the view's draws.
    std::vector<std::pair<std::size_t, std::array<double, 2>>> parallaxDraws;
    struct FacingDraw { std::size_t draw; SagaEngine::Math::AffineTransform pose; bool upright; };
    std::vector<FacingDraw> facingDraws;
    const RuntimeEntityDefinition* cameraEntity = nullptr;
    std::size_t cameraIndex = 0;
    std::size_t lightIndex = 0;
    const SagaEngine::ECS::DirectionalLightComponent* directional = nullptr;
    // What scripts changed of single objects' surfaces and lamps.
    const RuntimeGraphics* surfaces = nullptr;
    if (impl_->look && impl_->look->SurfacesInUse())
    {
        if (!shared) impl_->look->AdvanceSurfaces(view.frameSeconds, [&world](const auto entity)
        {
            const auto at = world.IndexOf(entity);
            return at && !world.IsDestroyed(*at);
        });
        if (!world.TwoDimensional()) surfaces = impl_->look;
    }
    const bool lightAreas = impl_->look && impl_->look->Areas().InUse();
    // The draw and the object of each, for reflections and indirect light.
    std::vector<std::pair<std::size_t, std::size_t>> areaDraws;
    for (std::size_t index = 0; index < entities.size(); ++index)
    {
        const auto& entity = entities[index];
        // the viewport still needs its camera if a script switches off the whole room
        const bool selected = impl_->cameraOverride.IsValid()
            ? RuntimeWorld::HandleAt(index).value == impl_->cameraOverride.value : entity.primaryCamera;
        if (selected && !world.IsDestroyed(index))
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
            AddLocalLight(view, *local, transforms[index],
                surfaces && surfaces->LampCastsShadows(RuntimeWorld::HandleAt(index)));
        if (!entity.meshRenderer) continue;
        SagaEngine::Render::Scene::DrawItem item;
        item.entity = static_cast<SagaEngine::Render::World::RenderEntityId>(nextEntity++);
        const auto* picture = &*entity.meshRenderer;
        bool faceLeft = false;
        auto* animator = entity.sprite ? impl_->world->SpriteAnimator(index) : nullptr;
        if (animator != nullptr)
        {
            const auto& at = transforms[index].position;
            const auto frame = shared ? shared->spriteFrames[index] :
                SagaRuntime::Play::AdvanceSpriteAnimation(*entity.spriteAnimation,
                    *animator, at.x, at.y, view.frameSeconds * gameSpeed);
            if (!shared && multiple) impl_->spriteFrames[index] = frame;
            if (frame.picture) picture = frame.picture;
            faceLeft = frame.faceLeft;
        }
        item.mesh = impl_->meshes.at(picture->mesh.logicalId);
        item.material = impl_->materials.at(picture->material.logicalId);
        impl_->characters->Bend(*impl_->world, index, picture->mesh.logicalId, item);
        auto pose = transforms[index];
        const auto tint = world.Tint(index);
        for (std::size_t channel = 0; channel < 4; ++channel)
            item.tint[channel] = tint[channel];
        if (const auto& sprite = entity.sprite)
        {
            // A flipped sprite is its quad mirrored in place; the quad is
            // drawn from both sides.
            const bool flipX = sprite->flipX != faceLeft;
            if (flipX) pose.xAxis = -pose.xAxis;
            if (sprite->flipY) pose.yAxis = -pose.yAxis;
            for (std::size_t channel = 0; channel < 4; ++channel)
                item.tint[channel] *= static_cast<float>(sprite->color[channel]);
            item.sortLayer = sprite->layer;
            item.sortOrder = sprite->sortByY
                ? OrderSeenFromAbove(transforms[index].position.y, sprite->order) : sprite->order;
        }
        if (surfaces) item.surface = surfaces->Surface(RuntimeWorld::HandleAt(index));
        if (entity.foldlight && entity.sprite)
            facingDraws.push_back({view.drawItems.size(), pose, entity.foldlight->upright});
        else
        {
            if (entity.foldlight) pose.position.z += entity.foldlight->depth;
            item.model = SagaEngine::Math::Mat4::FromAffine(pose);
        }
        if (entity.parallax) parallaxDraws.emplace_back(view.drawItems.size(), *entity.parallax);
        if (lightAreas) areaDraws.emplace_back(view.drawItems.size(), index);
        view.drawItems.push_back(item);
    }
    // A scene with no camera is still shown, from above and behind the middle
    // of the world, and the creator is told once how to choose the view.
    static const RuntimeEntityDefinition standInCamera = []
    {
        RuntimeEntityDefinition camera;
        camera.entityId = "saga-stand-in-camera";
        camera.primaryCamera = true;
        return camera;
    }();
    static const SagaEngine::Math::Transform standInView{{0.0f, 8.0f, 14.0f},
        SagaEngine::Math::Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, -0.5f), {1.0f, 1.0f, 1.0f}};
    const bool standIn = cameraEntity == nullptr;
    if (standIn)
    {
        WarnPlay("scene", "Runtime.Render.PrimaryCameraMissing",
            "The scene has no camera, so Play shows it from a standard view. "
            "Add a Camera object to choose what the player sees.");
        cameraEntity = &standInCamera;
    }
    view.cameraCut = !standIn && impl_->lastCamera && *impl_->lastCamera != cameraIndex;
    if (!standIn) impl_->lastCamera = cameraIndex;
    SagaEngine::Math::AffineTransform transform = standIn ? standInView : transforms[cameraIndex];
    // The Camera package moves, turns and zooms the scene's camera.
    const auto* rig = !standIn && impl_->cameraRig && impl_->cameraRig->InUse() ? impl_->cameraRig : nullptr;
    const auto asked = rig ? rig->CurrentView() : RuntimeCameraRig::View{};
    if (rig)
    {
        transform.position = asked.pose.position;
        transform.rotation = asked.pose.rotation;
        view.cameraCut = view.cameraCut || asked.cut;
    }
    const double orthographicSize = cameraEntity->orthographicSize / asked.zoom;
    SagaEngine::Render::Scene::Camera camera;
    camera.position = transform.position;
    // A game that keeps its shape frames it in the middle of the window, with
    // the camera seeing at least what it sees in a window of that shape; the
    // rest is covered by black bars below.
    const auto fit = FitGameScreen(Width(), Height(), impl_->screen ? &*impl_->screen : nullptr);
    const float aspect = fit.aspect;
    // A 2D camera follows what it is told to, eases, stays in its bounds and
    // keeps pixel art sharp; its height may change for that.
    double halfHeight2D = orthographicSize;
    if (!standIn && cameraEntity->camera2D && cameraEntity->orthographicSize > 0.0)
    {
        auto settings = *cameraEntity->camera2D;
        std::optional<std::array<double, 2>> target;
        if (!settings.followEntityId.empty())
            for (std::size_t index = 0; index < entities.size(); ++index)
                if (entities[index].entityId == settings.followEntityId && !world.IsDestroyed(index))
                {
                    target = std::array<double, 2>{transforms[index].position.x, transforms[index].position.y};
                    break;
                }
        if (rig)
        {
            // What a script follows or looks at comes before the scene's choice,
            // and the camera's own easing and bounds still hold.
            if (const auto followed = rig->FollowPoint()) target = {followed->x, followed->y};
            const SagaEngine::Math::Vec3 from{
                target ? static_cast<float>((*target)[0]) : transforms[cameraIndex].position.x,
                target ? static_cast<float>((*target)[1]) : transforms[cameraIndex].position.y, 0.0f};
            if (const auto aimed = rig->TowardLook(from); aimed != from) target = {aimed.x, aimed.y};
            if (const auto& bounds = rig->Bounds())
            {
                settings.bounded = true;
                settings.boundsMin = {(*bounds)[0].low, (*bounds)[1].low};
                settings.boundsMax = {(*bounds)[0].high, (*bounds)[1].high};
            }
        }
        const auto looked = SagaRuntime::Play::AdvanceCamera2D(settings, impl_->cameras2D[cameraIndex], target,
            transform.position.x, transform.position.y, orthographicSize, fit.gameAspect,
            static_cast<int>(fit.gameHeight), view.frameSeconds * gameSpeed);
        camera.position.x = static_cast<float>(looked.x);
        camera.position.y = static_cast<float>(looked.y);
        halfHeight2D = looked.halfHeight;
    }
    if (rig)
    {
        transform.rotation = transform.rotation * asked.shakeTurn;
        const float size = orthographicSize > 0.0 ? 2.0f * static_cast<float>(halfHeight2D) : 1.0f;
        camera.position = camera.position + transform.rotation.Rotate(asked.shakeMove * size);
    }
    const auto forward = transform.rotation.Rotate({0.0f, 0.0f, -1.0f});
    const auto up = transform.rotation.Rotate({0.0f, 1.0f, 0.0f});
    camera.view = SagaEngine::Math::Mat4::LookAtRH(camera.position, camera.position + forward, up);
    constexpr float pi = 3.14159265358979323846f;
    // How far up the view reaches at one meter, or in meters for a 2D camera.
    const float fieldOfView = asked.fieldOfView > 0.0f ? asked.fieldOfView
        : static_cast<float>(cameraEntity->verticalFovDegrees);
    const float tanHalfFov = fit.grow * std::tan(fieldOfView * pi / 360.0f) / asked.zoom;
    if (cameraEntity->orthographicSize > 0.0)
    {
        // A 2D camera shows a fixed height; the width follows the window.
        const auto halfHeight = static_cast<float>(halfHeight2D) * fit.grow;
        camera.projection = SagaEngine::Math::Mat4::OrthoRH_ZO(
            -halfHeight * aspect, halfHeight * aspect, -halfHeight, halfHeight,
            static_cast<float>(cameraEntity->nearClip), static_cast<float>(cameraEntity->farClip));
    }
    else
        camera.projection = SagaEngine::Math::Mat4::PerspectiveRH_ZO(
            2.0f * std::atan(tanHalfFov), aspect,
            static_cast<float>(cameraEntity->nearClip), static_cast<float>(cameraEntity->farClip));
    camera.RecomputeViewProj();
    camera.RecomputeFrustum();
    for (const auto& facing : facingDraws)
        view.drawItems[facing.draw].model = SagaEngine::Math::Mat4::FromAffine(
            SagaEngine::Render::Scene::FaceSprite(facing.pose, camera, facing.upright));
    for (const auto& [draw, factor] : parallaxDraws)
    {
        auto& item = view.drawItems[draw];
        item.model = SagaEngine::Math::Mat4::FromTranslation(
            {camera.position.x * static_cast<float>(1.0 - factor[0]),
             camera.position.y * static_cast<float>(1.0 - factor[1]), 0.0f}) * item.model;
    }
    // Between scenes a color covers the view: a square just past the near
    // plane, a little larger than what the camera sees, over every other draw.
    if (const float covered = impl_->FadeAmount(now); covered > 0.0f)
    {
        if (!impl_->MakeFadeSquare()) return impl_->Fail("Runtime.Render.FadeUploadFailed");
        const float nearClip = static_cast<float>(cameraEntity->nearClip);
        const float distance = std::max(nearClip * 2.0f, nearClip + 0.01f);
        const float halfHeight = 1.2f * (cameraEntity->orthographicSize > 0.0
            ? static_cast<float>(halfHeight2D) * fit.grow : distance * tanHalfFov);
        SagaEngine::Math::Transform cover;
        cover.position = camera.position + forward * distance;
        cover.rotation = transform.rotation;
        cover.scale = {halfHeight * aspect, halfHeight, 1.0f};
        SagaEngine::Render::Scene::DrawItem item;
        item.entity = static_cast<SagaEngine::Render::World::RenderEntityId>(nextEntity++);
        item.mesh = *impl_->fadeMesh;
        item.material = *impl_->fadeMaterial;
        item.model = SagaEngine::Math::Mat4::FromAffine(cover);
        for (std::size_t channel = 0; channel < 3; ++channel) item.tint[channel] = impl_->fade.color[channel];
        item.tint[3] = covered;
        item.sortLayer = std::numeric_limits<std::int32_t>::max();
        view.drawItems.push_back(item);
    }
    // Black bars where the window is wider or taller than the game: squares
    // just past the near plane, over every other draw, the fade's included.
    if (fit.HasBars())
    {
        if (!impl_->MakeFadeSquare()) return impl_->Fail("Runtime.Render.FadeUploadFailed");
        const float nearClip = static_cast<float>(cameraEntity->nearClip);
        const float distance = std::max(nearClip * 2.0f, nearClip + 0.01f);
        const float halfHeight = cameraEntity->orthographicSize > 0.0
            ? static_cast<float>(halfHeight2D) * fit.grow : distance * tanHalfFov;
        const float halfWidth = halfHeight * aspect;
        const auto right = SagaEngine::Math::Vec3{forward.y * up.z - forward.z * up.y,
            forward.z * up.x - forward.x * up.z, forward.x * up.y - forward.y * up.x};
        const auto addBar = [&](const float x, const float y, const float width, const float height)
        {
            SagaEngine::Math::Transform bar;
            bar.position = camera.position + forward * distance + right * x + up * y;
            bar.rotation = transform.rotation;
            // A little larger than its share, so no line of the scene shows at the edge.
            bar.scale = {width * 1.01f, height * 1.01f, 1.0f};
            SagaEngine::Render::Scene::DrawItem item;
            item.entity = static_cast<SagaEngine::Render::World::RenderEntityId>(nextEntity++);
            item.mesh = *impl_->fadeMesh;
            item.material = *impl_->fadeMaterial;
            item.model = SagaEngine::Math::Mat4::FromAffine(bar);
            for (std::size_t channel = 0; channel < 3; ++channel) item.tint[channel] = 0.0f;
            item.sortLayer = std::numeric_limits<std::int32_t>::max();
            view.drawItems.push_back(item);
        };
        if (fit.sideBars > 0.0f)
        {
            const float barHalf = halfWidth * fit.sideBars;
            addBar(-(halfWidth - barHalf), 0.0f, barHalf, halfHeight);
            addBar(halfWidth - barHalf, 0.0f, barHalf, halfHeight);
        }
        else
        {
            const float barHalf = halfHeight * fit.topBars;
            addBar(0.0f, halfHeight - barHalf, halfWidth, barHalf);
            addBar(0.0f, -(halfHeight - barHalf), halfWidth, barHalf);
        }
    }
    {
        Impl::ClickCamera aim;
        aim.position = {camera.position.x, camera.position.y, camera.position.z};
        aim.forward = {forward.x, forward.y, forward.z};
        aim.up = {up.x, up.y, up.z};
        // forward x up points right in a right-handed view.
        aim.right = {forward.y * up.z - forward.z * up.y, forward.z * up.x - forward.x * up.z,
                     forward.x * up.y - forward.y * up.x};
        aim.aspect = aspect;
        aim.nearClip = static_cast<float>(cameraEntity->nearClip);
        aim.farClip = static_cast<float>(cameraEntity->farClip);
        if (cameraEntity->orthographicSize > 0.0)
            aim.orthoHalfHeight = static_cast<float>(halfHeight2D) * fit.grow;
        else
            aim.tanHalfFov = tanHalfFov;
        impl_->clickCamera = aim;
    }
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
    const auto locate = [&](const SagaEngine::Scripting::ScriptEntityHandle entity)
        -> std::optional<RuntimeGraphics::Place>
    {
        const auto index = world.IndexOf(entity);
        if (!index || *index >= entities.size() || world.IsDestroyed(*index)) return std::nullopt;
        return RuntimeGraphics::Place{FilledBox(entities[*index], transforms[*index]), states[*index].active,
            transforms[*index].position};
    };
    const bool effects = impl_->look && impl_->look->Effects().InUse();
    if (impl_->look && (impl_->look->LookInUse() || impl_->look->SurfacesInUse() || effects || lightAreas))
    {
        if (world.TwoDimensional())
            WarnPlay("graphics", "Runtime.Graphics.LookIn2D",
                "The Graphics package changes the look of 3D scenes only. This 2D scene keeps its own, so its "
                "pictures show their exact colors.");
        else
        {
            // Each camera samples its own volumes. Only the first advances the scene clock.
            const float step = shared ? 0.0f : view.frameSeconds;
            impl_->look->ApplyLook(view.environment, camera.position, forward, step, locate);
            if (lightAreas && impl_->look->Areas().Light(view, camera.position, step, locate))
                for (const auto& [draw, object] : areaDraws)
                    if (StandsStill(world, object)) view.probeDrawItems.push_back(view.drawItems[draw]);
        }
    }
    if (effects)
    {
        // They belong to the game, so they wait and slow down with its clock.
        impl_->look->Effects().Draw(view, shared ? 0.0f : static_cast<float>(view.frameSeconds * gameSpeed), locate,
            [&](const SagaEngine::Scripting::ScriptEntityHandle entity)
            {
                const auto index = world.IndexOf(entity);
                const auto* shown = index && *index < entities.size() && entities[*index].meshRenderer
                    ? &*entities[*index].meshRenderer : nullptr;
                const auto& known = impl_->materialPictures;
                const auto found = shown ? known.find(shown->material.logicalId) : known.end();
                return found == known.end() ? SagaEngine::Render::TextureHandle::kInvalid : found->second;
            });
        for (auto& decal : view.decals)
            if (decal.texture == SagaEngine::Render::TextureHandle::kInvalid) decal.texture = impl_->Spot();
        if (world.TwoDimensional())
        {
            view.particleEmitters.clear();
            view.decals.clear();
        }
    }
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
    if (!impl_->slot && !evidence && impl_->look && impl_->look->Webcam().Active())
    {
        auto* output = OverlaySubmission();
        auto& webcam = impl_->look->Webcam();
        if (!output || !impl_->webcamOverlay.Submit(*output, webcam, float(Width()), float(Height())))
        {
            // Never continue capturing without an on-screen indicator.
            webcam.Fail();
            CloseWebcam();
        }
    }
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
