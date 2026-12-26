// SPDX-License-Identifier: MPL-2.0
/// @file KitLibrary.h
/// @brief The Library's larger set of ready-made parts, and whole small
///        games to start from.

#pragma once

#include "SagaEditor/Kit/KitItems.h"

#include <vector>

namespace SagaEditor
{

/// Ready-made parts beyond the Add menu's game pieces: more players,
/// pickups, doors and switches, dangers, moving platforms, goals, game
/// rules, lights and solid shapes. Each runs its own C#, which the project
/// gets when the part is added, and they work together through shared
/// values ("coins", "keys", "lives"...). Keys start with "saga/".
[[nodiscard]] const std::vector<KitItem>& KitLibraryParts();

/// Whole small games: an obstacle course, a coin collector, a survival
/// arena, a race track, a side-scrolling level and a first person maze.
/// Each is one object holding all of its parts, so it moves, deletes and
/// undoes as one. Keys start with "saga/template-".
[[nodiscard]] const std::vector<KitItem>& KitTemplates();

} // namespace SagaEditor
