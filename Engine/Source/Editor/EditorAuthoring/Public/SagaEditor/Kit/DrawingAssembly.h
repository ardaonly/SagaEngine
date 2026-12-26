// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"

#include <map>

namespace SagaEditor
{
struct AssemblyPart
{
    std::string name, modelId, entityId;
    SceneTransformReadModel transform;
};

/// A draft uses local coordinates and references the original project models.
/// Existing groups keep their child identities, scripts and hierarchy.
struct DrawingAssembly
{
    static constexpr std::size_t MaxParts = 32;
    std::uint64_t generation = 0;
    std::string sceneId, rootId, name;
    std::vector<AssemblyPart> parts;
    std::map<std::string, std::string> sources;
};

/// An empty root starts a new group. Only flat groups of Canvas parts reopen.
[[nodiscard]] std::optional<DrawingAssembly> OpenDrawingAssembly(
    const EditorDocumentWorkspace& workspace, const std::string& rootId = {});

[[nodiscard]] KitPlacement ApplyDrawingAssembly(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
    const DrawingAssembly& draft, std::optional<KitPlacementAt> at = {});
} // namespace SagaEditor
