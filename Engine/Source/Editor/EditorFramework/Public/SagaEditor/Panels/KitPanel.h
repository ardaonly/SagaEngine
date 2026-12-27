// SPDX-License-Identifier: MPL-2.0
/// @file KitPanel.h
/// @brief The Kit: everything Saga brings in one Library (parts with their
///        behavior, models, characters and pictures, by category, with
///        search, filters and favorites), the creator's own saved parts (My
///        Kit) and what they used lately (Recent), as cards.
///
/// Qt-free header. All widget internals live in the Impl (KitPanel.cpp).

#pragma once

#include "SagaEditor/Panels/IPanel.h"

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace SagaEditor
{

/// The mime type of a Kit card dragged into the scene; its data is the
/// card's key ("saga/coin", "asset/saga.pearl").
inline constexpr const char* kKitCardMime = "application/x-saga-kit-card";

class EditorDocumentWorkspace;
class SelectionManager;
class UndoRedoStack;

/// What the creator gives a part in My Kit: its name, the folder it is
/// filed in (empty: the top of My Kit) and what it does.
struct KitPartDetails
{
    std::string name;
    std::string folder;
    std::string description;
};

class KitPanel final : public IPanel
{
public:
    KitPanel();
    ~KitPanel() override;

    [[nodiscard]] PanelId GetPanelId() const override;
    [[nodiscard]] std::string GetTitle() const override;
    [[nodiscard]] QWidget* Widget() const noexcept override;

    void OnInit() override;
    void OnShutdown() override;

    /// Parts are added to this workspace's open scene, and assets copied
    /// into its project folder.
    void SetDocumentWorkspace(EditorDocumentWorkspace* workspace);
    /// The viewport's verified asset generation, or an empty path on build failure.
    void SetPictureContent(const std::filesystem::path& root);
    /// Each added part is one undoable step in this journal.
    void SetUndoRedoStack(UndoRedoStack* journal) noexcept;
    /// The selected object is what "Save to My Kit" saves; an added part
    /// becomes the selection.
    void SetSelectionManager(SelectionManager* selection);

    /// Runs an editor command by id; Packages opens the Packages panel.
    void SetCommandRunner(std::function<void(const std::string&)> run);
    /// Open Canvas for the selected world object without changing scene selection.
    void EditAppearance(const std::string& entityId);
    /// Refresh project cards and the package after an Inspector color edit.
    void RefreshCanvas();

    /// With a placer, one click on a part's card starts placing it by
    /// pointing in the scene: `begin` gets the part's name, how wide it
    /// stands, a `place` that adds it at a point with a turn (true when it
    /// was added) and an `ended` to call when placing ends. A double click
    /// still adds it straight away and calls `cancel` first. No placer
    /// (the default) keeps one click as a plain selection.
    using PlaceAtPoint = std::function<bool(const std::array<float, 3>& position, float turnDegrees)>;
    void SetPointPlacer(std::function<void(const std::string& name, float footprint, PlaceAtPoint place,
                                           std::function<void()> ended)> begin,
                        std::function<void()> cancel);
    /// In a 2D scene the Tiles tab shows the tiles to paint and Erase. One
    /// click on a card calls `paint` with the tile's id and name ("" and
    /// "Erase" for Erase); the scene then paints with it.
    void SetTilePainter(std::function<void(const std::string& tileId, const std::string& name)> paint);

    /// Gives the object (its scene id) what is being placed by pointing: a
    /// model's look, a part's behaviors, or a shape's look. True when the
    /// object took it. The scene calls it on Alt+click or an Alt drop.
    [[nodiscard]] bool GiveToObject(const std::string& sceneEntityId);
    /// Where a double-clicked part goes: the point under the middle of the
    /// scene view. Without one, a part goes where its own place says.
    void SetViewCentre(std::function<std::optional<std::array<float, 3>>()> centre);

    /// Opens the quick insert over `over` (or the scene view it was given):
    /// a search box where Enter adds the first match where the view looks.
    /// "/" anywhere in the editor but a text box opens it too.
    void OpenQuickInsert(QWidget* over = nullptr);
    /// What the quick insert opens over, such as the scene view.
    void SetQuickInsertHost(QWidget* over);

    /// The part being placed by pointing, if any.
    [[nodiscard]] std::string PlacingKey() const;

    /// Asks for a My Kit part's name, folder and description, starting from
    /// `now`, with the folders My Kit has; nothing when cancelled. By
    /// default a dialog.
    void SetPartDetailsAsker(std::function<std::optional<KitPartDetails>(
        const std::string& title, const KitPartDetails& now, const std::vector<std::string>& folders)> ask);

    /// Asks for a .sagapart file: one to write when `save`, else one to
    /// read; empty when cancelled. By default a file dialog.
    void SetPartFileAsker(std::function<std::filesystem::path(bool save, const std::string& suggestedName)> ask);

    /// Where My Kit keeps saved parts. Defaults to DefaultBackpackFolder().
    void SetBackpackFolder(const std::filesystem::path& folder);
    /// Where the Toolbox keeps favorites and Recent, for every project.
    /// Defaults to DefaultToolboxFolder() next to the default My Kit, and to
    /// a .toolbox folder inside any other My Kit folder.
    void SetToolboxFolder(const std::filesystem::path& folder);
    /// Where the Saga Assets catalog is. Defaults to the editor's content
    /// folder (content/editor/sagaassets).
    void SetSagaAssetsFolder(const std::filesystem::path& folder);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace SagaEditor
