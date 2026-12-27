// SPDX-License-Identifier: MPL-2.0
/// @file StarterCharacter.h
/// @brief Sagox in a new project's first scene.

#pragma once

#include <string>

namespace SagaEditor
{

class EditorDocumentWorkspace;

/// Puts Sagox, from the Saga Assets that come with the editor, in the open
/// scene of a project that was just made, and saves it: the 3D model in a
/// 3D scene, the 2D picture in a 2D scene. Empty when done, otherwise why
/// not; the project then stays as it was made and still opens.
[[nodiscard]] std::string AddStarterCharacterToNewProject(EditorDocumentWorkspace& workspace);

} // namespace SagaEditor
