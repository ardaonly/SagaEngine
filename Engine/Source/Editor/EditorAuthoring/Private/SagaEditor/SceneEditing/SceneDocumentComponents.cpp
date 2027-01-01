// SPDX-License-Identifier: MPL-2.0
/// @file SceneDocumentComponents.cpp
/// @brief Scene document edits to an object's place, kind, components, tiles,
///        properties and appearance.

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/SceneDocumentDetail.h"
#include "SagaEditor/SceneEditing/SceneObjectKinds.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/SceneEditing/CoopLinks.h"
#include "SagaEditor/SceneEditing/Tilemap.h"

#include "SagaEngine/Math/MathConstants.h"
#include "SagaEngine/Math/Quat.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <set>
#include <map>
#include <string_view>
#include <unordered_map>
namespace SagaEditor
{
using namespace SceneDocumentDetail;

namespace
{
/// An older scene moves up to schema 3 the first time an object changes
/// kind or place: every object keeps the kind its components make it and
/// lives in the world, and the scene says what it is (3D unless 2D).
void RaiseToPlaces(Json& next, const std::vector<SceneEntityReadModel>& entities)
{
    if (next.value("schemaVersion", 1) >= 3) return;
    next["schemaVersion"] = 3;
    next["dimension"] = next.value("dimension", std::string{"3D"});
    for (auto& item : next["entities"])
    {
        const auto id = item.value("entityId", std::string{});
        for (const auto& entity : entities)
            if (entity.entityId == id) item["kind"] = entity.kind;
        item["place"] = "World";
    }
}

} // namespace

bool SceneDocument::SetPlace(std::string_view entityId, std::string_view place)
{
    if (!IsScenePlace(place) || impl_->root.is_null()) return false;
    const auto* current = FindEntity(entityId);
    if (!current || current->place == place) return false;
    auto next = impl_->root;
    RaiseToPlaces(next, Entities());
    // It leaves its parent, who lives elsewhere; its children come along.
    if (auto* entity = FindEntityJson(next, entityId)) entity->erase("parentEntityId");
    const auto moved = Subtree(next, {std::string(entityId)});
    for (auto& item : next["entities"])
        if (moved.contains(item.value("entityId", std::string{}))) item["place"] = std::string(place);
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

bool SceneDocument::SetKind(std::string_view entityId, std::string_view kind)
{
    if (!IsSceneObjectKind(kind) || impl_->root.is_null()) return false;
    const auto* current = FindEntity(entityId);
    if (!current || current->kind == kind) return false;
    auto next = impl_->root;
    RaiseToPlaces(next, Entities());
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    (*entity)["kind"] = std::string(kind);
    // The new kind brings what it needs; what the object had stays.
    auto& components = (*entity)["components"];
    const auto has = [&components](std::string_view type)
    {
        for (const auto& component : components)
            if (component.value("type", std::string{}) == type) return true;
        return false;
    };
    for (const auto& type : ComponentsForKind(kind))
        if (!has(type.type))
            components.push_back(Json::parse(type.json));
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

bool SceneDocument::AddComponent(std::string_view entityId, std::string_view componentJson)
{
    Json component;
    try { component = Json::parse(componentJson); }
    catch (const Json::exception&) { return false; }
    if (!component.is_object() || !component.contains("type")) return false;
    auto next = impl_->root;
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    RaiseSchemaForTiles(next, Json::array({component}));
    (*entity)["components"].push_back(std::move(component));
    // A second component of a type is refused by the validator.
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

bool SceneDocument::RemoveComponent(std::string_view entityId, std::string_view type,
                                    std::string_view attachmentId)
{
    if (type == "Transform") return false;
    auto next = impl_->root;
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    auto& components = (*entity)["components"];
    const auto before = components.size();
    components.erase(std::remove_if(components.begin(), components.end(),
        [type, attachmentId](const Json& component)
        {
            return component.value("type", std::string{}) == type &&
                (attachmentId.empty() || component.value("attachmentId", std::string{}) == attachmentId);
        }), components.end());
    if (components.size() == before) return false;
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

bool SceneDocument::SetTilemapContents(std::string_view entityId, const Tilemap& painted)
{
    auto next = impl_->root;
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    for (auto& component : (*entity)["components"])
    {
        if (component.value("type", std::string{}) != "Tilemap") continue;
        // Validate and publish only the complete stroke. Keep the map's
        // original layer, order and cell size, including implicit defaults.
        auto fields = Json::parse(TilemapJson(painted), nullptr, false);
        if (!fields.is_object()) return false;
        if (component.at("tiles") == fields.at("tiles") && component.at("cells") == fields.at("cells"))
            return false;
        component["tiles"] = std::move(fields["tiles"]);
        component["cells"] = std::move(fields["cells"]);
        if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
        return RefreshReadModel();
    }
    return false;
}

bool SceneDocument::SetComponentProperty(std::string_view entityId, std::string_view type,
                                         std::string_view property, std::string_view valueJson,
                                         std::string_view attachmentId)
{
    if (property.empty() || property == "type") return false;
    Json value;
    try { value = Json::parse(valueJson); }
    catch (const Json::exception&) { return false; }
    auto next = impl_->root;
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    for (auto& component : (*entity)["components"])
    {
        if (component.value("type", std::string{}) != type) continue;
        if (!attachmentId.empty() && component.value("attachmentId", std::string{}) != attachmentId) continue;
        if (component.contains(property) && component[std::string(property)] == value) return false;
        component[std::string(property)] = std::move(value);
        // A collider that turns into a polygon or an edge starts from its
        // box: the four corners, or the line along its top. Other shapes
        // have no points.
        if (type == "Collider" && property == "shape")
        {
            const auto shape = component.value("shape", std::string{});
            const bool planar = shape == "Polygon" || shape == "Edge";
            if (!planar) component.erase("points");
            else if (!component.contains("points") || !component["points"].is_array() ||
                     component["points"].size() < (shape == "Polygon" ? 3u : 2u) ||
                     component["points"].size() > (shape == "Polygon" ? 8u : 256u))
            {
                const auto size = component.value("size", Json::array({1.0, 1.0, 1.0}));
                const double halfX = size.is_array() && size.size() == 3 && size[0].is_number()
                    ? 0.5 * size[0].get<double>() : 0.5;
                const double halfY = size.is_array() && size.size() == 3 && size[1].is_number()
                    ? 0.5 * size[1].get<double>() : 0.5;
                component["points"] = shape == "Polygon"
                    ? Json::array({Json::array({-halfX, -halfY}), Json::array({halfX, -halfY}),
                                   Json::array({halfX, halfY}), Json::array({-halfX, halfY})})
                    : Json::array({Json::array({-halfX, halfY}), Json::array({halfX, halfY})});
            }
        }
        if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
        return RefreshReadModel();
    }
    return false;
}

bool SceneDocument::SetAppearance(std::string_view entityId, std::string_view meshAssetId,
                                  std::string_view materialAssetId)
{
    if (meshAssetId.empty() || materialAssetId.empty()) return false;
    auto next = impl_->root;
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    auto& components = (*entity)["components"];
    Json* renderer = nullptr;
    for (auto& component : components)
        if (component.value("type", std::string{}) == "MeshRenderer") renderer = &component;
    if (!renderer)
    {
        components.push_back({{"type", "MeshRenderer"}});
        renderer = &components.back();
    }
    else if (renderer->value("meshAssetId", std::string{}) == meshAssetId &&
             renderer->value("materialAssetId", std::string{}) == materialAssetId)
        return false;
    (*renderer)["meshAssetId"] = std::string(meshAssetId);
    (*renderer)["materialAssetId"] = std::string(materialAssetId);
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

} // namespace SagaEditor
