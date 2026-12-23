// SPDX-License-Identifier: MPL-2.0

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace SagaEditor
{

/// What "Add Behavior" makes from the name a creator types: the C# class
/// name, its file, the behavior id the script tools give that class, and
/// the scene attachment that runs it.
struct NewBehaviorPlan
{
    std::string className;      ///< "DoorOpener".
    std::string fileName;       ///< "DoorOpener.cs".
    std::string behaviorModuleId; ///< "behavior://project/door-opener".
    std::string attachmentId;   ///< "attachment://<entity>/door-opener".
};

/// Turns typed text into a C# class name: "kapı açıcı" becomes "KapiAcici"
/// and "door opener" becomes "DoorOpener". Empty when no letter or digit is
/// left. A name that starts with a digit gets "Behavior" in front.
[[nodiscard]] std::string BehaviorClassNameFromText(std::string_view typed);

/// The behavior id the script tools derive from a class name with no
/// [SagaBehaviorModule] attribute. Same rule as
/// Tools/SagaScript/src/BehaviorIdentity.cs, for the ASCII class names
/// BehaviorClassNameFromText makes: "Game.DoorOpener" becomes
/// "behavior://project/game.door-opener". Empty for a name with no letter.
[[nodiscard]] std::string BehaviorIdFromClassName(std::string_view fullTypeName);

/// The behavior ids of the classes in a C# file that derive from
/// SagaBehavior, with their namespace, as the script tools derive them
/// when no [SagaBehaviorModule] attribute is given. Comments are skipped.
[[nodiscard]] std::vector<std::string> BehaviorIdsDeclaredIn(std::string_view source);

/// Every behavior id a C# file answers to: those its [SagaBehaviorModule]
/// attributes name, those its SagaBehavior classes get without one, and the
/// one New Behavior gives a file of its name. A BehaviorAttachment runs the
/// file when its behaviorModuleId is one of them. No id is listed twice.
[[nodiscard]] std::vector<std::string> BehaviorIdsOfScript(std::string_view source, std::string_view fileStem);

/// Empty className when the typed text has no usable name.
[[nodiscard]] NewBehaviorPlan PlanNewBehavior(std::string_view typed, std::string_view entityId);

/// The C# a new behavior starts with: readable high-level C#, no attribute.
[[nodiscard]] std::string NewBehaviorSource(std::string_view className);

/// The BehaviorAttachment component JSON that runs the behavior on an
/// entity. Capabilities follow the code, so none are listed here.
[[nodiscard]] std::string NewBehaviorAttachmentJson(const NewBehaviorPlan& plan);

} // namespace SagaEditor
