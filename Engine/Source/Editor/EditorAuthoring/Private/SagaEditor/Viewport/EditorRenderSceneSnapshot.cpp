// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"

#include "SagaEditor/Documents/Document.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::json;
using SagaEngine::Math::Transform;
using SagaEngine::Math::AffineTransform;

/// The draw order of a sprite seen from above, standing at height `y`:
/// lower on the screen is drawn over higher up, a centimeter at a time, and
/// its own order only breaks ties. Play draws the same way.
[[nodiscard]] std::int32_t OrderSeenFromAbove(const double y, const std::int32_t order) noexcept
{
    const auto centimeters = std::isfinite(y) ? std::clamp(std::round(-y * 100.0), -3.0e7, 3.0e7) : 0.0;
    return static_cast<std::int32_t>(centimeters) * 64 + std::clamp(order, -31, 31);
}

Transform LocalTransform(const SceneEntityReadModel& entity)
{
    Transform result;
    if (!entity.transform) return result;
    const auto& value = *entity.transform;
    result.position = {static_cast<float>(value.position[0]),
        static_cast<float>(value.position[1]), static_cast<float>(value.position[2])};
    result.rotation = {static_cast<float>(value.rotation[0]),
        static_cast<float>(value.rotation[1]), static_cast<float>(value.rotation[2]),
        static_cast<float>(value.rotation[3])};
    result.scale = {static_cast<float>(value.scale[0]),
        static_cast<float>(value.scale[1]), static_cast<float>(value.scale[2])};
    return result;
}

const SceneComponentReadModel* Component(const SceneEntityReadModel& entity,
                                         std::string_view type)
{
    const auto found = std::find_if(entity.components.begin(), entity.components.end(),
        [type](const auto& component) { return component.type == type; });
    return found == entity.components.end() ? nullptr : &*found;
}

// SceneDocument validates the JSON numbers as doubles. Check the renderer's
// float range as well, without preventing edits to a scene with no usable camera.
std::optional<EditorGameCameraSnapshot> ReadCamera(const Json& properties)
{
    if (!properties.value("primary", false)) return std::nullopt;
    EditorGameCameraSnapshot lens;
    lens.nearClip = properties.at("nearClip").get<float>();
    lens.farClip = properties.at("farClip").get<float>();
    if (!(lens.nearClip > 0 && lens.farClip > lens.nearClip && std::isfinite(lens.farClip)))
        return std::nullopt;
    const auto projection = properties.at("projection").get<std::string>();
    if (projection == "Orthographic")
    {
        lens.orthographicSize = properties.at("orthographicSize").get<float>();
        if (!(lens.orthographicSize > 0 && std::isfinite(lens.orthographicSize))) return std::nullopt;
    }
    else if (projection == "Perspective")
    {
        lens.verticalFovDegrees = properties.at("verticalFovDegrees").get<float>();
        if (!(lens.verticalFovDegrees > 0 && lens.verticalFovDegrees < 180)) return std::nullopt;
    }
    else return std::nullopt;
    return lens;
}

/// A Sprite component's properties, or nothing when they are malformed.
std::optional<EditorSpriteLook> ReadSprite(const std::string& source)
{
    const auto properties = Json::parse(source, nullptr, false);
    if (!properties.is_object()) return std::nullopt;
    EditorSpriteLook look;
    const auto asset = properties.find("spriteAssetId");
    if (asset == properties.end() || !asset->is_string() || asset->get_ref<const std::string&>().empty())
        return std::nullopt;
    look.asset = asset->get<std::string>();
    if (const auto color = properties.find("color"); color != properties.end())
    {
        if (!color->is_array() || color->size() != 4) return std::nullopt;
        for (std::size_t channel = 0; channel < 4; ++channel)
        {
            if (!(*color)[channel].is_number()) return std::nullopt;
            look.color[channel] = (*color)[channel].get<float>();
        }
    }
    try
    {
        look.flipX = properties.value("flipX", false);
        look.flipY = properties.value("flipY", false);
        const auto layer = properties.value("layer", std::string("Middle"));
        look.layer = layer == "Background" ? 0 : layer == "Foreground" ? 2 : 1;
        look.order = properties.value("order", 0);
        look.sortByY = properties.value("sortByY", false);
    }
    catch (const Json::exception&) { return std::nullopt; }
    return look;
}
}

EditorRenderSceneSnapshotResult BuildEditorRenderSceneSnapshot(const SceneDocument& document)
{
    return EditorRenderSceneSnapshotBuilder{}.Build(document);
}

EditorRenderSceneSnapshotResult EditorRenderSceneSnapshotBuilder::Build(const SceneDocument& document)
{
    rebuilt_ = 0;
    parseCount_ = 0;
    for (auto& pair : meshes_) pair.second.used = false;
    for (auto& pair : lights_) pair.second.used = false;
    for (auto& pair : cameras_) pair.second.used = false;
    for (auto& pair : tilemaps_) pair.second.used = false;
    for (auto& pair : sprites_) pair.second.used = false;
    const auto decode = [this](auto& cache, const std::string& source, auto parse) -> const auto&
    {
        auto it = cache.find(source);
        if (it == cache.end())
        {
            ++parseCount_;
            // Parse before insertion so a malformed component cannot poison a later build.
            auto value = parse(Json::parse(source));
            it = cache.try_emplace(source).first;
            it->second.value = std::move(value);
        }
        it->second.used = true;
        return it->second.value;
    };

    EditorRenderSceneSnapshotResult result;
    std::size_t primaryCount = 0;
    result.snapshot.sceneId = document.SceneId();
    result.snapshot.twoDimensional = document.Dimension() == SceneDimension::TwoD;
    result.snapshot.revisionHash = HashDocumentBytes(document.Snapshot().baseDiskHash +
        std::to_string(document.Snapshot().inMemoryRevision));
    // Reuse the document ID index. Resolve each ancestor once and avoid recursing
    // through deep scenes, including scenes saved in child-before-parent order.
    const auto& entities = document.Entities();
    result.snapshot.entities.reserve(std::min(previousMeshCount_, entities.size()));
    auto& state = states_;
    auto& world = transforms_;
    auto& path = path_;
    const bool reuse = posesValid_ && inputs_.size() == entities.size() &&
                       world.size() == entities.size();
    // A failed traversal must never publish a partially updated cache.
    posesValid_ = false;
    inputs_.resize(entities.size());
    state.assign(entities.size(), State::Unseen);
    world.resize(entities.size());
    for (std::size_t i = 0; i < entities.size(); ++i)
    {
        path.clear();
        auto cursor = i;
        while (state[cursor] == State::Unseen)
        {
            path.push_back(cursor);
            state[cursor] = State::Visiting;
            const auto& parentId = entities[cursor].parentEntityId;
            if (!parentId) break;
            const auto saved = inputs_[cursor].parent;
            const auto* parent = reuse && saved < entities.size() && entities[saved].entityId == *parentId
                ? &entities[saved] : document.FindEntity(*parentId);
            if (!parent)
            {
                meshes_.clear();
                lights_.clear();
                tilemaps_.clear();
                sprites_.clear();
                cameras_.clear();
                result.diagnostics.push_back("Scene snapshot parent is missing: " + *parentId);
                return result;
            }
            cursor = static_cast<std::size_t>(parent - entities.data());
            if (state[cursor] == State::Visiting)
            {
                meshes_.clear();
                lights_.clear();
                tilemaps_.clear();
                sprites_.clear();
                cameras_.clear();
                result.diagnostics.push_back("Scene snapshot encountered a parent cycle: " + parent->entityId);
                return result;
            }
        }
        for (auto it = path.rbegin(); it != path.rend(); ++it)
        {
            const auto& node = entities[*it];
            const auto local = LocalTransform(node);
            const auto parent = node.parentEntityId ? cursor : entities.size();
            auto& input = inputs_[*it];
            // An unchanged parent slot is sufficient only if its own inputs were reused.
            if (reuse && input.parent == parent && input.local == local &&
                (!node.parentEntityId || state[parent] == State::Reused))
            {
                state[*it] = State::Reused;
            }
            else
            {
                const AffineTransform affine = local;
                world[*it] = node.parentEntityId ? world[parent].CombineWith(affine) : affine;
                input = {local, parent};
                state[*it] = State::Rebuilt;
                ++rebuilt_;
            }
            cursor = *it;
        }
        const auto& entity = entities[i];
        const auto& worldTransform = world[i];
        const bool inWorld = entity.place == "World";
        if (const auto* camera = Component(entity, "Camera"); inWorld && camera)
        {
            try
            {
                if (auto lens = decode(cameras_, camera->canonicalProperties, ReadCamera))
                {
                    lens->worldTransform = worldTransform;
                    result.snapshot.gameCamera = *lens;
                    ++primaryCount;
                }
            }
            catch (const Json::exception&)
            { result.diagnostics.push_back("Camera properties are malformed: " + entity.entityId); }
        }
        if (const auto* mesh = Component(entity, "MeshRenderer"))
        {
            try
            {
                const auto& ids = decode(meshes_, mesh->canonicalProperties, [](const Json& properties)
                {
                    return MeshIds{properties.value("meshAssetId", std::string{}),
                                   properties.value("materialAssetId", std::string{})};
                });
                EditorRenderEntitySnapshot renderEntity;
                renderEntity.sceneEntityId = entity.entityId;
                renderEntity.inWorld = inWorld;
                renderEntity.worldTransform = worldTransform;
                if (entity.foldlight) renderEntity.worldTransform.position.z += entity.foldlight->depth;
                renderEntity.meshArtifactId = ids.mesh;
                renderEntity.materialArtifactId = ids.material;
                if (renderEntity.meshArtifactId.empty() || renderEntity.materialArtifactId.empty())
                    result.diagnostics.push_back("MeshRenderer lacks logical artifact identity: " + entity.entityId);
                else result.snapshot.entities.push_back(std::move(renderEntity));
            }
            catch (const Json::exception&)
            { result.diagnostics.push_back("MeshRenderer properties are malformed: " + entity.entityId); }
        }
        // A sprite is drawn as its picture's quad, see-through, in its layer.
        if (const auto* sprite = Component(entity, "Sprite"))
        {
            auto found = sprites_.find(sprite->canonicalProperties);
            if (found == sprites_.end())
            {
                ++parseCount_;
                found = sprites_.try_emplace(sprite->canonicalProperties).first;
                found->second.value = ReadSprite(sprite->canonicalProperties);
            }
            found->second.used = true;
            if (const auto& look = found->second.value)
            {
                EditorRenderEntitySnapshot renderEntity;
                renderEntity.sceneEntityId = entity.entityId;
                renderEntity.inWorld = inWorld;
                renderEntity.worldTransform = worldTransform;
                if (look->flipX || look->flipY)
                {
                    Transform flip;
                    flip.scale = {look->flipX ? -1.0f : 1.0f, look->flipY ? -1.0f : 1.0f, 1.0f};
                    renderEntity.worldTransform = worldTransform.CombineWith(AffineTransform(flip));
                }
                if (entity.foldlight)
                    renderEntity.facing = entity.foldlight->upright ? SpriteFacing::Upright : SpriteFacing::Screen;
                renderEntity.meshArtifactId = look->asset + ".mesh";
                renderEntity.materialArtifactId = look->asset + ".material";
                renderEntity.color = look->color;
                renderEntity.sortLayer = look->layer;
                renderEntity.sortOrder = look->sortByY
                    ? OrderSeenFromAbove(worldTransform.position.y, look->order) : look->order;
                result.snapshot.entities.push_back(std::move(renderEntity));
            }
            else result.diagnostics.push_back("Sprite properties are malformed: " + entity.entityId);
        }
        // Each cell of a tilemap is drawn as its tile's mesh, and picks as
        // the tilemap's own object.
        if (const auto* tiles = Component(entity, "Tilemap"))
        {
            auto found = tilemaps_.find(tiles->canonicalProperties);
            if (found == tilemaps_.end())
            {
                ++parseCount_;
                found = tilemaps_.try_emplace(tiles->canonicalProperties).first;
                found->second.value = ReadTilemap(tiles->canonicalProperties);
            }
            found->second.used = true;
            if (const auto& tilemap = found->second.value)
            {
                const auto size = static_cast<float>(tilemap->cellSize);
                for (const auto& cell : tilemap->cells)
                {
                    const auto* tile = tilemap->FindTile(cell.tileId);
                    Transform local;
                    local.position = {static_cast<float>(cell.x) * size, static_cast<float>(cell.y) * size, 0.0f};
                    local.scale = {size, size, size};
                    const AffineTransform affine = local;
                    EditorRenderEntitySnapshot renderEntity;
                    renderEntity.sceneEntityId = entity.entityId;
                    renderEntity.inWorld = inWorld;
                    renderEntity.worldTransform = worldTransform.CombineWith(affine);
                    renderEntity.meshArtifactId = tile->meshAssetId;
                    renderEntity.materialArtifactId = tile->materialAssetId;
                    // Tiles drawn as sprites keep the tilemap's place among them.
                    renderEntity.sortLayer = tilemap->layer;
                    renderEntity.sortOrder = tilemap->order;
                    result.snapshot.entities.push_back(std::move(renderEntity));
                }
            }
            else result.diagnostics.push_back("Tilemap properties are malformed: " + entity.entityId);
        }
        if (const auto* light = Component(entity, "DirectionalLight"))
        {
            try
            {
                auto snapshot = decode(lights_, light->canonicalProperties, [](const Json& properties)
                {
                    const auto& color = properties.at("color");
                    EditorDirectionalLightSnapshot value;
                    value.color = {color.at(0).get<float>(), color.at(1).get<float>(),
                        color.at(2).get<float>()};
                    value.intensity = properties.at("intensity").get<float>();
                    value.castsShadows = properties.value("castsShadows", true);
                    return value;
                });
                snapshot.direction = worldTransform.rotation.Rotate({0.0f, -1.0f, 0.0f});
                result.snapshot.directionalLight = snapshot;
                if (inWorld) result.snapshot.worldLight = snapshot;
            }
            catch (const Json::exception&)
            { result.diagnostics.push_back("DirectionalLight properties are malformed: " + entity.entityId); }
        }
    }
    // Never guess which camera to use while the user is switching primaries.
    if (primaryCount != 1) result.snapshot.gameCamera.reset();
    const auto unused = [](const auto& pair) { return !pair.second.used; };
    std::erase_if(meshes_, unused);
    std::erase_if(lights_, unused);
    std::erase_if(cameras_, unused);
    std::erase_if(tilemaps_, unused);
    std::erase_if(sprites_, unused);
    auto& rendered = result.snapshot.entities;
    previousMeshCount_ = rendered.size();
    const auto byId = [](const auto& left, const auto& right)
    { return left.sceneEntityId < right.sceneEntityId; };
    // Stable, so a tilemap's cells keep their order from one build to the next.
    if (!std::is_sorted(rendered.begin(), rendered.end(), byId))
        std::stable_sort(rendered.begin(), rendered.end(), byId);
    posesValid_ = result.Succeeded();
    return result;
}

AffineTransform SceneEntityWorldTransform(const SceneDocument& document, std::string_view entityId)
{
    std::vector<const SceneEntityReadModel*> path;
    const auto* entity = document.FindEntity(entityId);
    while (entity && path.size() < document.Entities().size())
    {
        path.push_back(entity);
        entity = entity->parentEntityId ? document.FindEntity(*entity->parentEntityId) : nullptr;
    }
    if (path.empty()) return {};
    // Start at the root as the snapshot and ECS do. Composing it with identity
    // can renormalize a rounded rotation only on this lookup path.
    AffineTransform world = LocalTransform(*path.back());
    for (auto it = path.rbegin() + 1; it != path.rend(); ++it)
        world = world.CombineWith(LocalTransform(**it));
    return world;
}

} // namespace SagaEditor
