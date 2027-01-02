// SPDX-License-Identifier: MPL-2.0
/// @file SceneDocumentDetail.h
/// @brief The scene document's state, and the JSON and naming helpers the
///        SceneDocument*.cpp files share. Private to them.

#pragma once

#include "SagaEditor/SceneEditing/SceneDocument.h"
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

namespace SagaEditor::SceneDocumentDetail
{
using Json = nlohmann::json;

// The scene file is written by the editor, so these only show when it was
// edited by hand or saved halfway. They say what is wrong in the words the
// Inspector uses; the code keeps the exact rule.
std::vector<DocumentDiagnostic> ValidateScene(const Json& root);

template <std::size_t N>
inline std::array<double, N> ReadArray(const Json& value)
{
    std::array<double, N> result{};
    for (std::size_t i = 0; i < N; ++i) result[i] = value[i].get<double>();
    return result;
}

inline Json* FindEntityJson(Json& root, std::string_view id)
{
    for (auto& entity : root["entities"])
        if (entity.value("entityId", std::string{}) == id) return &entity;
    return nullptr;
}

/// The entity and every entity parented under it, directly or not.
inline std::set<std::string> Subtree(const Json& root, const std::set<std::string>& roots)
{
    auto result = roots;
    for (bool grew = true; grew;)
    {
        grew = false;
        for (const auto& entity : root["entities"])
        {
            const auto parent = entity.value("parentEntityId", std::string{});
            if (!parent.empty() && result.contains(parent) &&
                result.insert(entity.value("entityId", std::string{})).second)
                grew = true;
        }
    }
    return result;
}

} // namespace SagaEditor::SceneDocumentDetail

namespace SagaEditor
{
using namespace SceneDocumentDetail;

struct SceneDocument::Impl
{
    Json root;
    // Only set while ReplaceText synchronously validates a staged tree.
    std::optional<std::string> stagedBytes;
    TextDocument text;
    std::string sceneId;
    std::vector<SceneEntityReadModel> entities;
    // Views borrow entity IDs. Build after all vector growth, clear before mutation.
    std::unordered_map<std::string_view, std::size_t> byId;
    std::map<ChangeSubscription, ChangeCallback> callbacks;
    ChangeSubscription nextSubscription = 1;

    // The id is built before the path is moved: argument evaluation order is
    // unspecified, and MSVC moved the path first, leaving the id "scene:".
    explicit Impl(const std::filesystem::path& path)
        : text("scene:" + path.filename().string(), DocumentKind::Scene,
               path, 1, true, [this](const std::string& bytes) { return Validate(bytes); }) {}

    std::vector<DocumentDiagnostic> Validate(const std::string& bytes) const
    {
        try
        {
            // The same schema and reference checks run on every path. Only the exact
            // serialization of the current append can reuse the in-memory JSON.
            if (stagedBytes && *stagedBytes == bytes) return ValidateScene(root);
            return ValidateScene(Json::parse(bytes));
        }
        catch (const Json::exception& error)
        {
            return {{"Scene.JsonInvalid",
                std::string("The scene file is damaged and cannot be read. ") + error.what()}};
        }
    }

    bool AppendTree(Json& tree)
    {
        auto& target = root.at("entities");
        struct PendingAppend
        {
            Json& array;
            std::optional<std::string>& bytes;
            std::size_t originalSize;
            bool committed = false;

            ~PendingAppend()
            {
                bytes.reset();
                if (!committed) array.get_ref<Json::array_t&>().resize(originalSize);
            }
        } pending{target, stagedBytes, target.size()};

        target.get_ref<Json::array_t&>().reserve(target.size() + tree.size());
        for (auto& entity : tree) target.push_back(std::move(entity));
        stagedBytes = root.dump(2);
        stagedBytes->push_back('\n');
        pending.committed = text.ReplaceText(*stagedBytes);
        return pending.committed;
    }
};

} // namespace SagaEditor

namespace SagaEditor::SceneDocumentDetail
{
/// Tiles, colliders, physics bodies, trigger zones, lamps and event
/// bindings need scene schema 2, which only adds component types to schema
/// 1. A scene made before them moves up when it first gets one, so a scene
/// from any project can take them.
inline void RaiseSchemaForTiles(Json& next, const Json& components)
{
    if (next.value("schemaVersion", 1) != 1) return;
    static constexpr std::string_view kSchemaTwoTypes[] = {"Tilemap", "Collider", "RigidBody", "TriggerVolume",
        "TriggerParticipant", "PointLight", "SpotLight", "ScriptEventBinding", "Sprite", "SpriteAnimation", "CharacterAnimation", "Camera2D", "Parallax", "SceneFade",
        "Gravity2D", "Joint2D"};
    for (const auto& component : components)
    {
        if (!component.is_object()) continue;
        const auto type = component.value("type", std::string{});
        if (std::find(std::begin(kSchemaTwoTypes), std::end(kSchemaTwoTypes), type) != std::end(kSchemaTwoTypes))
        {
            next["schemaVersion"] = 2;
            return;
        }
    }
}

} // namespace SagaEditor::SceneDocumentDetail
