// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace SagaEditor
{
class EditorDocumentWorkspace;
class UndoRedoStack;

/// A snapshot taken before opening the drawing window. A group has no
/// appearance of its own, so its drawable descendants are separate targets.
struct DrawingTarget
{
    std::uint64_t generation;
    std::string sceneId, entityId, name;
    std::string mesh, material;
    /// Empty for a primitive or a renderer using an unrelated material.
    std::string modelId;
};

[[nodiscard]] std::vector<DrawingTarget> DrawingTargets(
    const EditorDocumentWorkspace& workspace, const std::string& selection);

/// A nonempty draft creates a local model. An empty draft assigns an existing
/// project drawing. Undo removes only an unused copy created by this action.
[[nodiscard]] std::string ApplyDrawingAppearance(
    EditorDocumentWorkspace& workspace, UndoRedoStack& journal, const DrawingTarget& target,
    const std::string& modelId, const std::string& draft, const std::string& expectedSource,
    std::function<void(const std::string&)> onReplay = {});
} // namespace SagaEditor
