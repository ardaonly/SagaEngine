// SPDX-License-Identifier: MPL-2.0
/// @file KitUses.h
/// @brief Where the Kit's parts and models are used in a project, keeping
///        copies of a My Kit part up to date, and taking out what nothing uses.

#pragma once

#include "SagaEditor/Kit/KitItems.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace SagaEditor
{
class EditorDocumentWorkspace;
class UndoRedoStack;
struct SagaAssetCatalog;

/// One Kit part or Saga Assets model and its copies in the open scene.
struct KitUse
{
    std::string key;                    ///< "saga/coin", "mine/Heroes/Player", "asset/saga.pearl".
    std::string title;
    std::vector<std::string> entityIds; ///< The top object of each copy.
    int placedVersion = 0;  ///< The oldest version among the copies (My Kit parts).
    int newestVersion = 0;  ///< The version My Kit has now (My Kit parts).
    [[nodiscard]] bool OutOfDate() const noexcept { return newestVersion > placedVersion && placedVersion > 0; }
};

/// A model the Kit kept in the project, and how many objects wear it in
/// any of its scenes.
struct KitModelUse
{
    std::string id;
    std::size_t objects = 0;
    std::string instanceName; ///< First named instance, for models without a catalog title.
};

struct KitProjectUses
{
    std::vector<KitUse> parts;       ///< In the open scene, most copies first.
    std::vector<KitModelUse> models; ///< Kept in the project, unused ones last.
};

/// The file that remembers which objects are copies of which My Kit part.
[[nodiscard]] std::filesystem::path KitUsesFile(const std::filesystem::path& projectRoot);

/// Remembers that `entityId` in `sceneId` is a copy of `part`, at its
/// version, so the copy can be updated when the part is.
void RecordKitUse(const std::filesystem::path& projectRoot, const std::string& sceneId,
                  const std::string& entityId, const KitItem& part);

/// What the open scene uses of `parts` (the Library's and My Kit's) and of
/// `catalog`'s models, and the models the project keeps. A Saga part is
/// known by the behavior it runs; a My Kit part by what RecordKitUse
/// remembered; a model by the mesh its objects show.
[[nodiscard]] KitProjectUses FindKitUses(const EditorDocumentWorkspace& workspace, const std::vector<KitItem>& parts,
                                         const SagaAssetCatalog* catalog);

/// Puts `with` in place of each copy in `entityIds`, where each stood and
/// under the same parent, as one step to undo. A My Kit part is remembered
/// at its new version.
[[nodiscard]] KitPlacement ReplaceKitCopies(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                            const std::vector<std::string>& entityIds, const KitItem& with);

} // namespace SagaEditor
