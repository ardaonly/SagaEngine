// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"

#include <map>
#include <set>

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

    // A layer stack stores frontmost first. The scene owns the group and each
    // drawing stays an ordinary, reusable model. Only used drafts are published.
    bool layers = false;
    std::set<std::string> pendingDrawings;

    void SpaceNewLayers();
    [[nodiscard]] bool MoveLayer(std::size_t from, std::size_t to);
};

/// A layer must be an XY profile with zero thickness.
[[nodiscard]] bool IsFlatDrawing(const std::string& id, const std::string& bytes);
[[nodiscard]] std::optional<DrawingAssembly> OpenDrawingLayers(
    const EditorDocumentWorkspace& workspace, const std::string& rootId = {});

/// An empty root starts a new 3D group. Only direct Canvas children reopen.
[[nodiscard]] std::optional<DrawingAssembly> OpenDrawingAssembly(
    const EditorDocumentWorkspace& workspace, const std::string& rootId = {});

[[nodiscard]] KitPlacement ApplyDrawingAssembly(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
    const DrawingAssembly& draft, std::optional<KitPlacementAt> at = {});
} // namespace SagaEditor
