// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/Gizmos/TransformGizmo.h"
#include "SagaEditor/SceneEditing/SceneTransformSelection.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"
#include "SagaEditor/Viewport/ViewportCamera.h"
#include "SagaEngine/Math/Geometry3.h"
#include "SagaEngine/Platform/IWindow.h"
#include "SagaEngine/Render/Backend/IRenderBackend.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace SagaEditor
{
enum class QtRenderHostState : std::uint8_t
{
    Created,
    Attached,
    Hidden,
    DeviceLost,
    Detached,
    Destroyed,
};

struct QtRenderSurface
{
    Saga::NativeWindowHandle native{};
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    float devicePixelRatio = 1.0f;
};

enum class CameraAspect : std::uint8_t { Fit, Landscape16x9, Portrait9x16, Classic4x3, Square };

struct CameraFrameRect
{
    int x = 0, y = 0, width = 0, height = 0;
};

/// Per-viewport preferences. No changes to the scene camera or game window.
struct CameraComposition
{
    CameraAspect aspect = CameraAspect::Fit;
    bool thirds = false;
    bool safeArea = false;

    /// Center the native child in the available logical widget area.
    [[nodiscard]] CameraFrameRect Fit(int width, int height) const noexcept;
    /// Guides are local to the resulting framebuffer, in physical pixels.
    [[nodiscard]] std::vector<TransformGizmoLine> Guides(
        std::uint32_t width, std::uint32_t height) const;
};

struct QtRenderHostStatus
{
    QtRenderHostState state = QtRenderHostState::Created;
    bool backendReady = false;
    std::uint64_t framesRendered = 0;
    std::size_t drawCount = 0;
    std::vector<std::string> diagnostics;
    // Lifetime counts for scene and picking work.
    std::uint64_t viewBuilds = 0;
    std::uint64_t refreshedTransforms = 0;
    std::uint64_t pickIndexBuilds = 0;
};

struct EditorSurfaceHit
{
    std::string entityId;
    std::size_t triangleIndex{};
    float distance{};
    SagaEngine::Math::Vec3 position{}, weights{};
};

struct QtRenderFrameEvidence
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba8;

    [[nodiscard]] bool HasMeaningfulPixels() const noexcept;
};

/// The sole Qt/native-surface bridge. It accepts a toolkit-owned surface while
/// the Saga render backend retains device, context, swapchain and GPU lifetime.
class QtRenderHost
{
public:
    using BackendFactory = std::function<
        std::unique_ptr<SagaEngine::Render::Backend::IRenderBackend>()>;

    explicit QtRenderHost(BackendFactory factory = {});
    ~QtRenderHost();
    [[nodiscard]] bool Attach(const QtRenderSurface& surface);
    void Resize(std::uint32_t width, std::uint32_t height, float devicePixelRatio);
    void Show();
    void Hide();
    /// Uploads the scene's meshes and materials. When every mesh and material
    /// is already uploaded from the same content, only the entities change,
    /// so moving an object does not reload anything.
    [[nodiscard]] bool LoadScene(EditorRenderSceneSnapshot snapshot,
                                 const std::filesystem::path& cookedContentRoot);
    [[nodiscard]] const std::string& LoadedSceneId() const noexcept;
    /// Visit current world bounds synchronously. Never upload or copy geometry.
    void VisitMeshBounds(
        const std::function<void(const std::string&, const SagaEngine::Math::Aabb3&)>& visit) const;
    /// Reuse the bound meshes and the original snapshot during a drag.
    /// Returns the number of affected mesh instances. Never retains the drag.
    std::size_t PreviewTransforms(const SceneTransformSelection& drag);
    void ClearTransformPreview() noexcept;
    /// Read-only bind poses in the same order as the picking instances.
    /// Borrow until the next LoadScene or teardown. Excludes drag previews.
    [[nodiscard]] std::span<const EditorRenderEntitySnapshot> LayoutEntities() const noexcept;
    /// Borrow uploaded picking geometry for a synchronous layout operation.
    /// The spans expire on scene/resource replacement or host teardown.
    [[nodiscard]] std::optional<GizmoVertexSource> LayoutMesh(
        const EditorRenderEntitySnapshot& entity, std::uint32_t instance) const;
    [[nodiscard]] bool RequestFrame(const ViewportCamera& camera);
    void SetComposition(CameraComposition composition);
    [[nodiscard]] CameraComposition Composition() const noexcept;
    [[nodiscard]] bool HasGameCamera() const noexcept;
    /// The primary camera can show composition guides, never gizmos or selection tint.
    [[nodiscard]] bool RequestGameCameraFrame();
    /// Renders and captures before presentation advances the swapchain. This
    /// explicit evidence path avoids readback cost during normal UI frames.
    [[nodiscard]] std::optional<QtRenderFrameEvidence> CaptureFrame(
        const ViewportCamera& camera);
    [[nodiscard]] std::optional<EditorSurfaceHit> PickSurface(float pixelX, float pixelY,
                                                            const ViewportCamera& camera) const;
    /// Skip all moving subtrees before picking the nearest remaining triangle.
    /// The returned mesh view expires when scene resources change.
    [[nodiscard]] std::optional<SelectionMeshHit> PickSnapTarget(
        const ViewportRay& ray, const ViewportCamera& camera, const SceneTransformSelection& drag) const;
    [[nodiscard]] std::optional<std::string> Pick(float pixelX, float pixelY,
                                                   const ViewportCamera& camera) const;
    /// Scene-scoped handles survive a resource rebuild without matching another scene.
    void SetHighlightedSelection(const std::vector<SelectableId>& selection);
    /// Select one entity in the loaded scene, or clear with an empty name.
    void SetHighlightedEntity(std::string sceneEntityId);
    /// When the scene has no directional light, a stand-in sun lights the
    /// view so new scenes are not black. It is never saved into the scene.
    /// On by default.
    void SetPreviewSunEnabled(bool enabled) noexcept;
    [[nodiscard]] bool PreviewSunEnabled() const noexcept;
    /// GPU milliseconds per pass and per frame from the render backend, a
    /// few frames behind. Empty and unsupported without a backend.
    [[nodiscard]] SagaEngine::Graphics::GraphicsGpuTimingReport GpuTimings() const;
    /// Lines drawn over the scene on every frame, in surface pixels, such as
    /// the transform gizmo. Independent of composition guides.
    void SetOverlayLines(std::vector<TransformGizmoLine> lines);
    void DeviceLost();
    [[nodiscard]] bool Recover(const QtRenderSurface& surface);
    void Detach();
    void Destroy();
    [[nodiscard]] const QtRenderHostStatus& Status() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace SagaEditor
