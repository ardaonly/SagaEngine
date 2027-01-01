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

/// The UI package's screen (com.saga.ui): the styled words, the countdown,
/// the menu, the talk box, one document per bar and one per button. The
/// Screen object writes what the blocks asked for under these keys.
inline constexpr const char* kUiDocumentId = "saga.ui";
inline constexpr const char* kUiMenuDocumentId = "saga.ui.menu";
inline constexpr const char* kUiTalkDocumentId = "saga.ui.talk";
inline constexpr const char* kUiBarDocumentPrefix = "saga.ui.bar-";
inline constexpr const char* kUiButtonDocumentPrefix = "saga.ui.button-";
/// The screen state that shows the UI package's screen: "shown".
inline constexpr const char* kUiShownKey = "saga.ui";
/// How many bars and buttons the screen has room for.
inline constexpr int kUiBars = 3;
inline constexpr int kUiButtons = 4;

/// What the UI package's screen shows for one project.
struct UiScreenRequest
{
    std::string behaviorId;           ///< The Screen object's behavior.
    std::string entityId;             ///< The Screen object.
    std::vector<std::string> buttons; ///< Controls a behavior shows a button for, such as "Jump".
};

/// Puts the UI package's screen in the project's screen file, making the
/// file, and naming it in the project, when the project has none, and a
/// button for each control in `request.buttons` that has none yet. What an
/// older screen of the package bound that this one lacks goes. `buttonSlots`
/// gets the control of each button place in order, for Ui.ShowHere. Empty on
/// success, otherwise what is still missing, such as a button with no room.
[[nodiscard]] std::string ShowUiScreen(const std::filesystem::path& projectRoot, const UiScreenRequest& request,
                                       std::vector<std::string>* buttonSlots = nullptr);

} // namespace SagaEditor
