// SPDX-License-Identifier: MPL-2.0
/// @file InspectorPanel.h
/// @brief Component inspector panel — edits properties of selected entities.
///
/// Qt-free header. All widget internals live in the Impl (InspectorPanel.cpp).
/// The panel pulls registered editor factories from `ComponentEditorRegistry`
/// and forwards property edits through `InspectorBinder`, so the Qt widget
/// surface never has to know the per-component schema.

#pragma once

#include "SagaEditor/Panels/IPanel.h"
#include "SagaEngine/Animation/AnimationClip.h"
#include "SagaEngine/Animation/Skeleton.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <memory>
#include <string>
#include <string_view>
#include <typeindex>
#include <vector>

namespace SagaEditor
{

class ComponentEditorRegistry;
class InspectorBinder;
class SelectionManager;
class EditorDocumentWorkspace;
class UndoRedoStack;
class CSharpSourceDocument;
class SceneDocument;
struct SceneEntityReadModel;

/// One immutable snapshot per model revision. Names need not be unique.
/// Clips without a rig or keyframes can still be inspected.
struct ModelAnimationClips
{
    std::vector<SagaEngine::Animation::AnimationClip> clips;
    std::optional<SagaEngine::Animation::Skeleton> skeleton;
};

/// How much of an entity the inspector shows. Standard speaks of objects:
/// names, settings and values in words. Complete, with technical details on,
/// adds the entity id and every stored property as it is.
enum class InspectorDetail : std::uint8_t
{
    Standard,
    Complete,
};

// ─── Inspector Panel ──────────────────────────────────────────────────────────

/// Shows editable property widgets for whatever is currently selected.
/// Connects to `SelectionManager` (for the active entity), to
/// `ComponentEditorRegistry` (to find the per-component editor
/// factory), and to `InspectorBinder` (to forward edits into the undo
/// pipeline). All three are non-owning pointers; the editor host owns
/// the lifetime.
class InspectorPanel : public IPanel
{
public:
    InspectorPanel();
    ~InspectorPanel() override;

    // ─── IPanel ───────────────────────────────────────────────────────────────
    [[nodiscard]] PanelId     GetPanelId()      const override;
    [[nodiscard]] std::string GetTitle()        const override;
    [[nodiscard]] QWidget*    Widget() const noexcept override;

    void OnInit()     override;
    void OnShutdown() override;

    // ─── Bindings ─────────────────────────────────────────────────────────────

    /// Source of the active selection. The panel listens for selection
    /// changes and rebuilds the editor list. May be nullptr to detach.
    void SetSelectionManager(SelectionManager* mgr) noexcept;

    /// Registry of per-component editor factories. May be nullptr;
    /// without a registry the panel falls back to the
    /// "Nothing selected." placeholder.
    void SetComponentEditorRegistry(ComponentEditorRegistry* registry) noexcept;

    /// Edit forwarder. May be nullptr; without a binder, edits made
    /// inside child editors do not propagate beyond the panel.
    void SetInspectorBinder(InspectorBinder* binder) noexcept;
    void SetDocumentWorkspace(EditorDocumentWorkspace* workspace) noexcept;
    void SetUndoRedoStack(UndoRedoStack* journal) noexcept;
    void SetEditAppearanceHandler(std::function<void(const std::string&)> edit,
                                  std::function<void()> refreshCanvas = {});
    /// Called with the C# file "Add Behavior" made or reused, so the shell
    /// can show it in the Code box.
    void SetOpenScriptHandler(std::function<void(CSharpSourceDocument&)> handler);
    /// How deep each behavior is worked on: "settings" in Properties,
    /// "blocks" or "code" (its C#) in the Code Box. read gives a behavior's
    /// last choice by its module id; choose is called when the creator picks
    /// one, with the behavior's script when it has one. With both set, a
    /// behavior shows the choice under its title in place of Edit.
    void SetBehaviorDepthHandlers(
        std::function<std::string(const std::string& moduleId)> read,
        std::function<void(CSharpSourceDocument* script, const std::string& moduleId,
                           const std::string& depth)> choose);
    /// Opens a behavior's C# at a line, from the link under its settings.
    void SetOpenScriptLineHandler(std::function<void(CSharpSourceDocument&, std::uint32_t)> handler);
    /// Find references under a behavior (technical details): the script and the
    /// name of the type it declares.
    void SetFindReferencesHandler(std::function<void(CSharpSourceDocument&, const std::string&)> handler);
    /// Called with the selected object and the distance its "Show range in
    /// scene" draws as a ring, or with no value when no ring shows.
    void SetShowRangeHandler(std::function<void(const std::string&, std::optional<float>)> handler);
    /// Fast, read-only lookup for a single 3D selection, including a model
    /// root without a renderer. Return nullptr when unavailable, an empty
    /// snapshot for a model with no clips. Reuse the snapshot across edits.
    using ModelAnimationSource = std::function<std::shared_ptr<const ModelAnimationClips>(
        const SceneDocument&, const SceneEntityReadModel&)>;
    void SetModelAnimationSource(ModelAnimationSource source);
    /// Call on the UI thread when the asset cache changes independently of the scene.
    void RefreshModelAnimations();
    /// Index in the current snapshot. Preview choices never edit a document.
    [[nodiscard]] std::optional<std::size_t> SelectedModelClip() const;
    /// What the "New Behavior..." menu entry does after asking for a name:
    /// creates or reuses Scripts/<Name>.cs, attaches it to the selected
    /// object and opens it. Empty on success, otherwise why it could not.
    std::string AddBehavior(std::string_view typedName);
    /// What the blocks' "+ New script" does: the same, with a name made
    /// from the object's ("Player Script", then "Player Script 2"...), so
    /// each script of an object is a new C# file. Empty on success.
    std::string AddNewScript();
    /// Takes a script off the selected object in one undo step. The C#
    /// file stays in the project. Empty on success, otherwise why it could not.
    std::string RemoveScriptFromSelected(const CSharpSourceDocument& script);
    /// Takes a script off every object of every open scene that runs it, one
    /// undo step per scene, before its file is deleted. `objects` counts them.
    /// Empty on success, otherwise why it could not.
    std::string RemoveScriptEverywhere(const CSharpSourceDocument& script, int* objects = nullptr);
    /// The script the object runs first, made and added when it runs none.
    /// Empty on success, otherwise why not; the script is not opened.
    std::string ScriptForObject(const std::string& entityId, CSharpSourceDocument*& script);
    /// The scene id of the selected object; empty when none is selected.
    [[nodiscard]] std::string SelectedObjectId() const;
    /// Told the scripts the selected object runs, in its order, whenever
    /// the selection or the object changes; empty when nothing is selected.
    void SetObjectScriptsHandler(std::function<void(std::vector<CSharpSourceDocument*>)> handler);
    void SetDetail(InspectorDetail detail);
    [[nodiscard]] InspectorDetail GetDetail() const noexcept;

    // ─── Rebuild ──────────────────────────────────────────────────────────────

    /// Rebuild the editor list from the supplied component-type list.
    /// Called by the selection bridge after resolving which components
    /// the active entity carries; the panel queries the registry for
    /// each type and inserts the produced editor in iteration order.
    void RefreshFromTypes(const std::vector<std::type_index>& componentTypes);

    /// Drop every child editor and show the empty-state placeholder.
    /// Equivalent to `RefreshFromTypes({})`.
    void ClearEditors();

    /// Number of editor panels currently nested inside the inspector.
    [[nodiscard]] std::size_t EditorCount() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace SagaEditor
