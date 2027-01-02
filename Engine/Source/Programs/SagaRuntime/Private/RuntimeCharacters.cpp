// SPDX-License-Identifier: MPL-2.0

#include "RuntimeCharacters.h"

#include "RuntimeCharacterAnimator.h"
#include "RuntimeLaunchSession.h"
#include "RuntimeScriptSession.h"

#include <SagaEngine/Render/Assets/CookedRenderAssetLoader.h>
#include <SagaEngine/Render/Scene/RenderView.h>
#include <SagaRuntime/Play/ContentPack.hpp>

#include <algorithm>
#include <exception>
#include <system_error>
#include <utility>

namespace SagaRuntimeApp
{
bool RuntimeCharacters::Load(const RuntimeWorld& world,
    const std::map<std::string, std::filesystem::path>& artifacts, const SagaRuntime::Play::ContentPack* pack)
{
    for (const auto& entity : world.Definitions())
    {
        if (!entity.characterAnimation) continue;
        const auto& rig = entity.characterAnimation->rig;
        if (const auto known = rigs_.find(rig.logicalId); known != rigs_.end())
        {
            if (known->second.hash != rig.hash) return false;
            continue;
        }
        const auto found = artifacts.find(rig.logicalId);
        if (found == artifacts.end()) return false;
        std::string bytes;
        try
        {
            std::error_code error;
            bytes = pack ? pack->Read(found->second, error) : RuntimeLaunchSession::ReadFile(found->second);
            if (error) return false;
        }
        catch (const std::exception&) { return false; }
        auto loaded = SagaEngine::Render::LoadCookedRigArtifact(found->second, bytes);
        if (!loaded.Succeeded() || loaded.artifactId != rig.logicalId || loaded.contentHash != rig.hash) return false;
        rigs_.emplace(rig.logicalId, Loaded{rig.hash, std::move(loaded.rig)});
    }
    return true;
}

void RuntimeCharacters::Note(const std::string& meshId, const SagaEngine::Render::MeshAsset& mesh)
{
    std::size_t joints = 0;
    for (const auto& vertex : mesh.lods[0].vertices)
        for (std::size_t lane = 0; lane < 4; ++lane)
            if (vertex.boneWeights[lane] > 0.0f)
                joints = std::max(joints, static_cast<std::size_t>(vertex.boneIndices[lane]) + 1);
    if (joints) joints_.insert_or_assign(meshId, joints);
}

void RuntimeCharacters::Advance(RuntimeWorld& world,
    const std::span<const SagaEngine::ECS::HierarchyState> states, const double seconds) const
{
    if (rigs_.empty()) return;
    const auto& entities = world.Definitions();
    for (std::size_t index = 0; index < entities.size() && index < states.size(); ++index)
    {
        if (!states[index].visible) continue;
        auto* state = world.CharacterAnimator(index);
        if (!state) continue;
        const auto& animation = *entities[index].characterAnimation;
        if (const auto rig = rigs_.find(animation.rig.logicalId); rig != rigs_.end())
            SagaRuntime::Play::AdvanceCharacter(animation, rig->second.rig, *state, seconds);
    }
}

void RuntimeCharacters::Bend(RuntimeWorld& world, std::size_t index, const std::string& meshId,
    SagaEngine::Render::Scene::DrawItem& item) const
{
    const auto mesh = joints_.find(meshId);
    if (mesh == joints_.end()) return;
    for (std::size_t depth = 0; depth < world.EntityCount(); ++depth)
    {
        if (const auto* state = world.CharacterAnimator(index))
        {
            const auto& bones = state->pose.skinMatrices;
            if (bones.size() < mesh->second) return;
            static_assert(sizeof(bones.front()) == 16 * sizeof(float));
            item.boneMatrices = bones.front().data;
            item.boneCount = static_cast<std::uint8_t>(bones.size());
            return;
        }
        const auto parent = world.Script().Parent(RuntimeWorld::HandleAt(index));
        const auto at = parent.IsValid() ? world.IndexOf(parent) : std::nullopt;
        if (!at) return;
        index = *at;
    }
}
} // namespace SagaRuntimeApp
