// SPDX-License-Identifier: MPL-2.0
/// @file GameplayPieces.h
/// @brief Ready-made game pieces: an object together with the behavior
///        that makes it do something as soon as Play starts.

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEditor
{

/// One ready-made game piece, such as a coin to collect or a door that
/// opens. Adding it makes the object and, unless the project already has
/// it, a C# file in the project's script folder that the object runs.
struct GameplayPiece
{
    std::string id;             ///< Stable id, such as "coin".
    std::string displayName;    ///< Menu text and the new object's name.
    std::string description;    ///< What it does in Play, in one sentence.
    std::string componentsJson; ///< JSON array: Transform, a shape and the behavior.
    std::string scriptFileName; ///< "CollectibleCoin.cs".
    std::string scriptSource;   ///< What that file starts with; plain C# the creator can change.
    bool steeredWithMove = false; ///< Reads the project's "Move" action.
};

/// The pieces the Add menu offers, in menu order.
[[nodiscard]] const std::vector<GameplayPiece>& BuiltinGameplayPieces();

/// The piece with `id`, or nullptr.
[[nodiscard]] const GameplayPiece* FindGameplayPiece(std::string_view id);

/// The input map text with a "Move" action added: W A S D, the arrow keys
/// and a gamepad's left stick. Nothing when the map already has a "Move"
/// action or the text is not an input map.
[[nodiscard]] std::optional<std::string> InputMapWithMoveAction(std::string_view inputMapJson);

/// The input map text with the actions in `actionIds` it lacks: "Move"
/// (as above), "Jump" (Space, a gamepad's bottom button), "Look" (the
/// mouse), "Use" (E) and "Restart" (R). Other ids are skipped. `added`
/// gets the ids that were added. Nothing when none was added.
/// `problems` gets, in plain words, each wanted control that still won't
/// work: one the map has as another kind (a "Move" that is a button), or
/// one whose keys all belong to other controls.
[[nodiscard]] std::optional<std::string> InputMapWithActions(std::string_view inputMapJson,
                                                             const std::vector<std::string>& actionIds,
                                                             std::vector<std::string>* added = nullptr,
                                                             std::vector<std::string>* problems = nullptr);

/// The kind a Kit part reads a built-in control as: "Axis2D" for Move and
/// Look, "Button" for the others.
[[nodiscard]] std::string ExpectedControlKind(std::string_view actionId);

/// The sentence for a control the map has as another kind than the part
/// reads it, saying what happens in Play and how to fix it.
[[nodiscard]] std::string ControlKindProblem(std::string_view actionId, std::string_view mapKind,
                                             std::string_view partKind);

/// The keys that play the game, for the status bar while it runs: the keys
/// of the Move action ("W", "A", "S", "D") and what they do ("or arrow keys
/// to move"). Without a Move action, the first action that has keys.
struct PlayControlsHint
{
    std::vector<std::string> keys;
    std::string words;
};
[[nodiscard]] PlayControlsHint PlayControlsFromInputMap(std::string_view inputMapJson);

} // namespace SagaEditor
