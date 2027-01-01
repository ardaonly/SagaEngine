// SPDX-License-Identifier: MPL-2.0

#include "SagaEditorQtRender/QtRenderHost.h"

#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/SceneEditing/SceneTransformSelection.h"
#include "SagaEditor/Viewport/ViewportRay.h"
#include "SagaEngine/Math/Geometry3.h"
#include "SagaEngine/Math/Mat4.h"
#include "SagaEngine/Render/Assets/CookedRenderAssetLoader.h"
#include "SagaEngine/Render/Backend/RenderBackendFactory.h"
#include "SagaEngine/Render/Materials/Material.h"
#include "SagaEngine/Render/Scene/RenderEnvironmentPresets.h"
#include "SagaEngine/Render/Scene/RenderView.h"
#include "SagaEngine/Render/Scene/SpriteFacing.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <fstream>
#include <functional>
#include <map>
#include <stdexcept>
#include <unordered_map>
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

CameraFrameRect CameraComposition::Fit(int width, int height) const noexcept
{
    if (width <= 0 || height <= 0) return {};
    std::int64_t w = 1, h = 1;
    switch (aspect)
    {
        case CameraAspect::Fit: return {0, 0, width, height};
        case CameraAspect::Landscape16x9: w = 16; h = 9; break;
        case CameraAspect::Portrait9x16: w = 9; h = 16; break;
        case CameraAspect::Classic4x3: w = 4; h = 3; break;
        case CameraAspect::Square: break;
    }
    // Round only the constrained side. Odd spare pixels go to the right or bottom.
    int frameWidth = width, frameHeight = height;
    if (width * h > height * w)
        frameWidth = std::max(1, static_cast<int>((height * w + h / 2) / h));
    else
        frameHeight = std::max(1, static_cast<int>((width * h + w / 2) / w));
    return {(width - frameWidth) / 2, (height - frameHeight) / 2, frameWidth, frameHeight};
}

std::vector<TransformGizmoLine> CameraComposition::Guides(
    std::uint32_t width, std::uint32_t height) const
{
    std::vector<TransformGizmoLine> lines;
    if ((!thirds && !safeArea) || width < 12 || height < 12) return lines;
    lines.reserve(thirds && safeArea ? 16 : 8);
    const float w = static_cast<float>(width), h = static_cast<float>(height);
    const auto stroke = [&lines](float x0, float y0, float x1, float y1, std::uint32_t color)
    {
        // Dark backing keeps the fine line legible over bright scenery.
        lines.push_back({{x0, y0}, {x1, y1}, 0x58000000u, 2.5f});
        lines.push_back({{x0, y0}, {x1, y1}, color, 1.0f});
    };
    if (thirds)
    {
        for (const float fraction : {1.0f / 3.0f, 2.0f / 3.0f})
        {
            stroke(w * fraction, 0, w * fraction, h, 0xa8ffffffu);
            stroke(0, h * fraction, w, h * fraction, 0xa8ffffffu);
        }
    }
    if (safeArea)
    {
        constexpr auto amber = 0xe06dccffu;
        const float x = w * 0.1f, y = h * 0.1f;
        stroke(x, y, w - x, y, amber);
        stroke(w - x, y, w - x, h - y, amber);
        stroke(w - x, h - y, x, h - y, amber);
        stroke(x, h - y, x, y, amber);
    }
    return lines;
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
        // The map owns stable nodes until ResetSceneResources clears the instances.
        std::reference_wrapper<const ViewportPickMesh> pickMesh;
        bool inPreview = false;
    };

    // Broad phase over instances, independent of each asset's triangle BVH.
    // Only snapshot indices are stored. The render order and mesh data never move.
    struct PickIndex
    {
        using Box = SagaEngine::Math::Aabb3;
        struct Item { Box bounds; std::size_t index; };
        struct Node
        {
            Box bounds;
            std::size_t first, count, end; // count == 0 for branches, end skips the subtree.
        };

        std::vector<Item> items;
        std::vector<Node> nodes;
        std::vector<std::size_t> fallback;
        std::vector<std::size_t> itemForEntity;

        Box RangeBounds(std::size_t first, std::size_t last) const
        {
            auto box = items[first].bounds;
            for (auto i = first + 1; i < last; ++i)
            {
                box.min = SagaEngine::Math::Min(box.min, items[i].bounds.min);
                box.max = SagaEngine::Math::Max(box.max, items[i].bounds.max);
            }
            return box;
        }

        void BuildRange(std::size_t first, std::size_t last)
        {
            const auto box = RangeBounds(first, last);
            const auto node = nodes.size();
            const auto count = last - first;
            nodes.push_back({box, first, count, node + 1});
            if (count <= 8) return;

            const auto extent = box.max - box.min;
            const int axis = extent.x >= extent.y && extent.x >= extent.z ? 0 :
                             extent.y >= extent.z ? 1 : 2;
            const auto centre = [axis](const Item& item)
            {
                return double(item.bounds.min[axis]) + item.bounds.max[axis];
            };
            const auto mid = first + count / 2;
            const auto begin = items.begin();
            std::nth_element(begin + first, begin + mid, begin + last,
                [&](const Item& a, const Item& b)
                {
                    const auto x = centre(a), y = centre(b);
                    return x == y ? a.index < b.index : x < y;
                });
            BuildRange(first, mid);
            BuildRange(mid, last);
            nodes[node].count = 0;
            nodes[node].end = nodes.size();
        }

        PickIndex(const std::vector<ResourceEntity>& instances, const EditorRenderSceneSnapshot& scene)
        {
            items.reserve(instances.size());
            for (std::size_t i = 0; i < instances.size(); ++i)
            {
                const auto local = instances[i].pickMesh.get().LocalBounds();
                if (!local) continue; // No valid triangles.
                // A camera-facing card can turn outside its authored box.
                if (scene.entities[i].facing != SpriteFacing::Fixed) { fallback.push_back(i); continue; }
                // A first query can arrive midway through a preview. Always index the bind pose.
                const auto box = ViewportWorldBounds(*local, scene.entities[i].worldTransform);
                if (box) items.push_back({*box, i});
                else fallback.push_back(i); // Unrepresentable world bound: keep the exact test.
            }
            if (items.empty()) return;
            nodes.reserve(items.size() / 2 + 1);
            BuildRange(0, items.size());
            itemForEntity.assign(instances.size(), items.size());
            for (std::size_t j = 0; j < items.size(); ++j)
                itemForEntity[items[j].index] = j;
        }

        // Left subtree end points at the right child.
        void RefitPath(std::size_t node, std::size_t slot)
        {
            auto& n = nodes[node];
            if (n.count)
            {
                n.bounds = RangeBounds(n.first, n.first + n.count);
                return;
            }
            const auto left = node + 1;
            const auto right = nodes[left].end;
            RefitPath(slot < nodes[right].first ? left : right, slot);
            n.bounds.min = SagaEngine::Math::Min(nodes[left].bounds.min, nodes[right].bounds.min);
            n.bounds.max = SagaEngine::Math::Max(nodes[left].bounds.max, nodes[right].bounds.max);
        }

        bool Refit(std::size_t i, const ResourceEntity& entity)
        {
            // Preserve exact-test fallbacks.
            if (items.empty() || itemForEntity[i] == items.size()) return true;
            const auto local = entity.pickMesh.get().LocalBounds();
            if (!local) return false;
            const auto box = ViewportWorldBounds(*local, entity.world);
            if (!box) return false;
            const auto slot = itemForEntity[i];
            items[slot].bounds = *box;
            RefitPath(0, slot);
            return true;
        }

        // Depth-first storage lets a ray skip a whole branch without a query stack.
        // The exact mesh test can shorten the distance limit during traversal.
        template<class Visit>
        void Query(const ViewportRay& ray, float minDistance, const float& limit, Visit visit) const
        {
            const auto overlaps = [&](const Box& box)
            {
                const auto interval = SagaEngine::Math::IntersectRay({ray.origin, ray.direction}, box, limit);
                return interval && interval->exit >= minDistance;
            };
            for (const auto i : fallback) visit(i);
            for (std::size_t i = 0; i < nodes.size();)
            {
                const auto& node = nodes[i];
                if (!overlaps(node.bounds)) { i = node.end; continue; }
                ++i;
                for (auto j = node.first; j < node.first + node.count; ++j)
                    if (overlaps(items[j].bounds)) visit(items[j].index);
            }
        }
    };

    std::optional<PickIndex> pickIndex;
    bool pickedSinceBind = false;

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
    std::vector<SagaEngine::Render::TextureHandle> albedoTextures;
    std::map<std::string, MaterialId> highlightedMaterials;
    std::unordered_set<SelectableId> highlighted;
    std::unordered_multimap<SelectableId, std::size_t> drawsBySelection;
    std::optional<SagaEngine::Render::Scene::RenderView> cachedView;
    std::optional<SagaEngine::Render::Scene::RenderView> gameView;
    std::vector<std::size_t> editFacingDraws, gameFacingDraws;
    bool lastFrameWasGame = false;
    bool previewSun = true;
    CameraComposition composition;
    std::vector<TransformGizmoLine> guides;
    std::vector<TransformGizmoLine> overlayLines;
    SagaEngine::Render::Backend::RenderOverlayTextureHandle overlayTexture{};
    bool overlayFailed = false;
    QtRenderHostStatus status;

    explicit Impl(BackendFactory value) : factory(std::move(value))
    {
        if (!factory) factory = [] { return SagaEngine::Render::Backend::CreateRenderBackend(); };
    }

    void Fail(std::string message) { status.diagnostics.push_back(std::move(message)); }

    void ClearBindings()
    {
        cachedView.reset();
        gameView.reset();
        drawsBySelection.clear();
        pickIndex.reset();
        pickedSinceBind = false;
        entities.clear();
        previewSelection.clear();
        previewIndices.clear();
    }

    void ResetSceneResources()
    {
        if (backend)
        {
            for (const auto& [_, mesh] : meshes) backend->DestroyMesh(mesh);
            for (const auto& [_, material] : materials) backend->DestroyMaterial(material);
            for (const auto& [_, material] : highlightedMaterials)
                backend->DestroyMaterial(material);
            for (auto texture : albedoTextures)
                backend->DestroyTexture(texture);
        }
        albedoTextures.clear();
        ClearBindings();
        pickMeshes.clear();
        meshes.clear();
        materials.clear();
        highlightedMaterials.clear();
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
                auto loaded = SagaEngine::Render::LoadCookedMaterialArtifact(path->second,
                    static_cast<SagaEngine::Render::ShaderTemplateHandle>(1));
                if (!loaded.Succeeded()) { Fail("EditorRender.MaterialInvalid: " + source.materialArtifactId); return false; }
                if (!loaded.UploadAlbedo(*backend, albedoTextures))
                {
                    Fail("EditorRender.AlbedoUploadFailed: " + source.materialArtifactId);
                    return false;
                }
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

    static GizmoVertexSource VertexSource(const ViewportPickMesh& mesh,
        const SagaEngine::Math::AffineTransform& world, std::uint32_t instance)
    {
        return {mesh.Positions(), mesh.Indices(), world, instance, mesh.LocalBounds()};
    }

    struct MeshPick
    {
        std::size_t index;
        MeshSurfaceHit hit;
        SagaEngine::Math::AffineTransform pose;
    };

    std::optional<MeshPick> TraceMesh(const ViewportRay& ray, const ViewportCamera& camera,
                                      const SceneTransformSelection* exclude = nullptr)
    {
        const float depthRate = ray.direction.Dot(camera.GetForward());
        if (!(depthRate > 0)) return {};
        const float minDistance = camera.nearPlane / depthRate;
        float maxDistance = camera.farPlane / depthRate;
        std::optional<MeshPick> nearest;
        std::optional<SagaEngine::Render::Scene::Camera> lens;
        const auto test = [&](std::size_t index)
        {
            if (exclude && exclude->Affects(snapshot.entities[index].sceneEntityId)) return;
            const auto& entity = entities[index];
            const auto facing = snapshot.entities[index].facing;
            auto pose = entity.world;
            if (facing != SpriteFacing::Fixed)
            {
                if (!lens) lens = Camera(camera);
                pose = SagaEngine::Render::Scene::FaceSprite(pose, *lens, facing == SpriteFacing::Upright);
            }
            const auto hit = entity.pickMesh.get().Intersect(ray, pose, minDistance, maxDistance);
            if (!hit) return;
            // Tree order differs from scene order. Preserve the old first-wins tie.
            if (nearest && hit->distance == maxDistance && index >= nearest->index) return;
            maxDistance = hit->distance;
            nearest = MeshPick{index, *hit, pose};
        };

        // Avoid building a tree for small scenes or a single click between edits.
        if (entities.size() < 64 || !pickedSinceBind)
        {
            pickedSinceBind = true;
            for (std::size_t i = 0; i < entities.size(); ++i) test(i);
            return nearest;
        }
        if (!pickIndex)
        {
            pickIndex.emplace(entities, snapshot);
            ++status.pickIndexBuilds;
        }
        // Preview instances may have left their original boxes. Test each exactly
        // once at its current pose, without rebuilding the tree on mouse motion.
        for (const auto i : previewIndices) test(i);
        pickIndex->Query(ray, minDistance, maxDistance, [&](std::size_t i)
        {
            if (!entities[i].inPreview) test(i);
        });
        return nearest;
    }

    void BindEntities()
    {
        ClearBindings();
        entities.reserve(snapshot.entities.size());
        std::uint32_t nextId = 0;
        for (const auto& source : snapshot.entities)
        {
            const auto mesh = meshes.at(source.meshArtifactId);
            entities.push_back({source.worldTransform, mesh,
                materials.at(source.materialArtifactId), static_cast<RenderEntityId>(nextId++),
                SceneSelectionId(snapshot.sceneId, source.sceneEntityId), std::cref(pickMeshes.at(mesh))});
        }
    }

    bool SameBindings(const EditorRenderSceneSnapshot& next) const
    {
        if (snapshot.sceneId != next.sceneId || entities.size() != next.entities.size() ||
            snapshot.entities.size() != entities.size()) return false;
        const auto& a = snapshot.directionalLight;
        const auto& b = next.directionalLight;
        if (a.has_value() != b.has_value()) return false;
        if (a && (a->direction != b->direction || a->color != b->color ||
                  a->intensity != b->intensity || a->castsShadows != b->castsShadows)) return false;
        for (std::size_t i = 0; i < entities.size(); ++i)
        {
            const auto& old = snapshot.entities[i];
            const auto& now = next.entities[i];
            if (old.sceneEntityId != now.sceneEntityId || old.meshArtifactId != now.meshArtifactId ||
                old.materialArtifactId != now.materialArtifactId || old.facing != now.facing) return false;
        }
        return true;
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

    void RefreshGuides()
    {
        guides = composition.Guides(surface.width, surface.height);
    }

    enum class OverlayPass { Edit, GameCamera, Capture };

    /// Draw guides first so the transform handles stay visible and clickable.
    void SubmitOverlay(OverlayPass pass)
    {
        namespace RB = SagaEngine::Render::Backend;
        const auto guideCount = pass == OverlayPass::Capture ? 0u : guides.size();
        const auto lineCount = guideCount + (pass == OverlayPass::GameCamera ? 0u : overlayLines.size());
        if (!lineCount || overlayFailed || !backend) return;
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
        list.vertices.reserve(lineCount * 4);
        list.indices.reserve(lineCount * 6);
        const float scale = std::max(surface.devicePixelRatio, 1.0f);
        for (std::size_t i = 0; i < lineCount; ++i)
        {
            const auto& line = i < guideCount ? guides[i] : overlayLines[i - guideCount];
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

    SagaEngine::Render::Scene::Camera MakeCamera(const SagaEngine::Math::Vec3& eye,
        const SagaEngine::Math::Vec3& target, const SagaEngine::Math::Vec3& up,
        float fov, float halfHeight, float nearPlane, float farPlane) const
    {
        SagaEngine::Render::Scene::Camera camera;
        camera.position = eye;
        camera.view = SagaEngine::Math::Mat4::LookAtRH(eye, target, up);
        const float aspect = surface.height ? static_cast<float>(surface.width) / surface.height : 1.0f;
        camera.projection = halfHeight > 0.0f ?
            SagaEngine::Math::Mat4::OrthoRH_ZO(-halfHeight * aspect, halfHeight * aspect,
                -halfHeight, halfHeight, nearPlane, farPlane) :
            SagaEngine::Math::Mat4::PerspectiveRH_ZO(fov, aspect, nearPlane, farPlane);
        camera.RecomputeViewProj();
        camera.RecomputeFrustum();
        return camera;
    }

    SagaEngine::Render::Scene::Camera Camera(const ViewportCamera& source) const
    {
        return MakeCamera(source.GetPosition(), source.pivot, source.GetUp(), source.fovYRadians,
            source.mode == ProjectionMode::Perspective ? 0.0f : source.orthoHalfHeight,
            source.nearPlane, source.farPlane);
    }

    SagaEngine::Render::Scene::Camera GameCamera(const EditorGameCameraSnapshot& source) const
    {
        const auto& pose = source.worldTransform;
        const auto forward = pose.rotation.Rotate({0.0f, 0.0f, -1.0f});
        const auto up = pose.rotation.Rotate({0.0f, 1.0f, 0.0f});
        constexpr float pi = 3.14159265358979323846f;
        return MakeCamera(pose.position, pose.position + forward, up,
            source.verticalFovDegrees * pi / 180.0f, source.orthographicSize,
            source.nearClip, source.farClip);
    }

    // The camera and overlay are submitted separately. Draw order matches entities.
    const SagaEngine::Render::Scene::RenderView& View(const SagaEngine::Render::Scene::Camera& camera,
                                                       bool game = false)
    {
        auto& view = game ? gameView : cachedView;
        auto& facing = game ? gameFacingDraws : editFacingDraws;
        const bool cut = game != lastFrameWasGame || (game && !view);
        if (!view)
        {
            facing.clear();
            view.emplace(BuildView(game, facing));
            ++status.viewBuilds;
        }
        // Cameras move independently of the cached scene. Always start at
        // the authored pose (or the live gizmo preview), never last frame.
        for (const auto draw : facing)
        {
            auto& item = view->drawItems[draw];
            const auto index = static_cast<std::size_t>(item.entity);
            const auto& source = snapshot.entities[index];
            item.model = SagaEngine::Math::Mat4::FromAffine(SagaEngine::Render::Scene::FaceSprite(
                game ? source.worldTransform : entities[index].world, camera, source.facing == SpriteFacing::Upright));
        }
        // Discard temporal history when changing lenses in either direction.
        view->cameraCut = cut;
        lastFrameWasGame = game;
        return *view;
    }

    void SetWorld(std::size_t i, const SagaEngine::Math::AffineTransform& world) noexcept
    {
        entities[i].world = world;
        if (cachedView)
            cachedView->drawItems[i].model = SagaEngine::Math::Mat4::FromAffine(world);
    }

    void SetHighlights(std::unordered_set<SelectableId> next)
    {
        if (next == highlighted) return;
        if (cachedView)
        {
            if (drawsBySelection.empty())
            {
                drawsBySelection.reserve(entities.size());
                for (std::size_t i = 0; i < entities.size(); ++i)
                    drawsBySelection.emplace(entities[i].selectionId, i);
            }

            // One selectable may contribute several draw items.
            const auto update = [&](SelectableId id, bool selected)
            {
                const auto [first, last] = drawsBySelection.equal_range(id);
                for (auto it = first; it != last; ++it)
                {
                    const auto i = it->second;
                    cachedView->drawItems[i].material = selected
                        ? highlightedMaterials.at(snapshot.entities[i].materialArtifactId)
                        : entities[i].material;
                }
            };
            for (const auto id : highlighted)
                if (!next.contains(id)) update(id, false);
            for (const auto id : next)
                if (!highlighted.contains(id)) update(id, true);
        }
        highlighted = std::move(next);
    }

    SagaEngine::Render::Scene::RenderView BuildView(bool game, std::vector<std::size_t>& facing) const
    {
        SagaEngine::Render::Scene::RenderView view;
        view.drawItems.reserve(entities.size());
        for (const auto& entity : entities)
        {
            SagaEngine::Render::Scene::DrawItem item;
            item.entity = entity.renderId;
            item.mesh = entity.mesh;
            const auto index = static_cast<std::size_t>(entity.renderId);
            const auto& source = snapshot.entities[index];
            if (game && !source.inWorld) continue;
            if (source.facing != SpriteFacing::Fixed) facing.push_back(view.drawItems.size());
            item.material = !game && highlighted.contains(entity.selectionId) ?
                highlightedMaterials.at(source.materialArtifactId) : entity.material;
            item.model = SagaEngine::Math::Mat4::FromAffine(game ? source.worldTransform : entity.world);
            for (std::size_t channel = 0; channel < 4; ++channel)
                item.tint[channel] = source.color[channel];
            item.sortLayer = source.sortLayer;
            item.sortOrder = source.sortOrder;
            view.drawItems.push_back(item);
        }
        // The same sky, fog, ambient and tone mapping the game uses, so the
        // viewport shows what the player will see.
        view.environment = snapshot.twoDimensional
            ? SagaEngine::Render::Scene::MakeFlatEnvironment()
            : SagaEngine::Render::Scene::MakeOutdoorEnvironment();
        const auto& sun = game ? snapshot.worldLight : snapshot.directionalLight;
        if (sun)
        {
            view.lighting.directionalEnabled = true;
            view.lighting.shadowsEnabled = sun->castsShadows;
            view.lighting.directional.direction = sun->direction;
            view.lighting.directional.color = sun->color;
            view.lighting.directional.intensity = sun->intensity;
            view.lighting.ambient = {{1.0f, 1.0f, 1.0f}, 0.12f};
        }
        else if (!game && previewSun)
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
    impl_->RefreshGuides();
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
    impl_->RefreshGuides();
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
    if (impl_->status.backendReady && cookedContentRoot == impl_->contentRoot &&
        impl_->SameBindings(snapshot))
    {
        // Placement and the world light may change without changing mesh bindings.
        impl_->gameView.reset();
        // A sprite's color or draw order, or the scene's look, is part of the
        // built view.
        bool restyled = impl_->snapshot.twoDimensional != snapshot.twoDimensional;
        for (std::size_t i = 0; !restyled && i < impl_->entities.size(); ++i)
        {
            const auto& old = impl_->snapshot.entities[i];
            const auto& now = snapshot.entities[i];
            restyled = old.color != now.color || old.sortLayer != now.sortLayer ||
                old.sortOrder != now.sortOrder;
        }
        if (restyled) impl_->cachedView.reset();
        // Restore the old bind pose before comparing the committed transforms.
        ClearTransformPreview();
        for (std::size_t i = 0; i < impl_->entities.size(); ++i)
        {
            const auto& world = snapshot.entities[i].worldTransform;
            if (impl_->entities[i].world == world) continue;
            impl_->SetWorld(i, world);
            ++impl_->status.refreshedTransforms;
            if (impl_->pickIndex && !impl_->pickIndex->Refit(i, impl_->entities[i]))
            {
                // Invalid bound: discard stale boxes.
                impl_->pickIndex.reset();
                impl_->pickedSinceBind = false;
            }
        }
        impl_->snapshot = std::move(snapshot);
        return true;
    }
    // No old instance may survive a failed replacement or an unattached surface.
    impl_->ClearBindings();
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
    if (!visit) return;
    for (const auto& entity : impl_->entities)
    {
        const auto local = entity.pickMesh.get().LocalBounds();
        if (!local) continue;
        const auto world = ViewportWorldBounds(*local, entity.world);
        if (!world) continue;
        const auto index = static_cast<std::size_t>(entity.renderId);
        visit(impl_->snapshot.entities[index].sceneEntityId, *world);
    }
}

void QtRenderHost::ClearTransformPreview() noexcept
{
    for (const auto i : impl_->previewIndices)
    {
        impl_->SetWorld(i, impl_->snapshot.entities[i].worldTransform);
        impl_->entities[i].inPreview = false;
    }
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
            {
                impl_->previewIndices.push_back(i);
                impl_->entities[i].inPreview = true;
            }
    }
    // Absolute from the immutable bind pose. Drawing and picking share this value.
    for (const auto i : impl_->previewIndices)
        impl_->SetWorld(i, drag.PreviewWorld(impl_->snapshot.entities[i]));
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
    return Impl::VertexSource(mesh->second, entity.worldTransform, instance);
}

bool QtRenderHost::RequestFrame(const ViewportCamera& camera)
{
    if (!impl_->backend || !impl_->status.backendReady ||
        impl_->status.state != QtRenderHostState::Attached) return false;
    const auto renderCamera = impl_->Camera(camera);
    const auto& view = impl_->View(renderCamera);
    impl_->backend->BeginFrame(); impl_->backend->Submit(renderCamera, view);
    impl_->SubmitOverlay(Impl::OverlayPass::Edit);
    impl_->backend->EndFrame();
    ++impl_->status.framesRendered; impl_->status.drawCount = view.DrawCount();
    return true;
}

void QtRenderHost::SetComposition(CameraComposition composition)
{
    impl_->composition = composition;
    impl_->RefreshGuides();
}

CameraComposition QtRenderHost::Composition() const noexcept { return impl_->composition; }

bool QtRenderHost::HasGameCamera() const noexcept
{
    return impl_->snapshot.gameCamera.has_value();
}

bool QtRenderHost::RequestGameCameraFrame()
{
    if (!HasGameCamera() || !impl_->backend || !impl_->status.backendReady ||
        impl_->status.state != QtRenderHostState::Attached ||
        !impl_->surface.width || !impl_->surface.height ||
        impl_->entities.size() != impl_->snapshot.entities.size()) return false;
    const auto camera = impl_->GameCamera(*impl_->snapshot.gameCamera);
    const auto& view = impl_->View(camera, true);
    impl_->backend->BeginFrame();
    impl_->backend->Submit(camera, view);
    impl_->SubmitOverlay(Impl::OverlayPass::GameCamera);
    impl_->backend->EndFrame();
    ++impl_->status.framesRendered;
    impl_->status.drawCount = view.DrawCount();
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
    const auto renderCamera = impl_->Camera(camera);
    const auto& view = impl_->View(renderCamera);
    impl_->backend->BeginFrame();
    impl_->backend->Submit(renderCamera, view);
    impl_->SubmitOverlay(Impl::OverlayPass::Capture);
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
    const auto& entity = impl_->entities[pick->index];
    const auto source = Impl::VertexSource(entity.pickMesh.get(), pick->pose,
                                           static_cast<std::uint32_t>(pick->index));
    return SelectionMeshHit{source, pick->hit};
}

std::optional<std::string> QtRenderHost::Pick(float x, float y, const ViewportCamera& camera) const
{
    const auto hit = PickSurface(x, y, camera);
    if (hit) return hit->entityId;
    return {};
}
void QtRenderHost::SetHighlightedSelection(const std::vector<SelectableId>& selection)
{
    impl_->SetHighlights(std::unordered_set<SelectableId>(selection.begin(), selection.end()));
}
void QtRenderHost::SetHighlightedEntity(std::string id)
{
    if (id.empty()) impl_->SetHighlights({});
    else impl_->SetHighlights({SceneSelectionId(impl_->snapshot.sceneId, id)});
}
void QtRenderHost::SetPreviewSunEnabled(bool enabled) noexcept
{
    if (impl_->previewSun != enabled) impl_->cachedView.reset();
    impl_->previewSun = enabled;
}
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
