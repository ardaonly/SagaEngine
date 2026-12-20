// SPDX-License-Identifier: MPL-2.0

#include "SagaEditorQtRender/QtRenderHost.h"

#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/SceneEditing/SceneTransformSelection.h"
#include "SagaEditor/Viewport/ViewportRay.h"
#include "SagaEngine/Math/Mat4.h"
#include "SagaEngine/Render/Assets/CookedRenderAssetLoader.h"
#include "SagaEngine/Render/Backend/RenderBackendFactory.h"
#include "SagaEngine/Render/Materials/Material.h"
#include "SagaEngine/Render/Scene/RenderEnvironmentPresets.h"
#include "SagaEngine/Render/Scene/RenderView.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <fstream>
#include <map>
#include <stdexcept>
#include <unordered_set>

namespace SagaEditor
{
namespace
{
using Backend = SagaEngine::Render::Backend::IRenderBackend;
using MeshId = SagaEngine::Render::World::MeshId;
using MaterialId = SagaEngine::Render::World::MaterialId;
using RenderEntityId = SagaEngine::Render::World::RenderEntityId;
using Json = nlohmann::json;

bool IsContained(const std::filesystem::path& root, const std::filesystem::path& path)
{
    std::error_code error;
    const auto canonicalRoot = std::filesystem::weakly_canonical(root, error);
    if (error) return false;
    const auto canonicalPath = std::filesystem::weakly_canonical(path, error);
    if (error) return false;
    const auto relative = canonicalPath.lexically_relative(canonicalRoot);
    return !error && !relative.empty() && !relative.is_absolute() &&
        *relative.begin() != std::filesystem::path("..");
}
}

struct QtRenderHost::Impl
{
    struct ResourceEntity
    {
        // Same order as snapshot.entities. Strings live only in that snapshot.
        SagaEngine::Math::AffineTransform world;
        MeshId mesh = MeshId::kInvalid;
        MaterialId material = MaterialId::kInvalid;
        RenderEntityId renderId = RenderEntityId::kInvalid;
        SelectableId selectionId = kInvalidSelectableId;
    };

    std::map<MeshId, ViewportPickMesh> pickMeshes;
    BackendFactory factory;
    std::unique_ptr<Backend> backend;
    QtRenderSurface surface;
    EditorRenderSceneSnapshot snapshot;
    std::filesystem::path contentRoot;
    std::vector<ResourceEntity> entities;
    std::vector<SelectableId> previewSelection;
    std::vector<std::size_t> previewIndices;
    std::map<std::string, MeshId> meshes;
    std::map<std::string, MaterialId> materials;
    std::map<std::string, MaterialId> highlightedMaterials;
    std::unordered_set<SelectableId> highlighted;
    bool previewSun = true;
    std::vector<TransformGizmoLine> overlayLines;
    SagaEngine::Render::Backend::RenderOverlayTextureHandle overlayTexture{};
    bool overlayFailed = false;
    QtRenderHostStatus status;

    explicit Impl(BackendFactory value) : factory(std::move(value))
    {
        if (!factory) factory = [] { return SagaEngine::Render::Backend::CreateRenderBackend(); };
    }

    void Fail(std::string message) { status.diagnostics.push_back(std::move(message)); }

    void ResetSceneResources()
    {
        if (backend)
        {
            for (const auto& [_, mesh] : meshes) backend->DestroyMesh(mesh);
            for (const auto& [_, material] : materials) backend->DestroyMaterial(material);
            for (const auto& [_, material] : highlightedMaterials)
                backend->DestroyMaterial(material);
        }
        pickMeshes.clear();
        meshes.clear();
        materials.clear();
        highlightedMaterials.clear();
        entities.clear();
        previewSelection.clear();
        previewIndices.clear();
    }

    bool UploadScene()
    {
        if (!backend || !status.backendReady || contentRoot.empty()) return false;
        ResetSceneResources();
        std::ifstream input(contentRoot / "manifests/current.json", std::ios::binary);
        Json manifest;
        try { if (!input) throw std::runtime_error("missing current manifest"); input >> manifest; }
        catch (const std::exception& error)
        { Fail(std::string("EditorRender.ContentManifestInvalid: ") + error.what()); return false; }
        if (manifest.value("schemaVersion", -1) != 1 || !manifest.contains("artifacts") ||
            !manifest["artifacts"].is_array())
        { Fail("EditorRender.ContentManifestInvalid: schemaVersion 1 artifacts are required."); return false; }
        std::map<std::string, std::filesystem::path> paths;
        for (const auto& artifact : manifest["artifacts"])
        {
            const auto path = contentRoot / artifact.value("path", std::string{});
            if (!IsContained(contentRoot, path))
            { Fail("EditorRender.ContentPathEscaped"); return false; }
            paths.emplace(artifact.value("artifactId", std::string{}), path);
        }
        for (const auto& source : snapshot.entities)
        {
            if (!meshes.contains(source.meshArtifactId))
            {
                const auto path = paths.find(source.meshArtifactId);
                if (path == paths.end()) { Fail("EditorRender.MeshMissing: " + source.meshArtifactId); return false; }
                auto loaded = SagaEngine::Render::LoadCookedMeshArtifact(path->second);
                if (!loaded.Succeeded()) { Fail("EditorRender.MeshInvalid: " + source.meshArtifactId); return false; }
                const auto handle = backend->CreateMesh(loaded.asset);
                if (handle == MeshId::kInvalid) { Fail("EditorRender.MeshUploadFailed"); return false; }
                auto& lod = loaded.asset.lods[0];
                std::vector<SagaEngine::Math::Vec3> positions;
                positions.reserve(lod.vertices.size());
                for (const auto& vertex : lod.vertices)
                {
                    const auto& p = vertex.position;
                    positions.push_back({p.x, p.y, p.z});
                }
                pickMeshes.try_emplace(handle, std::move(positions), std::move(lod.indices));
                meshes.emplace(source.meshArtifactId, handle);
            }
            if (!materials.contains(source.materialArtifactId))
            {
                const auto path = paths.find(source.materialArtifactId);
                if (path == paths.end()) { Fail("EditorRender.MaterialMissing: " + source.materialArtifactId); return false; }
                const auto loaded = SagaEngine::Render::LoadCookedMaterialArtifact(path->second,
                    static_cast<SagaEngine::Render::ShaderTemplateHandle>(1));
                if (!loaded.Succeeded()) { Fail("EditorRender.MaterialInvalid: " + source.materialArtifactId); return false; }
                const auto handle = backend->CreateMaterial(loaded.material);
                if (handle == MaterialId::kInvalid) { Fail("EditorRender.MaterialUploadFailed"); return false; }
                materials.emplace(source.materialArtifactId, handle);

                auto selectedMaterial = loaded.material;
                selectedMaterial.materialId ^= 0x53454c4543544544ULL;
                selectedMaterial.vectors[0] = {1.0f, 0.72f, 0.08f, 1.0f};
                selectedMaterial.baseColor = selectedMaterial.vectors[0];
                const auto selectedHandle = backend->CreateMaterial(selectedMaterial);
                if (selectedHandle == MaterialId::kInvalid)
                { Fail("EditorRender.HighlightMaterialUploadFailed"); return false; }
                highlightedMaterials.emplace(source.materialArtifactId, selectedHandle);
            }
        }
        BindEntities();
        return true;
    }

    struct MeshPick
    {
        std::size_t index;
        MeshSurfaceHit hit;
    };

    std::optional<MeshPick> TraceMesh(const ViewportRay& ray, const ViewportCamera& camera,
                                      const SceneTransformSelection* exclude = nullptr) const
    {
        const float depthRate = ray.direction.Dot(camera.GetForward());
        if (!(depthRate > 0)) return {};
        const float minDistance = camera.nearPlane / depthRate;
        float maxDistance = camera.farPlane / depthRate;
        std::optional<MeshPick> nearest;
        for (const auto& entity : entities)
        {
            const auto index = static_cast<std::size_t>(entity.renderId);
            if (exclude && exclude->Affects(snapshot.entities[index].sceneEntityId)) continue;
            const auto& mesh = pickMeshes.at(entity.mesh);
            const auto hit = mesh.Intersect(ray, entity.world, minDistance, maxDistance);
            if (hit && (!nearest || hit->distance < maxDistance))
            {
                maxDistance = hit->distance;
                nearest = MeshPick{index, *hit};
            }
        }
        return nearest;
    }

    void BindEntities()
    {
        entities.clear();
        previewSelection.clear();
        previewIndices.clear();
        entities.reserve(snapshot.entities.size());
        std::uint32_t nextId = 0;
        for (const auto& source : snapshot.entities)
            entities.push_back({source.worldTransform, meshes.at(source.meshArtifactId),
                materials.at(source.materialArtifactId), static_cast<RenderEntityId>(nextId++),
                SceneSelectionId(snapshot.sceneId, source.sceneEntityId)});
    }

    [[nodiscard]] bool ResourcesUploadedFor(const EditorRenderSceneSnapshot& next) const
    {
        return std::all_of(next.entities.begin(), next.entities.end(), [this](const auto& entity)
        {
            return meshes.contains(entity.meshArtifactId) &&
                materials.contains(entity.materialArtifactId) &&
                highlightedMaterials.contains(entity.materialArtifactId);
        });
    }

    void ShutdownOverlay()
    {
        namespace RB = SagaEngine::Render::Backend;
        if (backend && overlayTexture)
        {
            RB::DestroyBackendOverlayTexture(*backend, overlayTexture);
            RB::ShutdownBackendOverlayRendering(*backend);
        }
        overlayTexture = {};
        overlayFailed = false;
    }

    /// Draws each line as a quad textured with one white pixel.
    void SubmitOverlay()
    {
        namespace RB = SagaEngine::Render::Backend;
        if (overlayLines.empty() || overlayFailed || !backend) return;
        if (!overlayTexture)
        {
            const std::array<std::uint8_t, 4> white{255, 255, 255, 255};
            if (!RB::InitBackendOverlayRendering(*backend))
            { overlayFailed = true; Fail("EditorRender.OverlayUnavailable"); return; }
            overlayTexture = RB::CreateBackendOverlayTexture(*backend, {1, 1, 4}, white.data());
            if (!overlayTexture)
            {
                RB::ShutdownBackendOverlayRendering(*backend);
                overlayFailed = true; Fail("EditorRender.OverlayUnavailable"); return;
            }
        }
        RB::RenderOverlayDrawList list;
        const float scale = std::max(surface.devicePixelRatio, 1.0f);
        for (const auto& line : overlayLines)
        {
            const float dx = line.to[0] - line.from[0];
            const float dy = line.to[1] - line.from[1];
            const float length = std::sqrt(dx * dx + dy * dy);
            if (length < 0.01f) continue;
            const float half = line.thickness * scale * 0.5f;
            const float nx = -dy / length * half;
            const float ny = dx / length * half;
            const auto base = static_cast<std::uint32_t>(list.vertices.size());
            for (const auto& [x, y] : {std::pair{line.from[0] + nx, line.from[1] + ny},
                                       std::pair{line.to[0] + nx, line.to[1] + ny},
                                       std::pair{line.to[0] - nx, line.to[1] - ny},
                                       std::pair{line.from[0] - nx, line.from[1] - ny}})
            {
                RB::RenderOverlayVertex vertex;
                vertex.pos[0] = x; vertex.pos[1] = y;
                vertex.uv[0] = 0.5f; vertex.uv[1] = 0.5f;
                vertex.colorRgba8 = line.colorRgba8;
                list.vertices.push_back(vertex);
            }
            for (const std::uint32_t index : {0u, 1u, 2u, 0u, 2u, 3u}) list.indices.push_back(base + index);
        }
        if (list.indices.empty()) return;
        RB::RenderOverlayDrawCommand command;
        command.texture = overlayTexture;
        command.clipRect = {0.0f, 0.0f, static_cast<float>(surface.width), static_cast<float>(surface.height)};
        command.elementCount = static_cast<std::uint32_t>(list.indices.size());
        list.commands.push_back(command);
        RB::RenderOverlayFrame frame;
        frame.displaySize[0] = static_cast<float>(surface.width);
        frame.displaySize[1] = static_cast<float>(surface.height);
        frame.drawLists.push_back(std::move(list));
        RB::RenderBackendOverlayFrame(*backend, frame);
    }

    SagaEngine::Render::Scene::Camera Camera(const ViewportCamera& source) const
    {
        SagaEngine::Render::Scene::Camera camera;
        camera.position = source.GetPosition();
        camera.view = SagaEngine::Math::Mat4::LookAtRH(camera.position, source.pivot, source.GetUp());
        const float aspect = surface.height ? static_cast<float>(surface.width) / surface.height : 1.0f;
        camera.projection = source.mode == ProjectionMode::Perspective ?
            SagaEngine::Math::Mat4::PerspectiveRH_ZO(source.fovYRadians, aspect,
                source.nearPlane, source.farPlane) :
            SagaEngine::Math::Mat4::OrthoRH_ZO(-source.orthoHalfHeight * aspect,
                source.orthoHalfHeight * aspect, -source.orthoHalfHeight,
                source.orthoHalfHeight, source.nearPlane, source.farPlane);
        camera.RecomputeViewProj();
        camera.RecomputeFrustum();
        return camera;
    }

    SagaEngine::Render::Scene::RenderView BuildView() const
    {
        SagaEngine::Render::Scene::RenderView view;
        view.drawItems.reserve(entities.size());
        for (const auto& entity : entities)
        {
            SagaEngine::Render::Scene::DrawItem item;
            item.entity = entity.renderId;
            item.mesh = entity.mesh;
            const auto index = static_cast<std::size_t>(entity.renderId);
            item.material = highlighted.contains(entity.selectionId) ?
                highlightedMaterials.at(snapshot.entities[index].materialArtifactId) : entity.material;
            item.model = SagaEngine::Math::Mat4::FromAffine(entity.world);
            view.drawItems.push_back(item);
        }
        // The same sky, fog, ambient and tone mapping the game uses, so the
        // viewport shows what the player will see.
        view.environment = SagaEngine::Render::Scene::MakeOutdoorEnvironment();
        if (snapshot.directionalLight)
        {
            view.lighting.directionalEnabled = true;
            view.lighting.shadowsEnabled = snapshot.directionalLight->castsShadows;
            view.lighting.directional.direction = snapshot.directionalLight->direction;
            view.lighting.directional.color = snapshot.directionalLight->color;
            view.lighting.directional.intensity = snapshot.directionalLight->intensity;
            view.lighting.ambient = {{1.0f, 1.0f, 1.0f}, 0.12f};
        }
        else if (previewSun)
            SagaEngine::Render::Scene::ApplyPreviewSunIfUnlit(view.lighting);
        return view;
    }
};

QtRenderHost::QtRenderHost(BackendFactory factory) : impl_(std::make_unique<Impl>(std::move(factory))) {}
QtRenderHost::~QtRenderHost() { Destroy(); }

bool QtRenderHost::Attach(const QtRenderSurface& surface)
{
    if (impl_->status.state == QtRenderHostState::Destroyed || surface.width == 0 ||
        surface.height == 0 || surface.native.backend == Saga::NativeWindowBackend::Unknown)
    { impl_->Fail("EditorRender.SurfaceInvalid"); return false; }
    impl_->surface = surface;
    impl_->backend = impl_->factory();
    SagaEngine::Render::Backend::SwapchainDesc desc;
    desc.nativeWindow = &impl_->surface.native;
    desc.width = surface.width; desc.height = surface.height; desc.vsync = true;
    if (!impl_->backend || !impl_->backend->Initialize(desc))
    { impl_->backend.reset(); impl_->Fail("EditorRender.BackendInitializeFailed"); return false; }
    impl_->status.state = QtRenderHostState::Attached;
    impl_->status.backendReady = true;
    if (!impl_->snapshot.sceneId.empty()) return impl_->UploadScene();
    return true;
}

void QtRenderHost::Resize(std::uint32_t width, std::uint32_t height, float ratio)
{
    impl_->surface.width = width; impl_->surface.height = height;
    impl_->surface.devicePixelRatio = std::max(ratio, 1.0f);
    if (impl_->backend && impl_->status.backendReady && width && height)
        impl_->backend->OnResize(width, height);
}
void QtRenderHost::Show()
{ if (impl_->status.backendReady) impl_->status.state = QtRenderHostState::Attached; }
void QtRenderHost::Hide()
{ if (impl_->status.backendReady) impl_->status.state = QtRenderHostState::Hidden; }

bool QtRenderHost::LoadScene(EditorRenderSceneSnapshot snapshot,
                             const std::filesystem::path& cookedContentRoot)
{
    // No old instance may survive a failed replacement or an unattached surface.
    impl_->previewSelection.clear();
    impl_->previewIndices.clear();
    impl_->entities.clear();
    if (impl_->status.backendReady && cookedContentRoot == impl_->contentRoot &&
        impl_->ResourcesUploadedFor(snapshot))
    {
        impl_->snapshot = std::move(snapshot);
        impl_->BindEntities();
        return true;
    }
    impl_->snapshot = std::move(snapshot); impl_->contentRoot = cookedContentRoot;
    impl_->status.diagnostics.clear();
    return !impl_->status.backendReady || impl_->UploadScene();
}

void QtRenderHost::VisitMeshBounds(
    const std::function<void(const std::string&, const SagaEngine::Math::Aabb3&)>& visit) const
{
    using SagaEngine::Math::Aabb3;
    using SagaEngine::Math::Vec3;
    if (!visit) return;
    for (const auto& entity : impl_->entities)
    {
        const auto mesh = impl_->pickMeshes.find(entity.mesh);
        if (mesh == impl_->pickMeshes.end()) continue;
        const auto box = mesh->second.LocalBounds();
        if (!box) continue;
        // Eight corners per instance also cover negative scale and hierarchy shear.
        const Vec3 first = entity.world.TransformPoint(box->min);
        Aabb3 world{first, first};
        bool valid = first.IsFinite();
        for (unsigned i = 1; valid && i < 8; ++i)
        {
            const auto p = entity.world.TransformPoint({(i & 1u) ? box->max.x : box->min.x,
                                                        (i & 2u) ? box->max.y : box->min.y,
                                                        (i & 4u) ? box->max.z : box->min.z});
            if (!p.IsFinite()) { valid = false; break; }
            world.min = SagaEngine::Math::Min(world.min, p);
            world.max = SagaEngine::Math::Max(world.max, p);
        }
        const auto index = static_cast<std::size_t>(entity.renderId);
        if (valid) visit(impl_->snapshot.entities[index].sceneEntityId, world);
    }
}

void QtRenderHost::ClearTransformPreview() noexcept
{
    for (const auto i : impl_->previewIndices)
        impl_->entities[i].world = impl_->snapshot.entities[i].worldTransform;
    impl_->previewSelection.clear();
    impl_->previewIndices.clear();
}

std::size_t QtRenderHost::PreviewTransforms(const SceneTransformSelection& drag)
{
    if (drag.SceneId() != impl_->snapshot.sceneId || impl_->entities.empty())
    {
        ClearTransformPreview();
        return 0;
    }
    if (impl_->previewSelection != drag.Selection())
    {
        ClearTransformPreview();
        impl_->previewSelection = drag.Selection();
        for (std::size_t i = 0; i < impl_->entities.size(); ++i)
            if (drag.Affects(impl_->snapshot.entities[i].sceneEntityId))
                impl_->previewIndices.push_back(i);
    }
    // Absolute from the immutable bind pose. Drawing and picking share this value.
    for (const auto i : impl_->previewIndices)
        impl_->entities[i].world = drag.PreviewWorld(impl_->snapshot.entities[i]);
    return impl_->previewIndices.size();
}

const std::string& QtRenderHost::LoadedSceneId() const noexcept
{ return impl_->snapshot.sceneId; }

std::span<const EditorRenderEntitySnapshot> QtRenderHost::LayoutEntities() const noexcept
{
    if (!impl_->status.backendReady || impl_->entities.size() != impl_->snapshot.entities.size())
        return {};
    return impl_->snapshot.entities;
}

std::optional<GizmoVertexSource> QtRenderHost::LayoutMesh(
    const EditorRenderEntitySnapshot& entity, std::uint32_t instance) const
{
    const auto handle = impl_->meshes.find(entity.meshArtifactId);
    if (handle == impl_->meshes.end()) return std::nullopt;
    const auto mesh = impl_->pickMeshes.find(handle->second);
    if (mesh == impl_->pickMeshes.end()) return std::nullopt;
    return GizmoVertexSource{mesh->second.Positions(), mesh->second.Indices(),
                             entity.worldTransform, instance, mesh->second.LocalBounds()};
}

bool QtRenderHost::RequestFrame(const ViewportCamera& camera)
{
    if (!impl_->backend || !impl_->status.backendReady ||
        impl_->status.state != QtRenderHostState::Attached) return false;
    const auto view = impl_->BuildView();
    const auto renderCamera = impl_->Camera(camera);
    impl_->backend->BeginFrame(); impl_->backend->Submit(renderCamera, view);
    impl_->SubmitOverlay();
    impl_->backend->EndFrame();
    ++impl_->status.framesRendered; impl_->status.drawCount = view.DrawCount();
    return true;
}

bool QtRenderFrameEvidence::HasMeaningfulPixels() const noexcept
{
    if (width == 0 || height == 0 || rgba8.size() !=
        static_cast<std::size_t>(width) * height * 4U) return false;
    const auto first = std::array<std::uint8_t, 4>{rgba8[0], rgba8[1], rgba8[2], rgba8[3]};
    for (std::size_t index = 4; index + 3 < rgba8.size(); index += 4)
        if (rgba8[index] != first[0] || rgba8[index + 1] != first[1] ||
            rgba8[index + 2] != first[2] || rgba8[index + 3] != first[3]) return true;
    return false;
}

std::optional<QtRenderFrameEvidence> QtRenderHost::CaptureFrame(
    const ViewportCamera& camera)
{
    if (!impl_->backend || !impl_->status.backendReady ||
        impl_->status.state != QtRenderHostState::Attached) return std::nullopt;
    const auto view = impl_->BuildView();
    const auto renderCamera = impl_->Camera(camera);
    impl_->backend->BeginFrame();
    impl_->backend->Submit(renderCamera, view);
    impl_->SubmitOverlay();
    SagaEngine::Render::Backend::RenderFrameCapture capture;
    const bool captured = impl_->backend->CaptureCurrentColorFrame(capture);
    impl_->backend->EndFrame();
    ++impl_->status.framesRendered;
    impl_->status.drawCount = view.DrawCount();
    if (!captured) return std::nullopt;
    return QtRenderFrameEvidence{capture.width, capture.height, std::move(capture.pixels)};
}

std::optional<EditorSurfaceHit> QtRenderHost::PickSurface(float x, float y,
                                                           const ViewportCamera& camera) const
{
    if (!impl_->surface.width || !impl_->surface.height) return {};
    const auto ray = ScreenToWorldRay(camera, x, y, static_cast<float>(impl_->surface.width),
                                      static_cast<float>(impl_->surface.height));
    const auto pick = impl_->TraceMesh(ray, camera);
    if (!pick) return {};
    const auto& hit = pick->hit;
    return EditorSurfaceHit{impl_->snapshot.entities[pick->index].sceneEntityId, hit.triangleIndex,
                            hit.distance, ray.PointAt(hit.distance), hit.weights};
}

std::optional<SelectionMeshHit> QtRenderHost::PickSnapTarget(
    const ViewportRay& ray, const ViewportCamera& camera, const SceneTransformSelection& drag) const
{
    if (drag.SceneId() != LoadedSceneId() || !impl_->status.backendReady) return {};
    const auto pick = impl_->TraceMesh(ray, camera, &drag);
    if (!pick) return {};
    auto source = LayoutMesh(impl_->snapshot.entities[pick->index],
                             static_cast<std::uint32_t>(pick->index));
    if (!source) return {};
    source->world = impl_->entities[pick->index].world;
    return SelectionMeshHit{*source, pick->hit};
}

std::optional<std::string> QtRenderHost::Pick(float x, float y, const ViewportCamera& camera) const
{
    const auto hit = PickSurface(x, y, camera);
    if (hit) return hit->entityId;
    return {};
}
void QtRenderHost::SetHighlightedSelection(const std::vector<SelectableId>& selection)
{
    impl_->highlighted.clear();
    impl_->highlighted.reserve(selection.size());
    impl_->highlighted.insert(selection.begin(), selection.end());
}
void QtRenderHost::SetHighlightedEntity(std::string id)
{
    impl_->highlighted.clear();
    if (!id.empty()) impl_->highlighted.insert(SceneSelectionId(impl_->snapshot.sceneId, id));
}
void QtRenderHost::SetPreviewSunEnabled(bool enabled) noexcept { impl_->previewSun = enabled; }
bool QtRenderHost::PreviewSunEnabled() const noexcept { return impl_->previewSun; }
SagaEngine::Graphics::GraphicsGpuTimingReport QtRenderHost::GpuTimings() const
{
    return impl_->backend ? impl_->backend->GpuPassTimings()
                          : SagaEngine::Graphics::GraphicsGpuTimingReport{};
}
void QtRenderHost::SetOverlayLines(std::vector<TransformGizmoLine> lines)
{ impl_->overlayLines = std::move(lines); }
void QtRenderHost::DeviceLost()
{ Detach(); impl_->status.state = QtRenderHostState::DeviceLost; }
bool QtRenderHost::Recover(const QtRenderSurface& surface)
{ return impl_->status.state == QtRenderHostState::DeviceLost && Attach(surface); }
void QtRenderHost::Detach()
{
    impl_->ResetSceneResources();
    impl_->ShutdownOverlay();
    if (impl_->backend) impl_->backend->Shutdown();
    impl_->backend.reset();
    impl_->status.backendReady = false;
    if (impl_->status.state != QtRenderHostState::Destroyed)
        impl_->status.state = QtRenderHostState::Detached;
}
void QtRenderHost::Destroy()
{ if (impl_->status.state != QtRenderHostState::Destroyed) { Detach(); impl_->status.state = QtRenderHostState::Destroyed; } }
const QtRenderHostStatus& QtRenderHost::Status() const noexcept { return impl_->status; }
} // namespace SagaEditor
