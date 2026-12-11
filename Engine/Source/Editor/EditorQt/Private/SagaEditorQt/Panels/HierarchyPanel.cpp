// SPDX-License-Identifier: MPL-2.0
/// @file HierarchyPanel.cpp
/// @brief Qt backend implementation. The public header lives outside
///        UI/Qt/ (Panels/HierarchyPanel.h);
///        Qt headers are permitted only inside this folder. If you
///        need to use Qt for something new, add a sibling here.

#include "SagaEditor/Panels/HierarchyPanel.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"

#include <QAction>
#include <QDropEvent>
#include <QLabel>
#include <QLineEdit>
#include <QHBoxLayout>
#include <QMenu>
#include <QToolButton>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <functional>
#include <optional>
#include <vector>
#include <cctype>
#include <string>
#include <string_view>
#include <unordered_map>

namespace SagaEditor
{
namespace
{
constexpr int kIconRole = Qt::UserRole + 2;

/// The Saga 16 object icon for an entity: its most telling component, so
/// a creator sees a camera, a light or a script at a glance.
EditorIcon IconForEntity(const SceneEntityReadModel& entity)
{
    const auto has = [&entity](std::string_view type)
    {
        return std::any_of(entity.components.begin(), entity.components.end(),
            [type](const SceneComponentReadModel& component) { return component.type == type; });
    };
    if (has("Camera")) return EditorIcon::Camera;
    if (has("SpotLight")) return EditorIcon::SpotLight;
    if (has("DirectionalLight") || has("PointLight")) return EditorIcon::Light;
    if (has("TriggerVolume")) return EditorIcon::TriggerArea;
    if (has("BehaviorAttachment") || has("BehaviorReference")) return EditorIcon::ScriptCSharp;
    if (has("ScriptActionBinding") || has("ScriptEventBinding")) return EditorIcon::Event;
    if (has("MeshRenderer")) return EditorIcon::Part;
    // Scenes mark the player's start with a named empty entity.
    std::string name = entity.name;
    std::transform(name.begin(), name.end(), name.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (name.find("spawn") != std::string::npos || name.find("playerstart") != std::string::npos)
        return EditorIcon::SpawnPoint;
    return EditorIcon::Model;
}

/// A tree that reports where an entity was dropped and leaves the actual move
/// to the scene, which rebuilds the tree once the change is accepted.
class EntityTree final : public QTreeWidget
{
public:
    using QTreeWidget::QTreeWidget;
    /// Dropped entity id, new parent id (empty for the top level).
    std::function<void(const std::string&, const std::string&)> onReparent;

protected:
    void dropEvent(QDropEvent* event) override
    {
        const auto dragged = selectedItems();
        if (dragged.empty() || !onReparent) { event->ignore(); return; }
        auto* target = itemAt(event->position().toPoint());
        std::string parent;
        if (target)
        {
            auto* owner = dropIndicatorPosition() == QAbstractItemView::OnItem
                ? target : target->parent();
            if (owner) parent = owner->data(0, Qt::UserRole + 1).toString().toStdString();
        }
        const auto id = dragged.front()->data(0, Qt::UserRole + 1).toString().toStdString();
        event->setDropAction(Qt::IgnoreAction);
        event->accept();
        // The scene change rebuilds this tree; never do that inside Qt's drop handling.
        QTimer::singleShot(0, this, [this, id, parent] { onReparent(id, parent); });
    }
};
} // namespace

// ─── Qt widget implementation ─────────────────────────────────────────────────

struct HierarchyPanel::Impl
{
    QWidget*     widget    = nullptr;
    QLineEdit*   searchBox = nullptr;
    QToolButton* addButton = nullptr;
    EntityTree*  tree      = nullptr;
    QLabel*      notice    = nullptr;
    QAction*     deleteAction = nullptr;
    QAction*     duplicateAction = nullptr;
    QAction*     createAction = nullptr;
    QAction*     unparentAction = nullptr;
    std::vector<QAction*> presetActions;
    UndoRedoStack* journal = nullptr;
    SelectionManager* selection = nullptr;
    EditorDocumentWorkspace* workspace = nullptr;
    EditorDocumentWorkspace::ChangeSubscription workspaceSubscription =
        EditorDocumentWorkspace::InvalidChangeSubscription;
    SelectionSubscription subscription = kInvalidSelectionSubscription;
    SceneDocument* observedScene = nullptr;
    SceneDocument::ChangeSubscription sceneSubscription = SceneDocument::InvalidChangeSubscription;
    bool synchronizing = false;

    Impl()
    {
        widget = new QWidget();
        auto* layout = new QVBoxLayout(widget);
        layout->setContentsMargins(4, 4, 4, 4);
        layout->setSpacing(4);

        // Adding an object is one visible click away, beside the search.
        auto* topRow = new QHBoxLayout();
        topRow->setContentsMargins(0, 0, 0, 0);
        topRow->setSpacing(4);
        addButton = new QToolButton(widget);
        addButton->setObjectName(QStringLiteral("SagaHierarchyAddButton"));
        addButton->setText(QStringLiteral("+ Add"));
        addButton->setToolTip(QStringLiteral("Add an object to the scene"));
        addButton->setPopupMode(QToolButton::InstantPopup);
        addButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
        topRow->addWidget(addButton);
        searchBox = new QLineEdit(widget);
        searchBox->setPlaceholderText("Search");
        searchBox->setClearButtonEnabled(true);
        topRow->addWidget(searchBox, 1);
        layout->addLayout(topRow);

        tree = new EntityTree(widget);
        tree->setObjectName("SagaHierarchyTree");
        tree->setHeaderHidden(true);
        tree->setUniformRowHeights(true);
        tree->setIconSize(QSize(16, 16));
        tree->setDragDropMode(QAbstractItemView::InternalMove);
        tree->setDefaultDropAction(Qt::MoveAction);
        tree->setContextMenuPolicy(Qt::CustomContextMenu);
        tree->onReparent = [this](const std::string& id, const std::string& parent)
        {
            Edit([&](SceneDocumentTransaction& edit)
            {
                return edit.SetParent(id, parent.empty() ? std::nullopt
                                                         : std::optional<std::string>(parent));
            }, "That move would put the object inside itself.");
            Select(id);
        };
        layout->addWidget(tree);
        notice = new QLabel(widget);
        notice->setObjectName("SagaHierarchyNotice");
        notice->setWordWrap(true);
        notice->setVisible(false);
        layout->addWidget(notice);

        // Shortcuts work while the tree has focus, so they never fight text fields.
        const auto addAction = [this](const char* name, const char* text, QKeySequence key)
        {
            auto* action = new QAction(QString::fromUtf8(text), tree);
            action->setObjectName(name);
            if (!key.isEmpty()) action->setShortcut(key);
            action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
            tree->addAction(action);
            return action;
        };
        createAction = addAction("saga.hierarchy.create-empty", "Create Empty", QKeySequence(QStringLiteral("Ctrl+Shift+N")));
        duplicateAction = addAction("saga.hierarchy.duplicate", "Duplicate", QKeySequence(QStringLiteral("Ctrl+D")));
        deleteAction = addAction("saga.hierarchy.delete", "Delete", QKeySequence(QKeySequence::Delete));
        unparentAction = addAction("saga.hierarchy.unparent", "Move to Top Level", QKeySequence());
        QObject::connect(createAction, &QAction::triggered, [this] { CreatePreset("empty"); });
        for (const auto& preset : BuiltinSceneObjectPresets())
        {
            if (preset.id == "empty") continue;
            auto* action = addAction(("saga.hierarchy.create." + preset.id).c_str(),
                                     preset.displayName.c_str(), QKeySequence());
            QObject::connect(action, &QAction::triggered, [this, id = preset.id] { CreatePreset(id); });
            presetActions.push_back(action);
        }
        auto* addMenu = new QMenu(addButton);
        addMenu->setObjectName(QStringLiteral("SagaHierarchyAddButtonMenu"));
        addMenu->addAction(createAction);
        addMenu->addSeparator();
        for (auto* action : presetActions) addMenu->addAction(action);
        addButton->setMenu(addMenu);
        QObject::connect(duplicateAction, &QAction::triggered, [this] { DuplicateSelected(); });
        QObject::connect(deleteAction, &QAction::triggered, [this] { DeleteSelected(); });
        QObject::connect(unparentAction, &QAction::triggered, [this]
        {
            const auto id = SelectedId();
            if (id.empty()) return;
            Edit([&](SceneDocumentTransaction& edit) { return edit.SetParent(id, std::nullopt); }, nullptr);
            Select(id);
        });
        QObject::connect(tree, &QWidget::customContextMenuRequested, [this](const QPoint& at)
        {
            if (auto* item = tree->itemAt(at)) tree->setCurrentItem(item);
            else tree->clearSelection();
            QMenu menu(tree);
            menu.addAction(createAction);
            auto* add = menu.addMenu(QStringLiteral("Add"));
            add->setObjectName(QStringLiteral("SagaHierarchyAddMenu"));
            for (auto* action : presetActions) add->addAction(action);
            if (!SelectedId().empty())
            {
                menu.addSeparator();
                menu.addAction(duplicateAction);
                if (tree->selectedItems().front()->parent()) menu.addAction(unparentAction);
                menu.addSeparator();
                menu.addAction(deleteAction);
            }
            menu.exec(tree->viewport()->mapToGlobal(at));
        });
        // Category colors differ between the light and dark theme.
        BindThemedIcon(tree, [this](const QIcon&) { RefreshIcons(); }, EditorIcon::Part);

        QObject::connect(searchBox, &QLineEdit::textChanged,
            [this](const QString& text)
            {
                const auto visit = [&text](QTreeWidgetItem* item, const auto& self) -> bool
                {
                    bool visible = text.isEmpty() || item->text(0).contains(text, Qt::CaseInsensitive);
                    for (int child = 0; child < item->childCount(); ++child)
                        visible = self(item->child(child), self) || visible;
                    item->setHidden(!visible);
                    return visible;
                };
                for (int i = 0; i < tree->topLevelItemCount(); ++i) visit(tree->topLevelItem(i), visit);
            });
        QObject::connect(tree, &QTreeWidget::itemSelectionChanged, [this]
        {
            if (synchronizing || !selection) return;
            const auto selected = tree->selectedItems();
            if (selected.empty()) selection->ClearSelection();
            else selection->SetSelection(selected.front()->data(0, Qt::UserRole).toULongLong());
        });
    }

    [[nodiscard]] std::string SelectedId() const
    {
        const auto selected = tree->selectedItems();
        return selected.empty() ? std::string{}
            : selected.front()->data(0, Qt::UserRole + 1).toString().toStdString();
    }

    /// Runs one scene change through the undo journal. A refusal shows why,
    /// under the tree, until the next change.
    bool Edit(const std::function<bool(SceneDocumentTransaction&)>& change, const char* refusal)
    {
        notice->setVisible(false);
        if (!workspace || !workspace->ActiveScene() || !journal) return false;
        SceneDocumentTransaction edit(*workspace->ActiveScene(), *journal);
        if (change(edit)) return true;
        if (refusal)
        {
            notice->setText(QString::fromUtf8(refusal));
            notice->setVisible(true);
        }
        return false;
    }

    void Select(const std::string& entityId)
    {
        if (!selection || !workspace || !workspace->ActiveScene() || entityId.empty()) return;
        selection->SetSelection(SceneSelectionId(workspace->ActiveScene()->SceneId(), entityId));
    }

    /// Adds a ready-made object under the selected one, or at the top level.
    void CreatePreset(const std::string& presetId)
    {
        const auto* preset = FindSceneObjectPreset(presetId);
        if (!preset) return;
        const auto parent = SelectedId();
        std::optional<std::string> created;
        Edit([&](SceneDocumentTransaction& edit)
        {
            created = edit.CreateEntity(preset->displayName, parent.empty() ? std::nullopt
                : std::optional<std::string>(parent), preset->componentsJson);
            return created.has_value();
        }, "Could not add an object here.");
        if (created) Select(*created);
    }

    void DuplicateSelected()
    {
        const auto id = SelectedId();
        if (id.empty()) return;
        std::optional<std::string> copy;
        Edit([&](SceneDocumentTransaction& edit)
        {
            copy = edit.DuplicateEntity(id);
            return copy.has_value();
        }, "Could not duplicate this object.");
        if (copy) Select(*copy);
    }

    void DeleteSelected()
    {
        const auto id = SelectedId();
        if (id.empty()) return;
        if (Edit([&](SceneDocumentTransaction& edit) { return edit.DeleteEntities({id}); },
                 "Another object still uses this one (for example as an event target), "
                 "so it was not deleted.") && selection)
            selection->ClearSelection();
    }

    void Populate()
    {
        tree->clear();
        if (!workspace || !workspace->ActiveScene()) return;
        const auto& scene = *workspace->ActiveScene();
        std::unordered_map<std::string, QTreeWidgetItem*> items;
        for (const auto& entity : scene.Entities())
        {
            auto* item = new QTreeWidgetItem(QStringList{QString::fromStdString(entity.name)});
            item->setData(0, Qt::UserRole,
                QVariant::fromValue<qulonglong>(SceneSelectionId(scene.SceneId(), entity.entityId)));
            item->setData(0, Qt::UserRole + 1, QString::fromStdString(entity.entityId));
            item->setData(0, kIconRole, static_cast<int>(IconForEntity(entity)));
            items.emplace(entity.entityId, item);
        }
        for (const auto& entity : scene.Entities())
        {
            auto* item = items.at(entity.entityId);
            if (entity.parentEntityId && items.contains(*entity.parentEntityId))
                items.at(*entity.parentEntityId)->addChild(item);
            else tree->addTopLevelItem(item);
        }
        tree->expandAll();
        RefreshIcons();
    }

    void RefreshIcons()
    {
        if (!tree) return;
        std::unordered_map<int, QIcon> drawn;
        const auto matches = tree->findItems("*", Qt::MatchWildcard | Qt::MatchRecursive);
        for (auto* item : matches)
        {
            const QVariant icon = item->data(0, kIconRole);
            if (!icon.isValid()) continue;
            auto [it, inserted] = drawn.try_emplace(icon.toInt());
            if (inserted) it->second = MakeEditorIcon(static_cast<EditorIcon>(icon.toInt()));
            item->setIcon(0, it->second);
        }
    }

    void SyncSelection(const std::vector<SelectableId>& selected)
    {
        synchronizing = true;
        tree->clearSelection();
        if (!selected.empty())
        {
            const auto matches = tree->findItems("*", Qt::MatchWildcard | Qt::MatchRecursive);
            for (auto* item : matches)
                if (item->data(0, Qt::UserRole).toULongLong() == selected.front())
                { item->setSelected(true); tree->scrollToItem(item); break; }
        }
        synchronizing = false;
    }

    void DetachSelection()
    {
        if (selection && subscription != kInvalidSelectionSubscription)
            selection->Unsubscribe(subscription);
        subscription = kInvalidSelectionSubscription;
        selection = nullptr;
    }

    void DetachScene()
    {
        if (observedScene && sceneSubscription != SceneDocument::InvalidChangeSubscription)
            observedScene->UnsubscribeChanges(sceneSubscription);
        observedScene = nullptr;
        sceneSubscription = SceneDocument::InvalidChangeSubscription;
    }

    void RefreshWorkspace()
    {
        DetachScene();
        Populate();
        if (workspace && workspace->ActiveScene())
        {
            observedScene = workspace->ActiveScene();
            sceneSubscription = observedScene->SubscribeChanges(
                [this] { Populate(); });
        }
    }

    void DetachWorkspace()
    {
        DetachScene();
        if (workspace && workspaceSubscription != EditorDocumentWorkspace::InvalidChangeSubscription)
            workspace->UnsubscribeChanges(workspaceSubscription);
        workspaceSubscription = EditorDocumentWorkspace::InvalidChangeSubscription;
        workspace = nullptr;
    }
};

// ─── HierarchyPanel ───────────────────────────────────────────────────────────

HierarchyPanel::HierarchyPanel()
    : m_impl(std::make_unique<Impl>())
{}

HierarchyPanel::~HierarchyPanel() { m_impl->DetachSelection(); m_impl->DetachWorkspace(); }

PanelId     HierarchyPanel::GetPanelId()      const { return "saga.panel.hierarchy"; }
std::string HierarchyPanel::GetTitle()        const { return "Hierarchy"; }
QWidget*    HierarchyPanel::Widget() const noexcept { return m_impl->widget; }

void HierarchyPanel::OnInit()     { m_impl->Populate(); }
void HierarchyPanel::OnShutdown() { m_impl->DetachSelection(); m_impl->DetachWorkspace(); }

void HierarchyPanel::SetSelectionManager(SelectionManager* mgr)
{
    m_impl->DetachSelection();
    m_impl->selection = mgr;
    if (mgr)
    {
        m_impl->subscription = mgr->Subscribe([impl = m_impl.get()](const auto& selection)
        { impl->SyncSelection(selection); });
        m_impl->SyncSelection(mgr->GetAll());
    }
}

void HierarchyPanel::SetUndoRedoStack(UndoRedoStack* journal) noexcept
{
    m_impl->journal = journal;
}

void HierarchyPanel::SetDocumentWorkspace(EditorDocumentWorkspace* workspace)
{
    m_impl->DetachWorkspace();
    m_impl->workspace = workspace;
    if (workspace)
    {
        m_impl->workspaceSubscription = workspace->SubscribeChanges(
            [impl = m_impl.get()] { impl->RefreshWorkspace(); });
    }
    m_impl->RefreshWorkspace();
}

} // namespace SagaEditor
