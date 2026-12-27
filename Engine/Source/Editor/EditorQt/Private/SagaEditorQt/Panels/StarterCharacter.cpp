// SPDX-License-Identifier: MPL-2.0
/// @file StarterCharacter.cpp
/// @brief Sagox in a new project's first scene, with Qt reading its pictures.

#include "SagaEditorQt/StarterCharacter.h"

#include "ModelPng.h"

#include "SagaEditor/Kit/SagaAssets.h"
#include "SagaEditorQt/EditorStyle.h"

namespace SagaEditor
{

std::string AddStarterCharacterToNewProject(EditorDocumentWorkspace& workspace)
{
    const auto folder = EditorSagaAssetsFolder();
    if (folder.empty()) return "Saga Assets were not found next to the editor.";
    std::string problem;
    const auto catalog = LoadSagaAssetCatalog(folder, &problem);
    if (!catalog) return problem.empty() ? "Saga Assets could not be read." : problem;
    return AddStarterCharacter(workspace, *catalog, DecodeModelPng);
}

} // namespace SagaEditor
