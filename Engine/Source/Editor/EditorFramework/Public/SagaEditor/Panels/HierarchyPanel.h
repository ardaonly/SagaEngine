// SPDX-License-Identifier: MPL-2.0
/// @file HierarchyPanel.h
/// @brief Scene entity hierarchy panel — tree view of all world entities.
///
/// Qt-free header. All widget internals live in the Impl (HierarchyPanel.cpp).

#pragma once

#include "SagaEditor/Panels/IPanel.h"
#include "SagaEditor/Play/LocalSession.h"
#include "SagaEditor/Play/NetworkCost.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace SagaEditor
{

class SelectionManager;
class EditorDocumentWorkspace;
class UndoRedoStack;
enum class SceneDimension;

/// Where the panel reads, while a server Play runs, what each object sends.
using HierarchyNetworkCostSource = LocalPlaySession;

// ─── Hierarchy Panel ──────────────────────────────────────────────────────────

/// Displays the ECS entity tree for the open scene or world zone.
/// Clicking an entity updates SelectionManager; the Inspector reacts via callback.
class HierarchyPanel : public IPanel
{
public:
    HierarchyPanel();
    ~HierarchyPanel() override;

    // ─── IPanel ───────────────────────────────────────────────────────────────
    [[nodiscard]] PanelId     GetPanelId()       const override;
    [[nodiscard]] std::string GetTitle()         const override;
    [[nodiscard]] QWidget*    Widget()           const noexcept override;

    void OnInit()     override;
    void OnShutdown() override;

    // ─── Bindings ─────────────────────────────────────────────────────────────
    void SetSelectionManager(SelectionManager* mgr);
    void SetDocumentWorkspace(EditorDocumentWorkspace* workspace);
    /// Create, delete, duplicate and re-parent go through this journal, so
    /// each is one undoable step. Without it the tree is read-only.
    void SetUndoRedoStack(UndoRedoStack* journal) noexcept;
    /// "+ Scene" above the objects asks this to add a 2D or 3D scene. The
    /// scene picker beside it shows another scene of the project.
    void SetNewSceneAction(std::function<void(SceneDimension)> action);
    /// "Set as Start Scene" in the same menu asks this, with the open scene's id.
    void SetStartSceneAction(std::function<void(const std::string&)> action);

    // ─── Presentation ─────────────────────────────────────────────────────────
    /// Cards show every object as a big icon with its name, in rows that
    /// fit a short strip under the scene. Off shows the tree.
    void SetCardView(bool cards);
    [[nodiscard]] bool CardView() const noexcept;
    /// The objects as one row of Kit-style cards for the strip under the
    /// scene, with Duplicate and Delete beside them and no scene picker or
    /// search above them: the strip's own header holds the search. Off
    /// returns to the panel's own rows.
    void SetStripView(bool strip);
    [[nodiscard]] bool StripView() const noexcept;
    /// Groups the tree's top objects under the places they live in: WORLD,
    /// SERVER STORAGE and PLAYER TEMPLATE. A scene older than places shows
    /// WORLD alone. Objects inside others stay inside their parents, and one
    /// dropped on a place's heading moves there. Off lists them as one tree.
    void SetKindGroups(bool groups);
    [[nodiscard]] bool KindGroups() const noexcept;
    /// Shows only the objects whose name holds the text, as the panel's
    /// own search box does.
    void SetSearchText(const std::string& text);

    // ─── Network cost ─────────────────────────────────────────────────────────
    /// Once a second during Play the panel reads what each object really
    /// sent and shows it beside the object, with a warning where it is
    /// expensive and, under the tree, the list behind it.
    void SetNetworkCostSource(std::function<HierarchyNetworkCostSource()> source);
    /// Off hides it, Expensive shows only warnings, Always every sender.
    void SetNetworkCostVisibility(NetworkCostVisibility visibility);
    /// Shows a measurement now; playing says whether it is from a running game.
    void ShowNetworkCost(const NetworkCostView& view, bool playing);
    /// The object whose row or card is under a point of the screen, such as
    /// where blocks were let go; nothing when no object is there.
    [[nodiscard]] std::optional<std::string> ObjectAt(int globalX, int globalY) const;

private:
    struct Impl;                    ///< Qt widgets live here — header stays clean.
    std::unique_ptr<Impl> m_impl;
};

} // namespace SagaEditor
