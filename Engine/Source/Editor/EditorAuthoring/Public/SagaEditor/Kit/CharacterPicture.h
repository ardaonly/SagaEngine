// SPDX-License-Identifier: MPL-2.0
/// @file CharacterPicture.h
/// @brief Pictures of a project's character in the middle of an animation.

#pragma once

#include "SagaEditor/Kit/PartPicture.h"
#include "SagaEngine/Resources/Formats/CharacterModel.h"

#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEditor
{

/// One moment of an animation: step `step` of the `steps` it is shown in.
struct CharacterPose
{
    std::string rigAssetId;          ///< "glb.….rig", as the scene names it.
    std::string clip;
    int step = 0;
    int steps = 1;
    std::vector<std::string> models; ///< The model ids of the character's surfaces.
    bool operator==(const CharacterPose&) const = default;
};

/// A pose as the text that stands for one picture of a name's animation, and
/// back. Empty for the id of an ordinary picture.
[[nodiscard]] std::string CharacterFrame(const CharacterPose& pose);
[[nodiscard]] std::optional<CharacterPose> ParseCharacterFrame(std::string_view frame);

/// The joints and animations the project keeps under a rig's id. Empty when
/// the model is gone or is no character.
[[nodiscard]] std::optional<SagaEngine::Resources::CharacterRig>
ReadProjectRig(const std::filesystem::path& projectRoot, const std::string& rigAssetId);

/// Draws characters of one project, reading each of them once.
class CharacterPictures
{
public:
    /// `meshes` must outlive this.
    CharacterPictures(std::filesystem::path projectRoot, PictureMeshes& meshes);
    ~CharacterPictures();

    /// Every step of a clip is framed the same, so the character does not jump.
    [[nodiscard]] std::optional<SagaModelImage> Render(const CharacterPose& pose, int size);

private:
    struct Surface;
    const SagaEngine::Resources::CharacterRig* Rig(const std::string& rigAssetId);
    Surface* Find(const std::string& modelId, std::size_t jointCount);

    std::filesystem::path root_;
    PictureMeshes& meshes_;
    std::map<std::string, std::optional<SagaEngine::Resources::CharacterRig>> rigs_;
    std::map<std::string, std::unique_ptr<Surface>> surfaces_;
    /// The corners of the room the last clip takes, for its next pictures.
    std::optional<CharacterPose> measured_;
    std::array<std::array<float, 3>, 2> room_{};
};

} // namespace SagaEditor
