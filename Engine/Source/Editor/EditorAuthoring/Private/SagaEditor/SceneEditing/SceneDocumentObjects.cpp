// SPDX-License-Identifier: MPL-2.0
/// @file SceneDocumentObjects.cpp
/// @brief Scene document edits to the camera, the scene's dimension and its
///        objects: renaming, moving, creating, deleting, copying and parenting.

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

/// "Red Door" -> "red-door"; empty or symbol-only names become "entity".
std::string SlugFromName(std::string_view name)
{
    std::string slug;
    for (const unsigned char c : name)
    {
        if (std::isalnum(c)) slug.push_back(static_cast<char>(std::tolower(c)));
        else if (!slug.empty() && slug.back() != '-') slug.push_back('-');
    }
    while (!slug.empty() && slug.back() == '-') slug.pop_back();
    return slug.empty() ? std::string{"entity"} : slug;
}

std::string UniqueValue(const std::string& base, const std::set<std::string>& taken)
{
    if (!taken.contains(base)) return base;
    for (int index = 2;; ++index)
    {
        auto candidate = base + "-" + std::to_string(index);
        if (!taken.contains(candidate)) return candidate;
    }
}

/// "Door" -> "Door (1)", "Door (1)" -> "Door (2)", skipping names in use.
std::string NextCopyName(const std::string& name, const std::set<std::string>& taken)
{
    auto stem = name;
    if (stem.size() > 4 && stem.back() == ')')
    {
        const auto open = stem.rfind(" (");
        if (open != std::string::npos && open + 2 < stem.size() - 1 &&
            std::all_of(stem.begin() + static_cast<std::ptrdiff_t>(open) + 2, stem.end() - 1,
                [](unsigned char c) { return std::isdigit(c) != 0; }))
            stem = stem.substr(0, open);
    }
    for (int index = 1;; ++index)
    {
        auto candidate = stem + " (" + std::to_string(index) + ")";
        if (!taken.contains(candidate)) return candidate;
    }
}

std::set<std::string> EntityIds(const Json& root)
{
    std::set<std::string> ids;
    for (const auto& entity : root["entities"]) ids.insert(entity.value("entityId", std::string{}));
    return ids;
}

} // namespace

SceneCameraTarget SceneDocument::CameraTarget() const
{
    using Kind = SceneCameraTarget::Kind;
    SceneCameraTarget target;
    if (!impl_->root.is_object() || !impl_->root.contains("entities")) return target;
    for (const auto& entity : impl_->root.at("entities"))
    {
        if (entity.contains("place") && entity.at("place") != "World") continue;
        for (const auto& component : entity.at("components"))
        {
            if (component.at("type") != "Camera") continue;
            if (target.kind == Kind::Empty) target.kind = Kind::NeedsPrimary;
            if (!component.at("primary").get<bool>()) continue;
            if (target.kind == Kind::Primary) return {Kind::NeedsPrimary, {}};
            target = {Kind::Primary, entity.at("entityId").get<std::string>()};
        }
    }
    return target;
}

bool SceneDocument::SetPrimaryCamera(std::string_view entityId)
{
    const auto* selected = FindEntity(entityId);
    if (!selected || selected->place != "World" || !selected->transform) return false;
    auto next = impl_->root;
    bool found = false;
    for (auto& entity : next.at("entities"))
    {
        if (entity.contains("place") && entity.at("place") != "World") continue;
        const bool primary = entity.at("entityId").get_ref<const std::string&>() == entityId;
        for (auto& component : entity.at("components"))
        {
            if (component.at("type") != "Camera") continue;
            component["primary"] = primary;
            if (primary) found = true;
        }
    }
    if (!found || next == impl_->root) return false;
    return impl_->text.ReplaceText(next.dump(2) + "\n") && RefreshReadModel();
}

CameraFrameResult SceneDocument::SetCameraFrame(std::string_view id, const SceneCameraFrame& frame)
{
    using Result = CameraFrameResult;
    const auto target = CameraTarget();
    if (target.kind == SceneCameraTarget::Kind::NeedsPrimary) return Result::NeedsPrimary;
    if (target.entityId != id || !impl_->root.is_object()) return Result::Rejected;

    const bool ortho = frame.orthographicSize > 0;
    const double spread = ortho ? frame.orthographicSize : frame.verticalFovDegrees;
    if (!std::isfinite(frame.orthographicSize) || frame.orthographicSize < 0 ||
        !std::isfinite(spread) || spread <= 0 || (!ortho && spread >= 180) ||
        (!ortho && Dimension() == SceneDimension::TwoD)) return Result::InvalidView;
    for (double value : frame.position)
        if (!std::isfinite(value)) return Result::InvalidView;
    double norm = 0;
    for (double value : frame.rotation) norm += value * value;
    if (!std::isfinite(norm) || std::abs(norm - 1.0) > 1e-4) return Result::InvalidView;

    const char* projection = ortho ? "Orthographic" : "Perspective";
    const char* field = ortho ? "orthographicSize" : "verticalFovDegrees";
    if (id.empty())
    {
        if (!std::isfinite(frame.nearClip) || !std::isfinite(frame.farClip) ||
            frame.nearClip <= 0 || frame.farClip <= frame.nearClip) return Result::InvalidView;
        const Json pose = {{"type", "Transform"}, {"position", frame.position},
                           {"rotation", frame.rotation}, {"scale", {1, 1, 1}}};
        const Json lens = {{"type", "Camera"}, {"primary", true}, {"projection", projection},
                           {field, spread}, {"nearClip", frame.nearClip}, {"farClip", frame.farClip}};
        return CreateEntity("Game Camera", std::nullopt, Json::array({pose, lens}).dump(),
                            "Camera", "World") ? Result::Created : Result::Rejected;
    }

    auto next = impl_->root;
    auto* entity = FindEntityJson(next, id);
    if (!entity) return Result::Rejected;
    Json* pose = nullptr;
    Json* lens = nullptr;
    for (auto& component : entity->at("components"))
    {
        if (component.at("type") == "Transform") pose = &component;
        if (component.at("type") == "Camera") lens = &component;
    }
    if (!pose || !lens) return Result::Rejected;
    (*pose)["position"] = frame.position;
    (*pose)["rotation"] = frame.rotation;
    (*lens)["projection"] = projection;
    lens->erase(ortho ? "verticalFovDegrees" : "orthographicSize");
    (*lens)[field] = spread;
    if (next == impl_->root) return Result::Unchanged;
    // Replace the two components together so observers never see a half-framed shot.
    if (!impl_->text.ReplaceText(next.dump(2) + "\n") || !RefreshReadModel()) return Result::Rejected;
    return Result::Updated;
}

bool SceneDocument::SetDimension(SceneDimension dimension)
{
    if (!impl_->root.is_object() || dimension == Dimension()) return false;
    auto next = impl_->root;
    const bool twoD = dimension == SceneDimension::TwoD;
    // A 3D scene stays without the field, so files made before 2D existed
    // read the same.
    if (twoD) next["dimension"] = "2D";
    else if (next.value("schemaVersion", 1) >= 3) next["dimension"] = "3D";
    else next.erase("dimension");
    for (auto& entity : next["entities"])
    {
        Json* camera = nullptr;
        Json* transform = nullptr;
        for (auto& component : entity["components"])
        {
            const auto type = component.value("type", std::string{});
            if (type == "Camera") camera = &component;
            else if (type == "Transform") transform = &component;
            // Polygons, edges and one-way platforms are 2D only; in 3D the
            // collider keeps its size as a box.
            else if (type == "Collider" && !twoD)
            {
                const auto shape = component.value("shape", std::string{});
                if (shape == "Polygon" || shape == "Edge") component["shape"] = "Box";
                component.erase("points");
                component.erase("oneWay");
            }
        }
        if (!camera) continue;
        if (twoD && camera->value("projection", std::string{}) != "Orthographic")
        {
            camera->erase("verticalFovDegrees");
            (*camera)["projection"] = "Orthographic";
            (*camera)["orthographicSize"] = 5.0;
            // Looking down -Z at the X/Y plane, from in front of it.
            if (transform)
            {
                (*transform)["rotation"] = Json::array({0.0, 0.0, 0.0, 1.0});
                auto& position = (*transform)["position"];
                if (position.is_array() && position.size() == 3 && position[2].is_number() &&
                    position[2].get<double>() < 1.0)
                    position[2] = 10.0;
            }
        }
        else if (!twoD && camera->value("projection", std::string{}) != "Perspective")
        {
            camera->erase("orthographicSize");
            (*camera)["projection"] = "Perspective";
            (*camera)["verticalFovDegrees"] = 60.0;
        }
    }
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

bool SceneDocument::RenameEntity(std::string_view entityId, std::string name)
{
    if (name.empty()) return false;
    auto next = impl_->root;
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    (*entity)["name"] = std::move(name);
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

bool SceneDocument::SetTransform(std::string_view entityId,
                                 const SceneTransformReadModel& transform)
{
    auto finite = [](double value) { return std::isfinite(value); };
    for (double value : transform.position) if (!finite(value)) return false;
    for (double value : transform.rotation) if (!finite(value)) return false;
    for (double value : transform.scale) if (!finite(value)) return false;
    auto next = impl_->root;
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    for (auto& component : (*entity)["components"])
    {
        if (component.value("type", std::string{}) != "Transform") continue;
        component["position"] = transform.position;
        component["rotation"] = transform.rotation;
        component["scale"] = transform.scale;
        if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
        return RefreshReadModel();
    }
    return false;
}

namespace
{

/// Gives a new object of a schema 3 scene its kind and place: the kind
/// asked for, or the one its components make it, and its parent's place, or
/// the one asked for at the top level. Older scenes take neither.
bool GiveKindAndPlace(const Json& scene, Json& entity, std::string_view kind, std::string_view place)
{
    if (scene.value("schemaVersion", 1) < 3) return true;
    const auto has = [&entity](std::string_view type)
    {
        for (const auto& component : entity["components"])
            if (component.is_object() && component.value("type", std::string{}) == type) return true;
        return false;
    };
    if (!kind.empty() && !IsSceneObjectKind(kind)) return false;
    entity["kind"] = kind.empty()
        ? std::string(InferSceneObjectKind(has, entity.value("name", std::string{})))
        : std::string(kind);
    std::string where = place.empty() ? "World" : std::string(place);
    if (entity.contains("parentEntityId"))
        for (const auto& other : scene["entities"])
            if (other.value("entityId", std::string{}) == entity["parentEntityId"].get<std::string>())
                where = other.value("place", std::string{"World"});
    if (!IsScenePlace(where)) return false;
    entity["place"] = where;
    return true;
}

template<class Edit>
bool ApplyTransformBatch(Json& next, std::span<const Edit> edits)
{
    std::unordered_map<std::string_view, const Edit*> pending;
    pending.reserve(edits.size());
    for (const auto& edit : edits)
    {
        if (!pending.emplace(edit.entityId, &edit).second) return false;
    }

    // Resolve the whole batch before publishing any text or notifying observers.
    bool changed = false;
    for (auto& entity : next.at("entities"))
    {
        const auto it = pending.find(entity.at("entityId").get_ref<const std::string&>());
        if (it == pending.end()) continue;
        for (auto& component : entity.at("components"))
        {
            if (component.at("type") != "Transform") continue;
            const auto assign = [&]<std::size_t N>(const char* field, const std::array<double, N>& values)
            {
                for (double v : values) if (!std::isfinite(v)) return false;
                if (!component.contains(field) || ReadArray<N>(component.at(field)) != values)
                {
                    component[field] = values;
                    changed = true;
                }
                return true;
            };
            const auto& edit = *it->second;
            if constexpr (requires { edit.transform; })
            {
                const auto& value = edit.transform;
                double norm = 0;
                for (double v : value.rotation) norm += v * v;
                if (!(norm > 0) || !std::isfinite(norm) ||
                    !assign("position", value.position) || !assign("rotation", value.rotation) ||
                    !assign("scale", value.scale)) return false;
            }
            else if (!assign("position", edit.position)) return false;
            pending.erase(it);
            break;
        }
        if (pending.empty()) break;
    }
    return changed && pending.empty();
}

} // namespace

bool SceneDocument::SetPositions(std::span<const ScenePositionEdit> edits)
{
    if (edits.empty() || impl_->root.is_null()) return false;
    auto next = impl_->root;
    if (!ApplyTransformBatch(next, edits)) return false;
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    // ReplaceText validated this exact serialization. Reuse the candidate DOM.
    impl_->root = std::move(next);
    return PublishReadModel();
}

bool SceneDocument::SetTransforms(std::span<const SceneTransformEdit> edits)
{
    if (edits.empty() || impl_->root.is_null()) return false;
    auto next = impl_->root;
    if (!ApplyTransformBatch(next, edits)) return false;
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    impl_->root = std::move(next);
    return PublishReadModel();
}

std::optional<std::string> SceneDocument::CreateEntity(
    std::string name, std::optional<std::string> parentEntityId,
    std::string_view componentsJson, std::string_view kind, std::string_view place)
{
    if (name.empty() || impl_->root.is_null()) return std::nullopt;
    Json components;
    try { components = Json::parse(componentsJson); }
    catch (const Json::exception&) { return std::nullopt; }
    if (!components.is_array()) return std::nullopt;
    auto next = impl_->root;
    const auto id = UniqueValue(SlugFromName(name), EntityIds(next));
    // A ready-made piece names its behavior attachment "attachment://{entity}/coin":
    // the placeholder becomes the new id, kept unique like a duplicate's.
    std::set<std::string> takenAttachments;
    for (const auto& entity : next["entities"])
        for (const auto& component : entity["components"])
            if (component.contains("attachmentId"))
                takenAttachments.insert(component.value("attachmentId", std::string{}));
    for (auto& component : components)
    {
        if (!component.is_object() || !component.contains("attachmentId") ||
            !component["attachmentId"].is_string()) continue;
        auto attachment = component["attachmentId"].get<std::string>();
        constexpr std::string_view placeholder = "{entity}";
        if (const auto at = attachment.find(placeholder); at != std::string::npos)
            attachment.replace(at, placeholder.size(), id);
        attachment = UniqueValue(attachment, takenAttachments);
        takenAttachments.insert(attachment);
        component["attachmentId"] = attachment;
    }
    Json entity = {{"entityId", id}, {"name", std::move(name)},
                   {"components", std::move(components)}};
    if (parentEntityId) entity["parentEntityId"] = *parentEntityId;
    RaiseSchemaForTiles(next, entity["components"]);
    if (!GiveKindAndPlace(next, entity, kind, place)) return std::nullopt;
    next["entities"].push_back(std::move(entity));
    if (!impl_->text.ReplaceText(next.dump(2) + "\n") || !RefreshReadModel())
        return std::nullopt;
    return id;
}

std::optional<std::string> SceneDocument::CreateEntityTree(
    std::optional<std::string> parentEntityId, std::string_view treeJson)
{
    if (impl_->root.is_null()) return std::nullopt;
    if (parentEntityId && !FindEntity(*parentEntityId)) return std::nullopt;
    Json tree;
    try { tree = Json::parse(treeJson); }
    catch (const Json::exception&) { return std::nullopt; }
    if (!tree.is_array() || tree.empty()) return std::nullopt;
    auto takenIds = EntityIds(impl_->root);
    std::set<std::string> takenAttachments;
    for (const auto& entity : impl_->root.at("entities"))
        for (const auto& component : entity["components"])
            if (component.contains("attachmentId"))
                takenAttachments.insert(component.value("attachmentId", std::string{}));
    std::vector<std::string> ids;
    ids.reserve(tree.size());
    for (std::size_t index = 0; index < tree.size(); ++index)
    {
        auto& item = tree[index];
        if (!item.is_object() || !item.contains("name") || !item["name"].is_string() ||
            item["name"].get<std::string>().empty() || !item.contains("components") ||
            !item["components"].is_array()) return std::nullopt;
        // An object lists its parent by its place in the tree, before it.
        std::optional<std::string> parent = parentEntityId;
        if (item.contains("parent") && item["parent"].is_null())
            parent.reset();
        else if (item.contains("parent"))
        {
            if (!item["parent"].is_number_unsigned() || item["parent"].get<std::size_t>() >= index)
                return std::nullopt;
            parent = ids[item["parent"].get<std::size_t>()];
        }
        const auto name = item["name"].get<std::string>();
        const auto kind = item.contains("kind") && item["kind"].is_string()
            ? item["kind"].get<std::string>() : std::string{};
        // A top item may say where it goes, such as the Player Template; a child goes with its parent.
        const auto place = item.contains("place") && item["place"].is_string()
            ? item["place"].get<std::string>() : std::string{};
        const auto id = UniqueValue(SlugFromName(name), takenIds);
        takenIds.insert(id);
        auto components = std::move(item["components"]);
        for (auto& component : components)
        {
            if (!component.is_object() || !component.contains("attachmentId") ||
                !component["attachmentId"].is_string()) continue;
            auto attachment = component["attachmentId"].get<std::string>();
            constexpr std::string_view placeholder = "{entity}";
            if (const auto at = attachment.find(placeholder); at != std::string::npos)
                attachment.replace(at, placeholder.size(), id);
            attachment = UniqueValue(attachment, takenAttachments);
            takenAttachments.insert(attachment);
            component["attachmentId"] = attachment;
        }
        item = Json::object();
        item["entityId"] = id;
        item["name"] = name;
        item["components"] = std::move(components);
        if (parent) item["parentEntityId"] = *parent;
        if (impl_->root.value("schemaVersion", 1) >= 3)
        {
            // The scene with the earlier items of the tree, so a child finds
            // the place of a parent made in the same step.
            Json scene = {{"schemaVersion", 3}, {"entities", impl_->root.at("entities")}};
            for (std::size_t earlier = 0; earlier < index; ++earlier) scene["entities"].push_back(tree[earlier]);
            if (!GiveKindAndPlace(scene, item, kind, place)) return std::nullopt;
        }
        ids.push_back(id);
    }

    if (!CoopLinks::Resolve(tree, &ids)) return std::nullopt;

    // Resolve the entire tree before touching the scene. ReplaceText owns validation,
    // history and recovery. Notify observers only after the new IDs are indexed.
    const auto prefix = impl_->entities.size();
    const auto schema = impl_->root.value("schemaVersion", 1);
    for (const auto& item : tree) RaiseSchemaForTiles(impl_->root, item["components"]);
    if (!impl_->AppendTree(tree))
    {
        impl_->root["schemaVersion"] = schema;
        return std::nullopt;
    }
    if (!PublishReadModel(prefix)) return std::nullopt;
    return ids.front();
}

bool SceneDocument::DeleteEntities(const std::vector<std::string>& entityIds)
{
    if (entityIds.empty() || impl_->root.is_null()) return false;
    for (const auto& id : entityIds)
        if (!FindEntity(id)) return false;
    auto next = impl_->root;
    const auto removed = Subtree(next, {entityIds.begin(), entityIds.end()});
    auto& entities = next["entities"];
    entities.erase(std::remove_if(entities.begin(), entities.end(), [&](const Json& entity)
        { return removed.contains(entity.value("entityId", std::string{})); }),
        entities.end());
    // The scene validator refuses a scene whose remaining entities still
    // name a removed one, so a referenced entity is not deleted.
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

std::optional<std::string> SceneDocument::DuplicateEntity(std::string_view entityId)
{
    auto copies = DuplicateEntities({std::string(entityId)});
    if (copies.empty()) return std::nullopt;
    return copies.front();
}

std::vector<std::string> SceneDocument::DuplicateEntities(const std::vector<std::string>& entityIds)
{
    if (entityIds.empty() || impl_->root.is_null()) return {};
    const auto* first = FindEntity(entityIds.front());
    if (!first) return {};
    std::set<std::string> roots;
    for (const auto& id : entityIds)
    {
        const auto* entity = FindEntity(id);
        if (!entity || entity->place != first->place || entity->parentEntityId != first->parentEntityId ||
            !roots.insert(id).second) return {};
    }
    auto next = impl_->root;
    const auto copied = Subtree(next, roots);
    auto takenIds = EntityIds(next);
    std::set<std::string> takenNames;
    std::set<std::string> takenAttachments;
    for (const auto& entity : next["entities"])
    {
        takenNames.insert(entity.value("name", std::string{}));
        for (const auto& component : entity["components"])
            if (component.contains("attachmentId"))
                takenAttachments.insert(component.value("attachmentId", std::string{}));
    }
    // New ids for every copied entity and behavior attachment, so references
    // inside the copy point at the copy and never at the original.
    std::map<std::string, std::string> entityMap;
    std::map<std::string, std::string> attachmentMap;
    std::size_t lastIndex = 0;
    for (std::size_t index = 0; index < next["entities"].size(); ++index)
    {
        const auto& entity = next["entities"][index];
        const auto id = entity.value("entityId", std::string{});
        if (!copied.contains(id)) continue;
        lastIndex = index;
        entityMap[id] = UniqueValue(id, takenIds);
        takenIds.insert(entityMap[id]);
        for (const auto& component : entity["components"])
            if (component.contains("attachmentId"))
            {
                const auto attachment = component.value("attachmentId", std::string{});
                attachmentMap[attachment] = UniqueValue(attachment, takenAttachments);
                takenAttachments.insert(attachmentMap[attachment]);
            }
    }
    auto remap = [](Json& object, std::string_view field,
                    const std::map<std::string, std::string>& map)
    {
        const auto found = object.find(std::string(field));
        if (found == object.end() || !found->is_string()) return;
        const auto mapped = map.find(found->get<std::string>());
        if (mapped != map.end()) *found = mapped->second;
    };
    Json copies = Json::array();
    for (const auto& entity : next["entities"])
    {
        if (!copied.contains(entity.value("entityId", std::string{}))) continue;
        auto copy = entity;
        remap(copy, "entityId", entityMap);
        remap(copy, "parentEntityId", entityMap);
        if (roots.contains(entity.at("entityId").get<std::string>()))
        {
            copy["name"] = NextCopyName(copy.value("name", std::string{}), takenNames);
            takenNames.insert(copy["name"].get<std::string>());
        }
        for (auto& component : copy["components"])
        {
            remap(component, "attachmentId", attachmentMap);
            remap(component, "targetAttachmentId", attachmentMap);
            remap(component, "sourceEntityId", entityMap);
            remap(component, "targetEntityId", entityMap);
            if (auto* settings = CoopLinks::DoorSettings(component))
                for (const auto* key : CoopLinks::Fields) remap(*settings, key, entityMap);
        }
        copies.push_back(std::move(copy));
    }
    auto& entities = next["entities"];
    entities.insert(entities.begin() + static_cast<std::ptrdiff_t>(lastIndex) + 1,
                    copies.begin(), copies.end());
    if (!impl_->text.ReplaceText(next.dump(2) + "\n") || !RefreshReadModel())
        return {};
    std::vector<std::string> result;
    for (const auto& id : entityIds) result.push_back(entityMap.at(id));
    return result;
}

bool SceneDocument::SetParent(std::string_view entityId,
                              std::optional<std::string> parentEntityId)
{
    if (parentEntityId && (*parentEntityId == entityId || !FindEntity(*parentEntityId)))
        return false;
    auto next = impl_->root;
    auto* entity = FindEntityJson(next, entityId);
    if (!entity) return false;
    if (parentEntityId) (*entity)["parentEntityId"] = *parentEntityId;
    else entity->erase("parentEntityId");
    // Under a new parent the object and its children live where it lives.
    if (parentEntityId && next.value("schemaVersion", 1) >= 3)
    {
        const auto* parent = FindEntityJson(next, *parentEntityId);
        const auto place = parent ? parent->value("place", std::string{"World"}) : std::string{"World"};
        const auto moved = Subtree(next, {std::string(entityId)});
        for (auto& item : next["entities"])
            if (moved.contains(item.value("entityId", std::string{}))) item["place"] = place;
    }
    // A move under one of its own children is a cycle; the validator refuses it.
    if (!impl_->text.ReplaceText(next.dump(2) + "\n")) return false;
    return RefreshReadModel();
}

} // namespace SagaEditor
