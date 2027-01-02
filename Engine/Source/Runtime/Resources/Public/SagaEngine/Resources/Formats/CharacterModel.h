// SPDX-License-Identifier: MPL-2.0
/// @file CharacterModel.h
/// @brief An animated character as a project keeps it: its surfaces, the
///        joints that bend them and the animations of those joints.

#pragma once

#include "SagaEngine/Render/Assets/SkinnedModel.h"
#include "SagaEngine/Resources/Formats/StaticModel.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEngine::Resources
{
/// The joints one vertex follows. Weights add up to one; the first is never zero.
struct SkinInfluence
{
    std::array<std::uint8_t, 4> joints{};
    std::array<float, 4> weights{};
};

struct CharacterSurface
{
    StaticSurface surface;
    std::vector<SkinInfluence> influences; ///< One for each vertex of the surface.
};

/// Joints and clips shared by every surface of one character.
struct CharacterRig
{
    Animation::Skeleton skeleton;
    std::vector<Animation::AnimationClip> clips;
};

struct CharacterModel
{
    static constexpr std::size_t kMaxClips = 256;
    static constexpr std::size_t kMaxKeys = 524288;

    CharacterRig rig;
    std::vector<CharacterSurface> surfaces;
};

/// Read the animated character of a GLB's active scene. Every surface stands in
/// the scene's own space, so drawing it without the joints shows the character
/// at its right size. Meshes that only hang on a joint, such as a helmet, follow
/// that joint. Clips start at zero, and each says whether it reads as a loop.
/// Without a skin or an animation there is no character: the result and
/// `problem` are both empty. Otherwise an empty result explains itself in
/// `problem`. With no omissions report, reject lossy imports.
[[nodiscard]] std::optional<CharacterModel>
ImportGltfCharacterModel(const std::vector<std::uint8_t>& glb, std::string& problem,
                         std::vector<std::string>* omissions = nullptr);

/// The joints and clips as canonical JSON: names and whole numbers, with the
/// transforms and keys as packed little-endian floats in base64. A project
/// model and a packaged rig hold the same text.
[[nodiscard]] std::string EncodeCharacterRig(const CharacterRig& rig);

/// Empty when the text is not a whole, usable rig.
[[nodiscard]] std::optional<CharacterRig> DecodeCharacterRig(std::string_view json);

/// A surface's influences as two base64 buffers: four joint bytes and four
/// float weights for each vertex.
struct EncodedSkin
{
    std::string jointsU8;
    std::string weightsF32;
};
[[nodiscard]] EncodedSkin EncodeSkin(const std::vector<SkinInfluence>& influences);

/// Empty when the buffers do not hold `vertexCount` usable influences.
[[nodiscard]] std::vector<SkinInfluence> DecodeSkin(std::string_view jointsU8, std::string_view weightsF32,
                                                    std::size_t vertexCount);
} // namespace SagaEngine::Resources
