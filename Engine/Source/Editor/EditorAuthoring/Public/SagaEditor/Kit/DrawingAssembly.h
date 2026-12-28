// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"

#include <array>
#include <map>
#include <memory>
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

/// One rigid turn and proportional resize about the same pivot for all parts.
/// Apply to the press snapshot. A failed edit leaves every part unchanged.
struct AssemblyMotion
{
    std::array<double, 3> delta{};
    std::array<double, 4> rotation{0, 0, 0, 1};
    double factor = 1;

    [[nodiscard]] bool Apply(std::vector<AssemblyPart>& parts, const std::set<int>& rows,
                             const std::array<double, 3>& pivot);
};

struct PictureMesh;
struct AssemblyContact
{
    std::size_t support;
    double distance;
};

/// Move the selected parts together along assembly -Y until first contact.
[[nodiscard]] std::optional<AssemblyContact> DropAssemblySelection(
    std::vector<AssemblyPart>& parts, const std::set<int>& rows,
    const std::map<std::string, std::shared_ptr<PictureMesh>>& meshes);

/// A layer must be an XY profile with zero thickness.
[[nodiscard]] bool IsFlatDrawing(const std::string& id, const std::string& bytes);
[[nodiscard]] std::optional<DrawingAssembly> OpenDrawingLayers(
    const EditorDocumentWorkspace& workspace, const std::string& rootId = {});

/// An empty root starts a new 3D group. Only direct Canvas children reopen.
[[nodiscard]] std::optional<DrawingAssembly> OpenDrawingAssembly(
    const EditorDocumentWorkspace& workspace, const std::string& rootId = {});

/// Save the local 3D layout without modifying a scene or registering unused drafts.
[[nodiscard]] std::string SaveDrawingModel(const DrawingAssembly& draft, const std::filesystem::path& backpack,
                                           std::string* saved);

[[nodiscard]] KitPlacement ApplyDrawingAssembly(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
    const DrawingAssembly& draft, std::optional<KitPlacementAt> at = {});
} // namespace SagaEditor
