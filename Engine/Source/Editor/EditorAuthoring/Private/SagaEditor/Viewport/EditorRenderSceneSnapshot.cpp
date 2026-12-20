// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"

#include "SagaEditor/Documents/Document.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <vector>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::json;
using SagaEngine::Math::Transform;
using SagaEngine::Math::AffineTransform;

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
}

EditorRenderSceneSnapshotResult BuildEditorRenderSceneSnapshot(const SceneDocument& document)
{
    EditorRenderSceneSnapshotResult result;
    result.snapshot.sceneId = document.SceneId();
    result.snapshot.revisionHash = HashDocumentBytes(document.Snapshot().baseDiskHash +
        std::to_string(document.Snapshot().inMemoryRevision));
    // Reuse the document ID index. Resolve each ancestor once and avoid recursing
    // through deep scenes, including scenes saved in child-before-parent order.
    const auto& entities = document.Entities();
    enum class State : unsigned char { Unseen, Visiting, Done };
    std::vector<State> state(entities.size(), State::Unseen);
    std::vector<AffineTransform> world(entities.size());
    std::vector<std::size_t> path;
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
            const auto* parent = document.FindEntity(*parentId);
            if (!parent)
            {
                result.diagnostics.push_back("Scene snapshot parent is missing: " + *parentId);
                return result;
            }
            cursor = static_cast<std::size_t>(parent - entities.data());
            if (state[cursor] == State::Visiting)
            {
                result.diagnostics.push_back("Scene snapshot encountered a parent cycle: " + parent->entityId);
                return result;
            }
        }
        for (auto it = path.rbegin(); it != path.rend(); ++it)
        {
            const auto& node = entities[*it];
            const AffineTransform local = LocalTransform(node);
            world[*it] = node.parentEntityId ? world[cursor].CombineWith(local) : local;
            state[*it] = State::Done;
            cursor = *it;
        }
        const auto& entity = entities[i];
        const auto& worldTransform = world[i];
        if (const auto* mesh = Component(entity, "MeshRenderer"))
        {
            try
            {
                const auto properties = Json::parse(mesh->canonicalProperties);
                EditorRenderEntitySnapshot renderEntity;
                renderEntity.sceneEntityId = entity.entityId;
                renderEntity.worldTransform = worldTransform;
                renderEntity.meshArtifactId = properties.value("meshAssetId", std::string{});
                renderEntity.materialArtifactId = properties.value("materialAssetId", std::string{});
                if (renderEntity.meshArtifactId.empty() || renderEntity.materialArtifactId.empty())
                    result.diagnostics.push_back("MeshRenderer lacks logical artifact identity: " + entity.entityId);
                else result.snapshot.entities.push_back(std::move(renderEntity));
            }
            catch (const Json::exception&)
            { result.diagnostics.push_back("MeshRenderer properties are malformed: " + entity.entityId); }
        }
        if (const auto* light = Component(entity, "DirectionalLight"))
        {
            try
            {
                const auto properties = Json::parse(light->canonicalProperties);
                const auto color = properties.at("color");
                EditorDirectionalLightSnapshot snapshot;
                snapshot.direction = worldTransform.rotation.Rotate({0.0f, -1.0f, 0.0f});
                snapshot.color = {color.at(0).get<float>(), color.at(1).get<float>(),
                    color.at(2).get<float>()};
                snapshot.intensity = properties.at("intensity").get<float>();
                snapshot.castsShadows = properties.value("castsShadows", true);
                result.snapshot.directionalLight = snapshot;
            }
            catch (const Json::exception&)
            { result.diagnostics.push_back("DirectionalLight properties are malformed: " + entity.entityId); }
        }
    }
    std::sort(result.snapshot.entities.begin(), result.snapshot.entities.end(),
        [](const auto& left, const auto& right)
        { return left.sceneEntityId < right.sceneEntityId; });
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
