// SPDX-License-Identifier: MPL-2.0

#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace SagaEditor
{

/// A value a creator watches while playing, on the engine's values panel:
/// what a behavior writes to its object's screen state under `stateKey`.
struct WatchedValue
{
    std::string behaviorId; ///< "behavior://project/door".
    std::string entityId;   ///< The object that runs it.
    std::string stateKey;   ///< "speed": the key of Screen.Number("speed", …).
    std::string label;      ///< Shown before the value: "speed".
    std::string valueType = "Double"; ///< "Int32" for a whole number written as one.
    /// The panel's element it shows in, such as kValuesPanelSaying; empty: the next free line.
    /// A value with its own element shows alone, without its label.
    std::string elementId;
};

/// What shows the values panel: a text the Game object writes when the game
/// starts, so the panel shows only while a game runs.
struct ValuesPanelSwitch
{
    std::string behaviorId; ///< The Game object's rules.
    std::string entityId;   ///< The Game object.
};

/// The screen state the Game object writes to show the values panel, and the text it writes.
inline constexpr const char* kValuesPanelKey = "saga.values";
inline constexpr const char* kValuesPanelShown = "shown";
/// How many values the panel has lines for.
inline constexpr int kValuesPanelLines = 8;
/// The panel's element in the middle of the screen, for what the game says.
inline constexpr const char* kValuesPanelSaying = "saga-say";

/// Puts the value on a line of the values panel in the project's screen
/// file, making the file, and naming it in the project, when the project
/// has none. A value already shown keeps its line. Empty on success,
/// otherwise why not; nothing is written then.
[[nodiscard]] std::string WatchValue(const std::filesystem::path& projectRoot, const WatchedValue& value,
                                     const ValuesPanelSwitch& panel);

/// Takes the value off the panel. Empty on success, otherwise why not.
[[nodiscard]] std::string UnwatchValue(const std::filesystem::path& projectRoot, const WatchedValue& value);

/// The state keys the panel shows for one object's behavior.
[[nodiscard]] std::vector<std::string> WatchedKeys(const std::filesystem::path& projectRoot,
                                                   const std::string& behaviorId, const std::string& entityId);

} // namespace SagaEditor
