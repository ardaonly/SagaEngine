// SPDX-License-Identifier: MPL-2.0
/// @file BlockNames.h
/// @brief The names a block's box can hold: which boxes name a scene, a
///        sound, an object or an animation, what the project has of each,
///        and whether a written name is one of them.

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEditor
{

class EditorDocumentWorkspace;
struct BehaviorBlockSlot;

/// What the text in a box names. None is text of any kind, such as a message.
enum class BlockNameKind : std::uint8_t { None, Scene, Sound, Object, Animation };

/// One name a box can hold.
struct BlockName
{
    std::string name;  ///< What the box and the C# say: "front-door".
    std::string label; ///< What the creator calls it, when that differs: "Front Door".
    std::string note;  ///< Where it is from, such as the object that has an animation.
    /// Offered in the list. A name that is only elsewhere, such as an object
    /// of another scene, is known but not offered.
    bool offered = true;
    std::vector<std::string> frames; ///< An animation's pictures, in order.
    double framesPerSecond = 0.0;
};

/// What the box of a block names, read from its block and its own name: a
/// text called sound, music, scene, target, character, ghost or clip.
/// Package blocks follow it too, as their parameters name their boxes.
[[nodiscard]] BlockNameKind BlockNameKindOf(std::string_view templateId, const BehaviorBlockSlot& slot);

/// What the text inside a value block names, such as the object in
/// "distance to Player".
[[nodiscard]] BlockNameKind ValueNameKindOf(std::string_view valueBlock);

/// "scene", "sound", "object" or "animation".
[[nodiscard]] const char* BlockNameWord(BlockNameKind kind);

/// A written name the project does not have, and the one it most likely is.
struct BlockNameProblem
{
    std::string suggestion; ///< Empty when nothing is close.
    bool operator==(const BlockNameProblem&) const = default;
};

/// Nothing when `written` is one of the names, or is empty. A scene is also
/// found the way a game finds it, without its spaces, signs and capitals.
/// An object can be made while the game runs, so its name is only wrong when
/// one in the project is written almost the same. Nothing is wrong either
/// while the project has no name of that kind.
[[nodiscard]] std::optional<BlockNameProblem> CheckBlockName(BlockNameKind kind, std::string_view written,
                                                            const std::vector<BlockName>& known);

/// The open project's names of a kind, in the order they are offered: the
/// open scene's objects, and the selected object's animations when it has
/// any. `sagaSounds` is the folder of Saga's own sounds, which a project can
/// play before it has them.
[[nodiscard]] std::vector<BlockName> ProjectBlockNames(const EditorDocumentWorkspace& workspace, BlockNameKind kind,
                                                       const std::string& selectedObject,
                                                       const std::filesystem::path& sagaSounds);

} // namespace SagaEditor
