// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/VisualBlocks/BlockNames.h"

#include "SagaEditor/Kit/CharacterPicture.h"
#include "SagaEditor/Kit/ProjectSounds.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/VisualBlocks/BehaviorBlocksController.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <set>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::json;

/// Small letters and numbers only, as a game compares scene names.
std::string Loose(std::string_view text)
{
    std::string loose;
    for (const char c : text)
    {
        if (c >= 'A' && c <= 'Z') loose += static_cast<char>(c - 'A' + 'a');
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || static_cast<unsigned char>(c) >= 0x80) loose += c;
    }
    return loose;
}

std::string WithoutDigits(std::string text)
{
    std::erase_if(text, [](char c) { return c >= '0' && c <= '9'; });
    return text;
}

/// How many letters to add, drop, change or swap with their neighbour to
/// turn one word into the other.
std::size_t Distance(const std::string& a, const std::string& b)
{
    std::vector<std::size_t> before, last(b.size() + 1), now(b.size() + 1);
    for (std::size_t at = 0; at <= b.size(); ++at) last[at] = at;
    for (std::size_t i = 1; i <= a.size(); ++i)
    {
        now[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j)
        {
            now[j] = std::min({last[j] + 1, now[j - 1] + 1, last[j - 1] + (a[i - 1] == b[j - 1] ? 0U : 1U)});
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1])
                now[j] = std::min(now[j], before[j - 2] + 1);
        }
        before = last;
        last = now;
    }
    return last[b.size()];
}

std::string Closest(BlockNameKind kind, std::string_view written, const std::vector<BlockName>& known)
{
    const auto wanted = Loose(written);
    if (wanted.empty() || wanted.size() > 200) return {};
    std::string best;
    std::size_t bestDistance = std::max<std::size_t>(1, wanted.size() / 3) + 1;
    // One letter of a very short name makes it another name.
    if (wanted.size() < 3) bestDistance = 1;
    for (const auto& entry : known)
        for (const auto* text : {&entry.name, &entry.label})
        {
            const auto loose = Loose(*text);
            if (loose.empty() || loose.size() > 200) continue;
            const auto distance = Distance(wanted, loose);
            // "enemy-2" is no slip for "enemy-1": a numbered object may be made in the game.
            if (kind == BlockNameKind::Object && distance > 0 && WithoutDigits(wanted) == WithoutDigits(loose)) continue;
            if (distance < bestDistance)
            {
                bestDistance = distance;
                best = entry.name;
            }
        }
    return best;
}

/// The object and everything under it.
std::vector<const SceneEntityReadModel*> Family(const SceneDocument& scene, const std::string& entityId)
{
    std::vector<const SceneEntityReadModel*> family;
    if (const auto* top = scene.FindEntity(entityId)) family.push_back(top);
    for (std::size_t i = 0; i < family.size() && family.size() <= scene.Entities().size(); ++i)
        for (const auto& entity : scene.Entities())
            if (entity.parentEntityId == family[i]->entityId) family.push_back(&entity);
    return family;
}

/// A character's animations, each shown by a few moments of it.
void AddCharacterAnimations(const SceneDocument& scene, const SceneEntityReadModel& entity, const Json& component,
                            bool offered, std::vector<BlockName>& names, std::set<std::string>& seen)
{
    constexpr int kMoments = 12;
    CharacterPose pose;
    pose.rigAssetId = component.value("rigAssetId", std::string{});
    pose.steps = kMoments;
    for (const auto* part : Family(scene, entity.entityId))
        for (const auto& shown : part->components)
        {
            if (shown.type != "MeshRenderer") continue;
            const auto renderer = Json::parse(shown.canonicalProperties, nullptr, false);
            const auto mesh = renderer.is_object() ? renderer.value("meshAssetId", std::string{}) : std::string{};
            if (mesh.size() > 5 && mesh.ends_with(".mesh")) pose.models.push_back(mesh.substr(0, mesh.size() - 5));
        }
    for (const auto& clip : component["clips"])
    {
        if (!clip.is_object() || !clip.contains("name") || !clip["name"].is_string()) continue;
        BlockName name;
        name.name = pose.clip = clip["name"].get<std::string>();
        if (!seen.insert(name.name).second) continue;
        name.note = entity.name;
        name.offered = offered;
        if (!pose.models.empty())
            for (pose.step = 0; pose.step < kMoments; ++pose.step) name.frames.push_back(CharacterFrame(pose));
        name.framesPerSecond = 10.0;
        names.push_back(std::move(name));
    }
}

void AddAnimations(const SceneDocument& scene, const SceneEntityReadModel& entity, bool offered,
                   std::vector<BlockName>& names, std::set<std::string>& seen)
{
    for (const auto& component : entity.components)
    {
        if (component.type != "SpriteAnimation" && component.type != "CharacterAnimation") continue;
        const auto json = Json::parse(component.canonicalProperties, nullptr, false);
        if (!json.is_object() || !json.contains("clips") || !json["clips"].is_array()) continue;
        if (component.type == "CharacterAnimation")
        {
            AddCharacterAnimations(scene, entity, json, offered, names, seen);
            continue;
        }
        for (const auto& clip : json["clips"])
        {
            if (!clip.is_object() || !clip.contains("name") || !clip["name"].is_string()) continue;
            BlockName name;
            name.name = clip["name"].get<std::string>();
            if (!seen.insert(name.name).second) continue;
            name.note = entity.name;
            name.offered = offered;
            if (clip.contains("frames") && clip["frames"].is_array())
                for (const auto& frame : clip["frames"])
                    if (frame.is_string()) name.frames.push_back(frame.get<std::string>());
            if (clip.contains("framesPerSecond") && clip["framesPerSecond"].is_number())
                name.framesPerSecond = clip["framesPerSecond"].get<double>();
            names.push_back(std::move(name));
        }
    }
}

std::vector<BlockName> Animations(const EditorDocumentWorkspace& workspace, const std::string& selected)
{
    std::vector<BlockName> names;
    std::set<std::string> seen;
    const auto* open = workspace.ActiveScene();
    // A script on a player often moves the character under it, as the game does.
    if (open && !selected.empty())
        for (const auto* entity : Family(*open, selected))
        {
            AddAnimations(*open, *entity, true, names, seen);
            if (!names.empty()) break;
        }
    const bool own = !names.empty();
    if (open)
        for (const auto& entity : open->Entities()) AddAnimations(*open, entity, !own, names, seen);
    for (const auto& scene : workspace.Scenes())
        if (scene.get() != open)
            for (const auto& entity : scene->Entities()) AddAnimations(*scene, entity, false, names, seen);
    return names;
}

std::vector<BlockName> Objects(const EditorDocumentWorkspace& workspace)
{
    std::vector<BlockName> names;
    std::set<std::string> seen;
    const auto add = [&](const SceneDocument& scene, bool offered)
    {
        for (const auto& entity : scene.Entities())
            if (seen.insert(entity.entityId).second)
                names.push_back({.name = entity.entityId,
                                 .label = entity.name == entity.entityId ? std::string{} : entity.name,
                                 .offered = offered});
    };
    const auto* open = workspace.ActiveScene();
    if (open) add(*open, true);
    for (const auto& scene : workspace.Scenes())
        if (scene.get() != open) add(*scene, false);
    return names;
}
} // namespace

BlockNameKind BlockNameKindOf(std::string_view templateId, const BehaviorBlockSlot& slot)
{
    if (slot.kind != "Text") return BlockNameKind::None;
    const std::string_view name = slot.name;
    // These two call the scene's box "name", as their sentence does.
    if (name == "scene" || (name == "name" && templateId.starts_with("game.load-scene"))) return BlockNameKind::Scene;
    if (name == "sound" || name == "music") return BlockNameKind::Sound;
    if (name == "target" || name == "character" || name == "ghost") return BlockNameKind::Object;
    if (name == "clip") return BlockNameKind::Animation;
    return BlockNameKind::None;
}

BlockNameKind ValueNameKindOf(std::string_view valueBlock)
{
    for (const std::string_view asks : {"value.distance", "value.near", "value.touching", "value.exists"})
        if (valueBlock == asks) return BlockNameKind::Object;
    return BlockNameKind::None;
}

const char* BlockNameWord(BlockNameKind kind)
{
    switch (kind)
    {
    case BlockNameKind::Scene: return "scene";
    case BlockNameKind::Sound: return "sound";
    case BlockNameKind::Object: return "object";
    case BlockNameKind::Animation: return "animation";
    case BlockNameKind::None: break;
    }
    return "name";
}

std::optional<BlockNameProblem> CheckBlockName(BlockNameKind kind, std::string_view written,
                                              const std::vector<BlockName>& known)
{
    // A project that has none of a kind, or is not open, says nothing about a name of it.
    if (kind == BlockNameKind::None || written.empty() || known.empty()) return std::nullopt;
    for (const auto& entry : known)
        if (entry.name == written) return std::nullopt;
    if (kind == BlockNameKind::Scene)
    {
        // A game takes a scene's name loosely when only one scene fits it.
        const auto wanted = Loose(written);
        const auto fits = std::count_if(known.begin(), known.end(), [&](const BlockName& entry)
        { return entry.label == written || Loose(entry.name) == wanted || Loose(entry.label) == wanted; });
        if (!wanted.empty() && fits == 1) return std::nullopt;
    }
    auto closest = Closest(kind, written, known);
    if (kind == BlockNameKind::Object && closest.empty()) return std::nullopt;
    return BlockNameProblem{std::move(closest)};
}

std::vector<BlockName> ProjectBlockNames(const EditorDocumentWorkspace& workspace, BlockNameKind kind,
                                         const std::string& selectedObject, const std::filesystem::path& sagaSounds)
{
    std::vector<BlockName> names;
    switch (kind)
    {
    case BlockNameKind::None: break;
    case BlockNameKind::Scene:
        for (const auto& scene : workspace.Scenes())
        {
            // The file's name is what the editor shows; a game knows both.
            auto name = SagaEngine::Core::PathToUtf8(scene->Snapshot().canonicalSourcePath.stem());
            auto id = scene->SceneId();
            if (name.empty()) name = id;
            names.push_back({.name = name, .label = id == name ? std::string{} : std::move(id)});
        }
        break;
    case BlockNameKind::Sound:
    {
        if (!workspace.Project()) break;
        std::set<std::string> seen;
        for (auto& name : ProjectSoundNames(workspace.Project()->rootPath))
            if (seen.insert(name).second) names.push_back({.name = std::move(name)});
        for (auto& name : SoundNamesOfBank(sagaSounds / kSagaSoundBankFile))
            if (seen.insert(name).second) names.push_back({.name = std::move(name), .note = "Saga"});
        break;
    }
    case BlockNameKind::Object: names = Objects(workspace); break;
    case BlockNameKind::Animation: names = Animations(workspace, selectedObject); break;
    }
    return names;
}

} // namespace SagaEditor
