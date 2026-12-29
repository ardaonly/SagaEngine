// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

namespace SagaEditor::CoopLinks
{
using Json = nlohmann::json;
inline constexpr const char* Fields[] = {"FirstPlate", "SecondPlate"};

// Only these two Kit settings hold entity references. Never rewrite arbitrary
// text, even if it happens to match an entity id.
inline Json* DoorSettings(Json& component)
{
    if (!component.is_object() || !component.contains("type") || component["type"] != "BehaviorAttachment" ||
        !component.contains("behaviorModuleId") || component["behaviorModuleId"] != "behavior://project/coop-door" ||
        !component.contains("instanceConfiguration")) return nullptr;
    auto& own = component["instanceConfiguration"];
    return own.is_object() ? &own : nullptr;
}

inline bool IsPlate(const Json& object)
{
    if (!object.contains("components") || !object["components"].is_array()) return false;
    for (const auto& part : object["components"])
        if (part.contains("type") && part["type"] == "BehaviorAttachment" &&
            part.contains("behaviorModuleId") && part["behaviorModuleId"] == "behavior://project/coop-plate")
            return true;
    return false;
}

// Parts use the same zero-based object order as the parent links. Validate
// before import, then bind only once every destination id has been reserved.
inline bool Resolve(Json& objects, const std::vector<std::string>* ids = nullptr)
{
    if (!objects.is_array() || (ids && ids->size() != objects.size())) return false;
    for (auto& object : objects)
    {
        if (!object.contains("components") || !object["components"].is_array()) return false;
        for (auto& part : object["components"])
        {
            auto* own = DoorSettings(part);
            if (!own) continue;
            for (const auto* key : Fields)
            {
                auto field = own->find(key);
                if (field == own->end() || *field == "") continue;
                // A scene tree may also contain a direct scene id. A portable
                // My Kit part must never bind to a coincidentally matching id.
                if (ids && field->is_string()) continue;
                if (!field->is_object() || field->size() != 1 || !field->contains("kitObject") ||
                    !field->at("kitObject").is_number_unsigned()) return false;
                const auto index = field->at("kitObject").get<Json::number_unsigned_t>();
                if (index >= objects.size() || !IsPlate(objects[index])) return false;
                if (ids) *field = (*ids)[index];
            }
        }
    }
    return true;
}
} // namespace SagaEditor::CoopLinks
