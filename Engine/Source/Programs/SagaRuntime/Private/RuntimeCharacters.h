// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeCharacters.h
/// @brief The animated characters of the drawn world: their joints and
///        animations, and the joints each of their models is drawn with.

#pragma once

#include <SagaEngine/ECS/WorldState.h>
#include <SagaEngine/Resources/Formats/CharacterModel.h>

#include <cstddef>
#include <filesystem>
#include <map>
#include <span>
#include <string>

namespace SagaEngine::Render { struct MeshAsset; }
namespace SagaEngine::Render::Scene { struct DrawItem; }
namespace SagaRuntime::Play { class ContentPack; }

namespace SagaRuntimeApp
{
class RuntimeWorld;

/// Shared by every view of a game: one of them moves the characters on, and
/// all of them draw the same pose.
class RuntimeCharacters
{
public:
    /// Reads the joints and animations the world's characters need. False when
    /// one of them is missing, damaged or not the one the scene was made with.
    [[nodiscard]] bool Load(const RuntimeWorld& world, const std::map<std::string, std::filesystem::path>& artifacts,
                            const SagaRuntime::Play::ContentPack* pack);
    /// Notes how many joints a mesh follows; a plain one follows none.
    void Note(const std::string& meshId, const SagaEngine::Render::MeshAsset& mesh);
    /// Moves every visible character on by `seconds`.
    void Advance(RuntimeWorld& world, std::span<const SagaEngine::ECS::HierarchyState> states, double seconds) const;
    /// Gives the draw of a mesh the joints of the character it belongs to: the
    /// object itself or the nearest one above it. The draw borrows them until
    /// the characters move on.
    void Bend(RuntimeWorld& world, std::size_t index, const std::string& meshId,
              SagaEngine::Render::Scene::DrawItem& item) const;

private:
    struct Loaded
    {
        std::string hash;
        SagaEngine::Resources::CharacterRig rig;
    };
    std::map<std::string, Loaded> rigs_;
    std::map<std::string, std::size_t> joints_; ///< By mesh; only the meshes that bend.
};
} // namespace SagaRuntimeApp
