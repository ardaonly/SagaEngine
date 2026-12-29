// SPDX-License-Identifier: MPL-2.0
/// @file HierarchyPanel.cpp
/// @brief Qt backend implementation. The public header lives outside
///        UI/Qt/ (Panels/HierarchyPanel.h);
///        Qt headers are permitted only inside this folder. If you
///        need to use Qt for something new, add a sibling here.

#include "SagaEditor/Panels/HierarchyPanel.h"
#include "PathPlacementDialog.h"
#include "ScatterDialog.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Play/NetworkCost.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/GameplayPieces.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"
#include "EntityIcon.h"
#include "KitCardDelegate.h"

#include <QAction>
#include <QComboBox>
#include <QDropEvent>
#include <QFrame>
#include <QFontMetrics>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QHBoxLayout>
#include <QMenu>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QToolButton>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <array>
#include <functional>
#include <optional>
#include <vector>
#include <cctype>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace SagaEditor
{
namespace
{
constexpr int kIconRole = Qt::UserRole + 2;
/// The network list keeps the scene id of the object a row is about.
constexpr int kCostEntityRole = Qt::UserRole + 3;
/// At most this many senders are listed under the tree; the rest are small.
constexpr int kMaxCostRows = 40;

/// The groups of the tree's top objects: the places objects live in, in
/// their order (SceneObjectKinds.h).
enum class ObjectGroup : int { World, ServerStorage, PlayerTemplate };
constexpr std::array<const char*, 3> kGroupNames{"WORLD", "SERVER STORAGE", "PLAYER TEMPLATE"};
constexpr std::array<const char*, 3> kGroupPlaces{"World", "ServerStorage", "PlayerTemplate"};
/// A group's row carries its group; object rows never do.
constexpr int kGroupRole = Qt::UserRole + 4;

ObjectGroup GroupOf(const SceneEntityReadModel& entity)
{
    if (entity.place == "ServerStorage") return ObjectGroup::ServerStorage;
    if (entity.place == "PlayerTemplate") return ObjectGroup::PlayerTemplate;
    return ObjectGroup::World;
}

/// The grouped rows, drawn as the editor design shows them: a group's
/// heading in small, spaced capitals with its arrow on the right, and the
/// chosen object in bold.
class GroupedRowsDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        if (!index.data(kGroupRole).isValid())
        {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        const auto* view = qobject_cast<const QTreeView*>(option.widget);
        const bool open = view && view->isExpanded(index);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        auto muted = option.palette.color(QPalette::Text);
        muted.setAlpha(150);
        auto font = option.font;
        font.setPixelSize(11);
        font.setWeight(QFont::DemiBold);
        font.setLetterSpacing(QFont::AbsoluteSpacing, 0.8);
        painter->setFont(font);
        painter->setPen(muted);
        // The heading sits low in its row, so the space above it parts the groups.
        const QRect text = option.rect.adjusted(14, 16, -30, -2);
        painter->drawText(text, Qt::AlignLeft | Qt::AlignVCenter, index.data(Qt::DisplayRole).toString());
        // A small filled arrow on the right: down while open, right while shut.
        const QPointF at(option.rect.right() - 16.0, text.center().y() + 0.5);
        QPolygonF arrow;
        if (open) arrow << at + QPointF(-4, -2) << at + QPointF(4, -2) << at + QPointF(0, 3);
        else arrow << at + QPointF(-2, -4) << at + QPointF(3, 0) << at + QPointF(-2, 4);
        painter->setPen(Qt::NoPen);
        painter->setBrush(muted);
        painter->drawPolygon(arrow);
        painter->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        auto size = QStyledItemDelegate::sizeHint(option, index);
        size.setHeight(std::max(size.height(), 28));
        // A heading's row is taller: the room above it parts it from the group before.
        if (index.data(kGroupRole).isValid()) size.setHeight(size.height() + 16);
        return size;
    }

protected:
    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        if (option->state.testFlag(QStyle::State_Selected)) option->font.setWeight(QFont::DemiBold);
    }
};

/// A tree that reports where an entity was dropped and leaves the actual move
/// to the scene, which rebuilds the tree once the change is accepted.
class EntityTree final : public QTreeWidget
{
public:
    using QTreeWidget::QTreeWidget;
    /// Dropped entity id, new parent id (empty for the top level), and the
    /// place of the group it was dropped in (empty outside the groups).
    std::function<void(const std::string&, const std::string&, const std::string&)> onReparent;
    /// Grouped: the chosen row is marked across the whole width with the
    /// accent bar at its left edge.
    bool grouped = false;

protected:
    void drawRow(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const bool chosen = grouped && selectionModel() && selectionModel()->isSelected(index);
        const QRect row(0, option.rect.top(), viewport()->width(), option.rect.height());
        // The whole row is marked, from the window's edge, not just the name.
        if (chosen) painter->fillRect(row, palette().color(QPalette::Highlight));
        else if (grouped && option.state.testFlag(QStyle::State_MouseOver) &&
                 !index.data(kGroupRole).isValid())
            painter->fillRect(row, palette().color(QPalette::Window));
        QTreeWidget::drawRow(painter, option, index);
        if (chosen) painter->fillRect(QRect(0, option.rect.top(), 3, option.rect.height()),
                                      palette().color(QPalette::Link));
    }

    /// Grouped rows draw their own small arrow for an object with objects inside,
    /// in the same muted ink as the headings.
    void drawBranches(QPainter* painter, const QRect& rect, const QModelIndex& index) const override
    {
        if (!grouped)
        {
            QTreeWidget::drawBranches(painter, rect, index);
            return;
        }
        if (!model()->hasChildren(index)) return;
        auto ink = palette().color(QPalette::Text);
        ink.setAlpha(150);
        const QPointF at(rect.right() - indentation() / 2.0, rect.center().y() + 0.5);
        QPolygonF arrow;
        if (isExpanded(index)) arrow << at + QPointF(-3.5, -1.5) << at + QPointF(3.5, -1.5) << at + QPointF(0, 2.5);
        else arrow << at + QPointF(-1.5, -3.5) << at + QPointF(2.5, 0) << at + QPointF(-1.5, 3.5);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(Qt::NoPen);
        painter->setBrush(ink);
        painter->drawPolygon(arrow);
        painter->restore();
    }

    void dropEvent(QDropEvent* event) override
    {
        const auto dragged = selectedItems();
        // Reparenting still accepts one object. Never move just part of a selection.
        const auto indexes = selectionModel()->selectedIndexes();
        const auto count = std::count_if(indexes.begin(), indexes.end(),
            [](const QModelIndex& index) { return index.column() == 0; });
        if (dragged.size() != 1 || count != 1 || !onReparent)
        { event->ignore(); return; }
        auto* target = itemAt(event->position().toPoint());
        std::string parent;
        std::string place;
        if (target)
        {
            auto* owner = dropIndicatorPosition() == QAbstractItemView::OnItem
                ? target : target->parent();
            if (owner) parent = owner->data(0, Qt::UserRole + 1).toString().toStdString();
            // Dropped on a place's heading, or among the objects at its top.
            if (owner && owner->data(0, kGroupRole).isValid())
                place = kGroupPlaces[static_cast<std::size_t>(owner->data(0, kGroupRole).toInt())];
        }
        const auto id = dragged.front()->data(0, Qt::UserRole + 1).toString().toStdString();
        event->setDropAction(Qt::IgnoreAction);
        event->accept();
        // The scene change rebuilds this tree; never do that inside Qt's drop handling.
        QTimer::singleShot(0, this, [this, id, parent, place] { onReparent(id, parent, place); });
    }
};
} // namespace

// ─── Qt widget implementation ─────────────────────────────────────────────────

struct HierarchyPanel::Impl
{
    QWidget*     widget    = nullptr;
    /// The scene being edited, like the scene tabs in Godot. Play starts here.
    QComboBox*   scenePicker = nullptr;
    QToolButton* newSceneButton = nullptr;
    std::function<void(SceneDimension)> newScene;
    std::function<void(const std::string&)> startScene;
    QAction*     startSceneAction = nullptr;
    QLineEdit*   searchBox = nullptr;
    QToolButton* addButton = nullptr;
    EntityTree*  tree      = nullptr;
    /// The cards show the objects in a strip under the scene, like a list
    /// of sprites; the tree stays behind it, in step.
    QListWidget* cards     = nullptr;
    bool         cardView  = false;
    /// The scene picker and the search row; the strip under the scene
    /// hides both, because its own header holds the search.
    QWidget*     sceneBox  = nullptr;
    QWidget*     searchRow = nullptr;
    /// The cards and, in the strip, Duplicate and Delete beside them.
    QWidget*     cardRow   = nullptr;
    QHBoxLayout* cardRowLayout = nullptr;
    QWidget*     stripActions = nullptr;
    QToolButton* stripDuplicate = nullptr;
    QToolButton* stripDelete = nullptr;
    QAbstractItemDelegate* plainDelegate = nullptr;
    KitCardDelegate* stripDelegate = nullptr;
    bool         stripView = false;
    bool         kindGroups = false;
    QAbstractItemDelegate* plainTreeDelegate = nullptr;
    QAbstractItemDelegate* groupedDelegate = nullptr;
    int          plainIndentation = -1;
    QAction*     searchLens = nullptr;
    /// The groups shut by the creator, kept shut when the rows are made again.
    std::unordered_set<int> shutGroups;
    bool         openingRows = false; ///< The rows being opened after a rebuild, not by the creator.
    bool         cardsBeforeStrip = false;
    QLabel*      notice    = nullptr;
    QAction*     deleteAction = nullptr;
    QAction*     duplicateAction = nullptr;
    QAction*     repeatAction = nullptr;
    QAction*     scatterAction = nullptr;
    QAction*     createAction = nullptr;
    QAction*     unparentAction = nullptr;
    std::vector<QAction*> presetActions;
    std::vector<QAction*> pieceActions; ///< Ready-made game pieces, with their behavior.
    UndoRedoStack* journal = nullptr;
    SelectionManager* selection = nullptr;
    EditorDocumentWorkspace* workspace = nullptr;
    EditorDocumentWorkspace::ChangeSubscription workspaceSubscription =
        EditorDocumentWorkspace::InvalidChangeSubscription;
    SelectionSubscription subscription = kInvalidSelectionSubscription;
    SceneDocument* observedScene = nullptr;
    SceneDocument::ChangeSubscription sceneSubscription = SceneDocument::InvalidChangeSubscription;
    bool synchronizing = false;
    QAbstractItemView* selectionSource = nullptr;
    struct ObjectRow { QTreeWidgetItem* item; QListWidgetItem* card; };
    std::unordered_map<SelectableId, ObjectRow> objectRows;
    // Only fields displayed by the two views, in document order. No document pointers.
    struct RowIdentity
    {
        std::string id, name;
        std::optional<std::string> parent;
        int icon;
        std::string place;
    };
    std::vector<RowIdentity> displayedRows;
    std::string displayedScene;
    std::uint64_t observedGeneration = 0;

    // What each object sends while a server Play runs, measured by the game.
    QWidget* networkBox = nullptr;
    QLabel* networkSummary = nullptr;
    QToolButton* networkMore = nullptr;
    QTreeWidget* networkList = nullptr;
    QTimer* networkTimer = nullptr;
    std::function<HierarchyNetworkCostSource()> networkSource;
    NetworkCostVisibility networkVisibility = NetworkCostVisibility::Expensive;
    std::optional<NetworkCostView> networkCost;
    bool networkPlaying = false;
    std::string networkSession;
    // A server Play's processes, as the session list above the scene shows them.
    QWidget* sessionBox = nullptr;
    QVBoxLayout* sessionRows = nullptr;
    QString sessionShown;

    Impl()
    {
        widget = new QWidget();
        auto* layout = new QVBoxLayout(widget);
        layout->setContentsMargins(4, 4, 4, 4);
        layout->setSpacing(4);

        BuildSessionBox(layout);
        // Which scene is open, and a new one, sit above its objects.
        sceneBox = new QWidget(widget);
        auto* sceneRow = new QHBoxLayout(sceneBox);
        sceneRow->setContentsMargins(0, 0, 0, 0);
        sceneRow->setSpacing(4);
        scenePicker = new QComboBox(widget);
        scenePicker->setObjectName(QStringLiteral("SagaHierarchyScenePicker"));
        scenePicker->setToolTip(QStringLiteral("The scene you are editing. Play starts in this scene."));
        scenePicker->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        scenePicker->setMinimumContentsLength(8);
        sceneRow->addWidget(scenePicker, 1);
        newSceneButton = new QToolButton(widget);
        newSceneButton->setObjectName(QStringLiteral("SagaHierarchyNewSceneButton"));
        newSceneButton->setText(QStringLiteral("+ Scene"));
        newSceneButton->setToolTip(QStringLiteral("Add a 2D or 3D scene to the project"));
        newSceneButton->setPopupMode(QToolButton::InstantPopup);
        newSceneButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
        auto* sceneMenu = new QMenu(newSceneButton);
        sceneMenu->addAction(QStringLiteral("New 2D Scene…"), [this]
        { if (newScene) newScene(SceneDimension::TwoD); });
        sceneMenu->addAction(QStringLiteral("New 3D Scene…"), [this]
        { if (newScene) newScene(SceneDimension::ThreeD); });
        sceneMenu->addSeparator();
        startSceneAction = sceneMenu->addAction(QStringLiteral("Set as Start Scene"), [this]
        {
            if (startScene && workspace && workspace->ActiveScene())
                startScene(workspace->ActiveScene()->SceneId());
        });
        startSceneAction->setToolTip(QStringLiteral("An exported game starts in this scene"));
        newSceneButton->setMenu(sceneMenu);
        sceneRow->addWidget(newSceneButton);
        layout->addWidget(sceneBox);
        QObject::connect(scenePicker, &QComboBox::activated, widget, [this](int index)
        {
            if (!workspace || index < 0) return;
            const auto id = scenePicker->itemData(index).toString().toStdString();
            if (workspace->SetActiveScene(id) && selection) selection->ClearSelection();
        });

        // Adding an object is one visible click away, beside the search.
        searchRow = new QWidget(widget);
        auto* topRow = new QHBoxLayout(searchRow);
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
        layout->addWidget(searchRow);

        tree = new EntityTree(widget);
        tree->setObjectName("SagaHierarchyTree");
        tree->setHeaderHidden(true);
        // The second column is the network cost during Play, hidden otherwise.
        tree->setColumnCount(2);
        tree->header()->setStretchLastSection(false);
        tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        tree->setColumnHidden(1, true);
        tree->setUniformRowHeights(true);
        tree->setIconSize(QSize(16, 16));
        tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
        tree->setDragDropMode(QAbstractItemView::InternalMove);
        tree->setDefaultDropAction(Qt::MoveAction);
        tree->setContextMenuPolicy(Qt::CustomContextMenu);
        tree->onReparent = [this](const std::string& id, const std::string& parent, const std::string& place)
        {
            const auto* scene = workspace ? workspace->ActiveScene() : nullptr;
            const auto* entity = scene ? scene->FindEntity(id) : nullptr;
            // Into another place: the object leaves the world for server
            // storage or the player template, or comes back, with its children.
            if (entity && !place.empty() && entity->place != place)
                Edit([&](SceneDocumentTransaction& edit) { return edit.SetPlace(id, place); },
                     "Could not move the object there.");
            else
                Edit([&](SceneDocumentTransaction& edit)
                {
                    return edit.SetParent(id, parent.empty() ? std::nullopt
                                                             : std::optional<std::string>(parent));
                }, "That move would put the object inside itself.");
            Select(id);
        };
        // A group's heading opens and shuts with one click.
        QObject::connect(tree, &QTreeWidget::itemClicked, [](QTreeWidgetItem* item, int)
        {
            if (item && item->data(0, kGroupRole).isValid()) item->setExpanded(!item->isExpanded());
        });
        QObject::connect(tree, &QTreeWidget::itemCollapsed, [this](QTreeWidgetItem* item)
        {
            if (!openingRows && item->data(0, kGroupRole).isValid())
                shutGroups.insert(item->data(0, kGroupRole).toInt());
        });
        QObject::connect(tree, &QTreeWidget::itemExpanded, [this](QTreeWidgetItem* item)
        {
            if (!openingRows && item->data(0, kGroupRole).isValid())
                shutGroups.erase(item->data(0, kGroupRole).toInt());
        });
        layout->addWidget(tree);
        BuildCards(layout);
        notice = new QLabel(widget);
        notice->setObjectName("SagaHierarchyNotice");
        notice->setWordWrap(true);
        notice->setVisible(false);
        layout->addWidget(notice);
        BuildNetworkBox(layout);

        // Shortcuts work while the tree has focus, so they never fight text fields.
        const auto addAction = [this](const char* name, const char* text, QKeySequence key)
        {
            auto* action = new QAction(QString::fromUtf8(text), tree);
            action->setObjectName(name);
            if (!key.isEmpty()) action->setShortcut(key);
            action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
            tree->addAction(action);
            cards->addAction(action);
            return action;
        };
        createAction = addAction("saga.hierarchy.create-empty", "Create Empty", QKeySequence(QStringLiteral("Ctrl+Shift+N")));
        duplicateAction = addAction("saga.hierarchy.duplicate", "Duplicate", QKeySequence(QStringLiteral("Ctrl+D")));
        repeatAction = addAction("saga.hierarchy.repeat-path", "Repeat Along Path...", QKeySequence());
        scatterAction = addAction("saga.hierarchy.scatter", "Scatter Objects...", QKeySequence());
        deleteAction = addAction("saga.hierarchy.delete", "Delete", QKeySequence(QKeySequence::Delete));
        unparentAction = addAction("saga.hierarchy.unparent", "Move to Top Level", QKeySequence());
        auto* selectAll = addAction("saga.hierarchy.select-all", "Select Matching Objects",
                                    QKeySequence(QKeySequence::SelectAll));
        QObject::connect(selectAll, &QAction::triggered, [this] { SelectMatches(); });
        searchBox->setToolTip(QStringLiteral("Press Enter to select matching objects"));
        QObject::connect(searchBox, &QLineEdit::returnPressed, [this]
        {
            if (!searchBox->text().isEmpty()) SelectMatches();
        });
        QObject::connect(createAction, &QAction::triggered, [this] { CreatePreset("empty"); });
        for (const auto& preset : BuiltinSceneObjectPresets())
        {
            if (preset.id == "empty") continue;
            auto* action = addAction(("saga.hierarchy.create." + preset.id).c_str(),
                                     preset.displayName.c_str(), QKeySequence());
            QObject::connect(action, &QAction::triggered, [this, id = preset.id] { CreatePreset(id); });
            presetActions.push_back(action);
        }
        for (const auto& piece : BuiltinGameplayPieces())
        {
            auto* action = addAction(("saga.hierarchy.create-piece." + piece.id).c_str(),
                                     piece.displayName.c_str(), QKeySequence());
            action->setToolTip(QString::fromStdString(piece.description));
            action->setStatusTip(QString::fromStdString(piece.description));
            QObject::connect(action, &QAction::triggered, [this, id = piece.id] { CreatePiece(id); });
            pieceActions.push_back(action);
        }
        // Game pieces come first: each one works as soon as Play starts.
        const auto addPieces = [this](QMenu* menu)
        {
            menu->setToolTipsVisible(true);
            menu->addSection(QStringLiteral("Game pieces"));
            for (auto* action : pieceActions) menu->addAction(action);
            menu->addSection(QStringLiteral("Objects"));
        };
        auto* addMenu = new QMenu(addButton);
        addMenu->setObjectName(QStringLiteral("SagaHierarchyAddButtonMenu"));
        addPieces(addMenu);
        addMenu->addAction(createAction);
        for (auto* action : presetActions) addMenu->addAction(action);
        addButton->setMenu(addMenu);
        QObject::connect(duplicateAction, &QAction::triggered, [this] { DuplicateSelected(); });
        QObject::connect(repeatAction, &QAction::triggered, [this]
        { PlaceSelected<PathPlacement>(AskPathPlacement); });
        QObject::connect(scatterAction, &QAction::triggered, [this]
        { PlaceSelected<ScatterPlacement>(AskScatterPlacement); });
        QObject::connect(deleteAction, &QAction::triggered, [this] { DeleteSelected(); });
        QObject::connect(stripDuplicate, &QToolButton::clicked, [this] { DuplicateSelected(); });
        QObject::connect(stripDelete, &QToolButton::clicked, [this] { DeleteSelected(); });
        QObject::connect(unparentAction, &QAction::triggered, [this]
        {
            const auto id = SelectedId();
            if (id.empty()) return;
            Edit([&](SceneDocumentTransaction& edit) { return edit.SetParent(id, std::nullopt); }, nullptr);
            Select(id);
        });
        QObject::connect(cards, &QWidget::customContextMenuRequested, [this, addPieces](const QPoint& at)
        {
            if (auto* card = cards->itemAt(at))
            {
                if (!card->isSelected()) cards->setCurrentItem(card);
            }
            else cards->clearSelection();
            QMenu menu(cards);
            menu.addAction(createAction);
            auto* add = menu.addMenu(QStringLiteral("Add"));
            add->setObjectName(QStringLiteral("SagaHierarchyCardsAddMenu"));
            addPieces(add);
            for (auto* action : presetActions) add->addAction(action);
            if (selection && selection->Count() > 1)
            {
                menu.addSeparator();
                menu.addAction(duplicateAction);
                menu.addAction(deleteAction);
            }
            else if (!SelectedId().empty())
            {
                menu.addSeparator();
                menu.addAction(duplicateAction);
                menu.addAction(repeatAction);
                menu.addAction(scatterAction);
                menu.addSeparator();
                menu.addAction(deleteAction);
            }
            menu.exec(cards->viewport()->mapToGlobal(at));
        });
        QObject::connect(tree, &QWidget::customContextMenuRequested, [this, addPieces](const QPoint& at)
        {
            if (auto* item = tree->itemAt(at))
            {
                if (!item->isSelected()) tree->setCurrentItem(item);
            }
            else tree->clearSelection();
            QMenu menu(tree);
            menu.addAction(createAction);
            auto* add = menu.addMenu(QStringLiteral("Add"));
            add->setObjectName(QStringLiteral("SagaHierarchyAddMenu"));
            addPieces(add);
            for (auto* action : presetActions) add->addAction(action);
            if (selection && selection->Count() > 1)
            {
                menu.addSeparator();
                menu.addAction(duplicateAction);
                menu.addAction(deleteAction);
            }
            else if (!SelectedId().empty())
            {
                menu.addSeparator();
                menu.addAction(duplicateAction);
                menu.addAction(repeatAction);
                menu.addAction(scatterAction);
                if (auto* parent = tree->selectedItems().front()->parent();
                    parent && !parent->data(0, kGroupRole).isValid())
                    menu.addAction(unparentAction);
                menu.addSeparator();
                menu.addAction(deleteAction);
            }
            menu.exec(tree->viewport()->mapToGlobal(at));
        });
        // Category colors differ between the light and dark theme.
        BindThemedIcon(tree, [this](const QIcon&) { RefreshIcons(); ApplyNetworkCost(); },
                       EditorIcon::Part);

        QObject::connect(searchBox, &QLineEdit::textChanged, [this](const QString& text) { ApplySearch(text); });
        QObject::connect(tree, &QTreeWidget::itemSelectionChanged, [this]
            { PublishSelection(tree); });
        QObject::connect(cards, &QListWidget::itemSelectionChanged, [this]
        {
            PublishSelection(cards);
            UpdateStripActions();
        });
        UpdateStripActions();
    }

    void SelectMatches()
    {
        if (!selection) return;
        // A parent may be visible only to show the path to a match.
        // Cards mirror scene order and are filtered by the object's own name.
        std::vector<SelectableId> ids;
        for (int row = 0; row < cards->count(); ++row)
        {
            const auto* card = cards->item(row);
            if (!card->isHidden()) ids.push_back(card->data(Qt::UserRole).toULongLong());
        }
        if (ids != selection->GetAll()) selection->SetSelection(std::move(ids));
    }

    /// Hides the rows and cards whose name does not hold the text. A row
    /// stays while one of its children matches.
    void ApplySearch(const QString& text)
    {
        const auto visit = [&text](QTreeWidgetItem* item, const auto& self) -> bool
        {
            // A group shows while one of its objects does, never for its own name.
            const bool group = item->data(0, kGroupRole).isValid();
            bool visible = !group && (text.isEmpty() || item->text(0).contains(text, Qt::CaseInsensitive));
            if (group && text.isEmpty()) visible = true;
            for (int child = 0; child < item->childCount(); ++child)
                visible = self(item->child(child), self) || visible;
            item->setHidden(!visible);
            return visible;
        };
        for (int i = 0; i < tree->topLevelItemCount(); ++i) visit(tree->topLevelItem(i), visit);
        for (int i = 0; i < cards->count(); ++i)
            cards->item(i)->setHidden(!text.isEmpty() &&
                !cards->item(i)->text().contains(text, Qt::CaseInsensitive));
        FitStrip();
    }

    /// A card is a big object icon with the name under it. Cards wrap into
    /// rows, so a short strip under the scene holds many objects.
    void BuildCards(QVBoxLayout* layout)
    {
        cardRow = new QWidget(widget);
        cardRow->setObjectName(QStringLiteral("SagaHierarchyCardRow"));
        auto* row = new QHBoxLayout(cardRow);
        cardRowLayout = row;
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(10);
        cards = new QListWidget(cardRow);
        cards->setObjectName(QStringLiteral("SagaHierarchyCards"));
        cards->setViewMode(QListView::IconMode);
        cards->setFlow(QListView::LeftToRight);
        cards->setWrapping(true);
        cards->setResizeMode(QListView::Adjust);
        cards->setMovement(QListView::Static);
        // Uniform sizes would measure every card by the first one, so a
        // short first name ("Sun") cut the others to "Grou...".
        cards->setUniformItemSizes(false);
        cards->setWordWrap(true);
        cards->setTextElideMode(Qt::ElideMiddle);
        cards->setSpacing(4);
        SizeCards();
        cards->setSelectionMode(QAbstractItemView::ExtendedSelection);
        cards->setContextMenuPolicy(Qt::CustomContextMenu);
        plainDelegate = cards->itemDelegate();
        stripDelegate = new KitCardDelegate(cards);
        row->addWidget(cards, 100);

        // In the strip, what to do with the chosen object sits beside the
        // cards, after a thin line, as in the editor design.
        stripActions = new QWidget(cardRow);
        stripActions->setObjectName(QStringLiteral("SagaHierarchyStripActions"));
        auto* actions = new QHBoxLayout(stripActions);
        actions->setContentsMargins(0, 0, 0, 0);
        actions->setSpacing(10);
        auto* divider = new QFrame(stripActions);
        SetStyleRole(divider, "kitDivider");
        divider->setFixedWidth(1);
        actions->addWidget(divider);
        auto* column = new QVBoxLayout();
        column->setContentsMargins(0, 6, 0, 6);
        column->setSpacing(2);
        const auto addStripButton = [this, column](const char* name, const char* text, const char* tip,
                                              EditorIcon icon)
        {
            auto* button = new QToolButton(stripActions);
            button->setObjectName(QString::fromLatin1(name));
            button->setText(QString::fromLatin1(text));
            button->setToolTip(QString::fromLatin1(tip));
            button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            button->setAutoRaise(true);
            BindThemedIcon(button, [button](const QIcon& drawn) { button->setIcon(drawn); }, icon,
                           EditorIconSurface::Theme, EditorIconColor::Mono);
            column->addWidget(button, 0, Qt::AlignLeft);
            return button;
        };
        stripDuplicate = addStripButton("SagaHierarchyStripDuplicate", "Duplicate",
                                   "Make a copy of the chosen object (Ctrl+D)", EditorIcon::Duplicate);
        stripDelete = addStripButton("SagaHierarchyStripDelete", "Delete",
                                "Remove the chosen objects from the scene (Delete)", EditorIcon::Delete);
        column->addStretch(1);
        actions->addLayout(column);
        stripActions->setVisible(false);
        row->addWidget(stripActions);
        // In the strip a few objects keep Duplicate and Delete right beside them.
        row->addStretch(0);

        cards->setVisible(false);
        cardRow->setVisible(false);
        layout->addWidget(cardRow, 1);
    }

    /// The strip's cards take only the room they need, so Duplicate and
    /// Delete sit right after the last one; many objects scroll sideways.
    void FitStrip()
    {
        if (!cardRowLayout) return;
        cardRowLayout->setStretch(2, stripView ? 1 : 0);
        if (!stripView)
        {
            cards->setMaximumWidth(QWIDGETSIZE_MAX);
            return;
        }
        int shown = 0;
        for (int row = 0; row < cards->count(); ++row)
            if (!cards->item(row)->isHidden()) ++shown;
        const int card = KitCardDelegate::CardSize().width();
        cards->setMaximumWidth(std::max(shown, 1) * card + 2 * cards->frameWidth() + 4);
    }

    void UpdateStripActions()
    {
        if (!stripDuplicate) return;
        const bool any = !cards->selectedItems().isEmpty();
        stripDuplicate->setEnabled(any);
        stripDelete->setEnabled(any);
    }

    /// One row of Kit-style cards that scrolls sideways, as the Kit's own
    /// cards do under the scene.
    void ShowStrip(bool on)
    {
        if (on) cardsBeforeStrip = cardView;
        stripView = on;
        sceneBox->setVisible(!on);
        searchRow->setVisible(!on);
        stripActions->setVisible(on);
        widget->layout()->setContentsMargins(on ? QMargins(0, 0, 0, 0) : QMargins(4, 4, 4, 4));
        cards->setItemDelegate(on ? static_cast<QAbstractItemDelegate*>(stripDelegate) : plainDelegate);
        cards->setFrameShape(on ? QFrame::NoFrame : QFrame::StyledPanel);
        cards->setSpacing(on ? 0 : 4);
        cards->setWrapping(!on);
        cards->setUniformItemSizes(on);
        cards->setMouseTracking(on);
        cards->setHorizontalScrollBarPolicy(on ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
        cards->setVerticalScrollBarPolicy(on ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
        SizeCards();
        RefreshIcons();
        FitStrip();
        ShowCards(on || cardsBeforeStrip);
    }

    /// The card grid follows the panel's font, so names such as
    /// "MainCamera" fit on two lines at any display scale.
    void SizeCards()
    {
        if (!cards) return;
        if (stripView)
        {
            cards->setIconSize(QSize(36, 36));
            cards->setGridSize(KitCardDelegate::CardSize());
            return;
        }
        const QFontMetrics metrics(cards->font());
        const int icon = std::max(40, metrics.height() * 2 + 8);
        const int width = std::max(icon + 32, metrics.horizontalAdvance(QStringLiteral("MainCamera")) + 20);
        cards->setIconSize(QSize(icon, icon));
        cards->setGridSize(QSize(width, icon + metrics.lineSpacing() * 2 + 14));
    }

    void ShowCards(bool on)
    {
        cardView = on;
        if (on) SizeCards();
        cards->setVisible(on);
        cardRow->setVisible(on);
        tree->setVisible(!on);
        // The network list explains rows of the tree; cards show no costs.
        ApplyNetworkCost();
    }

    [[nodiscard]] std::string SelectedId() const
    {
        if (selection && selection->Count() > 1) return {};
        if (cardView)
        {
            const auto chosen = cards->selectedItems();
            return chosen.size() != 1 ? std::string{}
                : chosen.front()->data(Qt::UserRole + 1).toString().toStdString();
        }
        const auto selected = tree->selectedItems();
        return selected.size() != 1 ? std::string{}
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
                : std::optional<std::string>(parent), preset->componentsJson, preset->kind);
            return created.has_value();
        }, "Could not add an object here.");
        if (created) Select(*created);
    }

    /// Adds a ready-made game piece: the object, its C# file (made once and
    /// then shared by every copy) and, for the player, the Move controls.
    /// The note under the tree says what the piece does in Play.
    void CreatePiece(const std::string& pieceId)
    {
        const auto* piece = FindGameplayPiece(pieceId);
        if (!piece || !workspace || !workspace->ActiveScene() || !journal) return;
        if (!workspace->CreateOrOpenScript(piece->scriptFileName, piece->scriptSource))
        {
            ShowNotice("Couldn't make " + piece->scriptFileName +
                       " in the project's script folder, so nothing was added.");
            return;
        }
        const auto parent = SelectedId();
        std::optional<std::string> created;
        if (!Edit([&](SceneDocumentTransaction& edit)
            {
                created = edit.CreateEntity(piece->displayName, parent.empty() ? std::nullopt
                    : std::optional<std::string>(parent), piece->componentsJson);
                return created.has_value();
            }, "Could not add an object here.") || !created) return;
        auto note = piece->displayName + ": " + piece->description;
        if (piece->steeredWithMove)
        {
            std::string problem;
            if (auto* map = workspace->EnsureInputMap(&problem); !map)
                note += " It can't be steered yet: " + problem;
            else if (const auto withMove = InputMapWithMoveAction(map->Text()))
            {
                if (map->ReplaceText(*withMove))
                    note += " W A S D and the arrow keys were added to the project's controls.";
            }
        }
        Select(*created);
        ShowNotice(note);
    }

    void ShowNotice(const std::string& text)
    {
        notice->setText(QString::fromStdString(text));
        notice->setVisible(true);
    }

    template<class Placement, class Ask>
    void PlaceSelected(Ask ask)
    {
        const auto id = SelectedId();
        auto* scene = workspace ? workspace->ActiveScene() : nullptr;
        if (id.empty() || !scene || !journal) return;
        const Placement placement(*scene, id);
        if (!placement.Error().empty()) { ShowNotice(placement.Error()); return; }
        const auto settings = ask(widget, placement, *scene, id);
        if (!settings) return;
        if (!workspace || workspace->ActiveScene() != scene || !journal)
        {
            ShowNotice("The active scene changed. Reopen the placement tool.");
            return;
        }
        std::string error;
        if (const auto group = placement.Commit(*scene, *journal, *settings, error))
        {
            notice->setVisible(false);
            Select(*group);
        }
        else ShowNotice(error);
    }

    void DuplicateSelected()
    {
        if (selection && selection->Count() > 1)
        {
            std::vector<std::string> ids;
            for (const auto selected : selection->GetAll())
            {
                const auto found = objectRows.find(selected);
                if (found == objectRows.end() || found->second.card->isHidden())
                {
                    ShowNotice("Some selected objects are hidden or missing. Check the selection before duplicating.");
                    return;
                }
                ids.push_back(found->second.card->data(Qt::UserRole + 1).toString().toStdString());
            }
            std::vector<std::string> copies;
            if (!Edit([&](SceneDocumentTransaction& edit)
                {
                    copies = edit.DuplicateEntities(ids);
                    return !copies.empty();
                }, "Select objects at the same level, or duplicate their parent.")) return;
            std::vector<SelectableId> next;
            for (const auto& copy : copies)
                next.push_back(SceneSelectionId(workspace->ActiveScene()->SceneId(), copy));
            selection->SetSelection(std::move(next));
            return;
        }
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
        std::vector<std::string> ids;
        if (selection)
        {
            ids.reserve(selection->Count());
            for (const auto id : selection->GetAll())
            {
                const auto found = objectRows.find(id);
                if (found == objectRows.end() || found->second.card->isHidden())
                {
                    ShowNotice("Some selected objects are hidden or missing. Check the selection before deleting.");
                    return;
                }
                ids.push_back(found->second.card->data(Qt::UserRole + 1).toString().toStdString());
            }
        }
        else if (const auto id = SelectedId(); !id.empty()) ids.push_back(id);
        if (ids.empty()) return;
        // DeleteEntities removes subtrees. A name match must not silently
        // take an unmatched child with it while the search is active.
        if (!searchBox->text().isEmpty())
        {
            for (const auto& entry : objectRows)
            {
                const auto& row = entry.second;
                if (!row.card->isHidden()) continue;
                for (auto* parent = row.item->parent(); parent; parent = parent->parent())
                {
                    if (!parent->isSelected()) continue;
                    ShowNotice("Clear the search to review child objects before deleting their parent.");
                    return;
                }
            }
        }
        if (Edit([&](SceneDocumentTransaction& edit) { return edit.DeleteEntities(std::move(ids)); },
                 "Could not delete the selection. Another object may still use it.") && selection)
            selection->ClearSelection();
    }

    /// One entry per scene of the project, "(2D)" after a flat one.
    void PopulateScenes()
    {
        const QSignalBlocker blocker(scenePicker);
        const bool open = workspace && workspace->IsOpen() && workspace->ActiveScene();
        scenePicker->setEnabled(open);
        newSceneButton->setEnabled(open && (newScene || startScene));
        startSceneAction->setEnabled(open && startScene &&
            workspace->ActiveScene() != workspace->StartScene());
        if (!open)
        {
            if (scenePicker->count()) scenePicker->clear();
            return;
        }
        int row = 0;
        int active = -1;
        // A game that goes between 2D and 3D scenes says which each one is;
        // otherwise only a 2D scene is marked.
        const auto& scenes = workspace->Scenes();
        const bool mixed = std::any_of(scenes.begin(), scenes.end(),
                               [](const auto& scene) { return scene->Dimension() == SceneDimension::TwoD; }) &&
            std::any_of(scenes.begin(), scenes.end(),
                [](const auto& scene) { return scene->Dimension() == SceneDimension::ThreeD; });
        for (const auto& scene : scenes)
        {
            auto label = QString::fromStdString(
                scene->Snapshot().canonicalSourcePath.stem().string());
            QStringList notes;
            if (scene->Dimension() == SceneDimension::TwoD) notes << QStringLiteral("2D");
            else if (mixed) notes << QStringLiteral("3D");
            // Only worth saying once there is a choice.
            if (workspace->Scenes().size() > 1 && scene.get() == workspace->StartScene())
                notes << QStringLiteral("start");
            if (!notes.isEmpty()) label += QStringLiteral("  (") + notes.join(QStringLiteral(", ")) + QStringLiteral(")");
            const auto id = QString::fromStdString(scene->SceneId());
            if (row == scenePicker->count()) scenePicker->addItem(label, id);
            else
            {
                if (scenePicker->itemText(row) != label) scenePicker->setItemText(row, label);
                if (scenePicker->itemData(row).toString() != id) scenePicker->setItemData(row, id);
            }
            if (scene.get() == workspace->ActiveScene()) active = row;
            ++row;
        }
        while (scenePicker->count() > row) scenePicker->removeItem(scenePicker->count() - 1);
        if (active != scenePicker->currentIndex()) scenePicker->setCurrentIndex(active);
    }

    bool RowsMatch(const SceneDocument& scene)
    {
        const auto& entities = scene.Entities();
        if (displayedScene != scene.SceneId() || displayedRows.size() != entities.size()) return false;
        for (std::size_t i = 0; i < entities.size(); ++i)
        {
            const auto& row = displayedRows[i];
            const auto& entity = entities[i];
            if (row.id != entity.entityId || row.name != entity.name ||
                row.parent != entity.parentEntityId || row.icon != static_cast<int>(IconForEntity(entity)) ||
                row.place != entity.place)
                return false;
        }
        return true;
    }

    void Populate()
    {
        PopulateScenes();
        if (kindGroups) searchBox->setPlaceholderText(QStringLiteral("Find in %1").arg(SceneTitle()));
        const auto* active = workspace ? workspace->ActiveScene() : nullptr;
        // Every saved edit moves the workspace generation, and the workspace
        // listener then subscribes again before calling this. The rows hold
        // only what they show, so they are kept whenever that is unchanged.
        if (active && RowsMatch(*active)) return;
        displayedRows.clear();
        displayedScene.clear();
        // Rebuilding the rows is not the user picking nothing: clearing
        // them used to clear the selection everywhere, so a behavior added
        // in the Inspector right after a new script landed on no object.
        synchronizing = true;
        objectRows.clear();
        tree->clear();
        cards->clear();
        synchronizing = false;
        if (!active) return;
        const auto& scene = *active;
        displayedScene = scene.SceneId();
        displayedRows.reserve(scene.Entities().size());
        objectRows.reserve(scene.Entities().size());
        std::unordered_map<std::string, QTreeWidgetItem*> items;
        items.reserve(scene.Entities().size());
        for (const auto& entity : scene.Entities())
        {
            // Every object is a card, nested ones too; the tooltip says where it sits.
            auto* card = new QListWidgetItem(QString::fromStdString(entity.name), cards);
            const auto id = SceneSelectionId(scene.SceneId(), entity.entityId);
            card->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(id));
            card->setData(Qt::UserRole + 1, QString::fromStdString(entity.entityId));
            const auto icon = static_cast<int>(IconForEntity(entity));
            displayedRows.push_back({entity.entityId, entity.name, entity.parentEntityId, icon, entity.place});
            card->setData(kIconRole, icon);
            card->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
            const auto* parent = entity.parentEntityId ? scene.FindEntity(*entity.parentEntityId) : nullptr;
            card->setToolTip(!parent ? QString::fromStdString(entity.name)
                : QStringLiteral("%1 (inside %2)").arg(QString::fromStdString(entity.name),
                                                      QString::fromStdString(parent->name)));

            auto* item = new QTreeWidgetItem(QStringList{QString::fromStdString(entity.name)});
            item->setData(0, Qt::UserRole, QVariant::fromValue<qulonglong>(id));
            objectRows.emplace(id, ObjectRow{item, card});
            item->setData(0, Qt::UserRole + 1, QString::fromStdString(entity.entityId));
            item->setData(0, kIconRole, icon);
            items.emplace(entity.entityId, item);
        }
        std::array<QTreeWidgetItem*, kGroupNames.size()> groups{};
        for (const auto& entity : scene.Entities())
        {
            auto* item = items.at(entity.entityId);
            if (entity.parentEntityId && items.contains(*entity.parentEntityId))
                items.at(*entity.parentEntityId)->addChild(item);
            else if (kindGroups)
            {
                auto*& group = groups[static_cast<std::size_t>(GroupOf(entity))];
                if (!group) group = MakeGroupRow(static_cast<int>(GroupOf(entity)));
                group->addChild(item);
            }
            else tree->addTopLevelItem(item);
        }
        // The places keep their order, and all three show, empty ones too,
        // so an object can be dropped in. An older scene has every object in
        // the world until one moves.
        if (kindGroups)
            for (std::size_t group = 0; group < groups.size(); ++group)
                if (!groups[group]) groups[group] = MakeGroupRow(static_cast<int>(group));
        for (auto* group : groups)
            if (group) tree->addTopLevelItem(group);
        const QScopedValueRollback<bool> opening(openingRows, true);
        tree->expandAll();
        for (int top = 0; top < tree->topLevelItemCount(); ++top)
            if (auto* group = tree->topLevelItem(top); group->data(0, kGroupRole).isValid() &&
                shutGroups.contains(group->data(0, kGroupRole).toInt()))
                group->setExpanded(false);
        RefreshIcons();
        FitStrip();
        ApplyNetworkCost();
        if (!searchBox->text().isEmpty()) ApplySearch(searchBox->text());
        // The selected object stays selected in the new rows.
        if (selection) SyncSelection(selection->GetAll());
    }

    /// A group's heading row: small capitals, not chosen or dragged, and an
    /// object dropped on it goes to the top of the scene.
    QTreeWidgetItem* MakeGroupRow(int group)
    {
        auto* row = new QTreeWidgetItem(QStringList{QString::fromLatin1(kGroupNames[static_cast<std::size_t>(group)])});
        row->setData(0, kGroupRole, group);
        row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsDropEnabled);
        return row;
    }

    void ShowKindGroups(bool on)
    {
        kindGroups = on;
        // Grouped, the tree is drawn as the editor design does: headings with
        // their arrow on the right, no arrows of their own on the left, and
        // the chosen row marked across the whole width.
        if (!plainTreeDelegate) plainTreeDelegate = tree->itemDelegate();
        if (!groupedDelegate) groupedDelegate = new GroupedRowsDelegate(tree);
        if (plainIndentation < 0) plainIndentation = tree->indentation();
        tree->grouped = on;
        tree->setItemDelegate(on ? groupedDelegate : plainTreeDelegate);
        tree->setRootIsDecorated(!on);
        tree->setUniformRowHeights(!on);
        tree->setIndentation(on ? 16 : plainIndentation);
        tree->setProperty("sagaGrouped", on);
        tree->style()->unpolish(tree);
        tree->style()->polish(tree);
        if (!searchLens)
            searchLens = searchBox->addAction(MakeEditorIcon(EditorIcon::Search, EditorIconSurface::Theme,
                                                             EditorIconColor::Mono), QLineEdit::LeadingPosition);
        searchLens->setVisible(on);
        searchBox->setPlaceholderText(on ? QStringLiteral("Find in %1").arg(SceneTitle())
                                         : QStringLiteral("Search"));
        // The rows are made again in their new places.
        displayedRows.clear();
        Populate();
    }

    [[nodiscard]] QString SceneTitle() const
    {
        const auto* active = workspace ? workspace->ActiveScene() : nullptr;
        if (!active || active->SceneId().empty()) return QStringLiteral("the scene");
        auto title = QString::fromStdString(active->SceneId());
        title[0] = title[0].toUpper();
        return title;
    }

    // ── Local session ───────────────────────────────────────────────────────

    /// While a server Play runs: the server and each player, and whether it
    /// runs or has joined, as the editor design's Local session column.
    void BuildSessionBox(QVBoxLayout* layout)
    {
        sessionBox = new QWidget(widget);
        sessionBox->setObjectName(QStringLiteral("SagaHierarchySession"));
        auto* column = new QVBoxLayout(sessionBox);
        column->setContentsMargins(0, 2, 0, 6);
        column->setSpacing(2);
        column->addWidget(MakeKickerLabel(QStringLiteral("Local session"), sessionBox));
        sessionRows = new QVBoxLayout();
        sessionRows->setSpacing(0);
        column->addLayout(sessionRows);
        sessionBox->setVisible(false);
        layout->addWidget(sessionBox);
    }

    void AddSessionRow(EditorIcon icon, const QString& name, const QString& state, bool ready)
    {
        auto* row = new QWidget(sessionBox);
        row->setObjectName(QStringLiteral("SagaHierarchySessionRow"));
        auto* line = new QHBoxLayout(row);
        line->setContentsMargins(6, 5, 6, 5);
        line->setSpacing(8);
        auto* picture = new QLabel(row);
        picture->setPixmap(MakeEditorIcon(icon, EditorIconSurface::Theme, EditorIconColor::Category, 16).pixmap(16, 16));
        line->addWidget(picture, 0, Qt::AlignTop);
        auto* words = new QVBoxLayout();
        words->setSpacing(0);
        auto* title = new QLabel(name, row);
        title->setObjectName(QStringLiteral("SagaHierarchySessionName"));
        words->addWidget(title);
        auto* status = new QLabel(state, row);
        status->setObjectName(QStringLiteral("SagaHierarchySessionState"));
        SetStyleRole(status, "muted");
        words->addWidget(status);
        line->addLayout(words, 1);
        auto* mark = new QLabel(row);
        if (ready) mark->setPixmap(MakeEditorIcon(EditorIcon::Success).pixmap(14, 14));
        line->addWidget(mark, 0, Qt::AlignVCenter);
        sessionRows->addWidget(row);
    }

    void ShowSession(const HierarchyNetworkCostSource& source)
    {
        const bool shown = source.players > 0 && (source.playing || source.starting) && !cardView;
        // Rows are made again only when what they say changes.
        const QString key = shown ? QStringLiteral("%1/%2/%3/%4").arg(QString::fromStdString(source.playSessionId))
                                        .arg(source.playing).arg(source.players).arg(source.playersJoined)
                                  : QString();
        if (key == sessionShown) return;
        sessionShown = key;
        while (auto* old = sessionRows->takeAt(0))
        {
            delete old->widget();
            delete old;
        }
        sessionBox->setVisible(shown);
        if (!shown) return;
        for (const LocalSessionProcess& process : LocalSessionProcesses(source))
            AddSessionRow(process.server ? EditorIcon::Server : EditorIcon::Player,
                          QString::fromStdString(process.name), QString::fromStdString(process.state),
                          process.ready);
    }

    // ── Network cost ────────────────────────────────────────────────────────

    /// A line under the tree with the total and the warnings, and behind
    /// "Show more" every sender with what it sends and what to do about it.
    void BuildNetworkBox(QVBoxLayout* layout)
    {
        networkBox = new QWidget(widget);
        networkBox->setObjectName(QStringLiteral("SagaHierarchyNetwork"));
        auto* column = new QVBoxLayout(networkBox);
        column->setContentsMargins(0, 4, 0, 0);
        column->setSpacing(4);
        auto* row = new QHBoxLayout();
        row->setContentsMargins(0, 0, 0, 0);
        networkSummary = new QLabel(networkBox);
        networkSummary->setObjectName(QStringLiteral("SagaHierarchyNetworkSummary"));
        networkSummary->setWordWrap(true);
        SetStyleRole(networkSummary, "muted");
        row->addWidget(networkSummary, 1);
        networkMore = new QToolButton(networkBox);
        networkMore->setObjectName(QStringLiteral("SagaHierarchyNetworkMore"));
        networkMore->setCheckable(true);
        networkMore->setText(QStringLiteral("Show more"));
        networkMore->setToolButtonStyle(Qt::ToolButtonTextOnly);
        row->addWidget(networkMore, 0, Qt::AlignTop);
        column->addLayout(row);
        networkList = new QTreeWidget(networkBox);
        networkList->setObjectName(QStringLiteral("SagaHierarchyNetworkList"));
        networkList->setColumnCount(2);
        networkList->setHeaderHidden(true);
        networkList->setRootIsDecorated(true);
        networkList->setWordWrap(true);
        networkList->header()->setStretchLastSection(false);
        networkList->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        networkList->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        networkList->setVisible(false);
        column->addWidget(networkList);
        networkBox->setVisible(false);
        layout->addWidget(networkBox);

        QObject::connect(networkMore, &QToolButton::toggled, [this](bool open)
        {
            networkMore->setText(open ? QStringLiteral("Show less") : QStringLiteral("Show more"));
            networkList->setVisible(open);
        });
        // A row about an object selects it in the tree.
        QObject::connect(networkList, &QTreeWidget::itemClicked, [this](QTreeWidgetItem* item, int)
        {
            while (item && !item->data(0, kCostEntityRole).isValid()) item = item->parent();
            if (!item) return;
            const auto id = item->data(0, kCostEntityRole).toString().toStdString();
            if (!id.empty()) Select(id);
        });

        networkTimer = new QTimer(widget);
        networkTimer->setInterval(1000);
        QObject::connect(networkTimer, &QTimer::timeout, [this] { ReadNetworkCostNow(); });
        networkTimer->start();
    }

    void ReadNetworkCostNow()
    {
        if (!networkSource) return;
        const HierarchyNetworkCostSource source = networkSource();
        ShowSession(source);
        if (networkVisibility == NetworkCostVisibility::Off) return;
        if (source.playSessionId != networkSession)
        {
            // A new Play starts with nothing measured yet.
            networkSession = source.playSessionId;
            networkCost.reset();
        }
        bool changed = networkPlaying != source.playing;
        networkPlaying = source.playing;
        if (source.playing && !source.reports.empty())
        {
            auto view = ReadNetworkCost(source.reports);
            if (view.measured)
            {
                networkCost = std::move(view);
                changed = true;
            }
        }
        if (changed) ApplyNetworkCost();
    }

    /// Writes the cost beside each object and fills the list under the tree.
    void ApplyNetworkCost()
    {
        if (!tree || !networkBox) return;
        const bool show = networkCost && networkCost->measured && !cardView &&
            networkVisibility != NetworkCostVisibility::Off;
        const bool everySender = networkVisibility == NetworkCostVisibility::Always;
        const QIcon warning = show ? MakeEditorIcon(EditorIcon::Warning) : QIcon();
        bool anyCost = false;
        const auto items = tree->findItems("*", Qt::MatchWildcard | Qt::MatchRecursive);
        for (auto* item : items)
        {
            item->setText(1, {});
            item->setIcon(1, {});
            item->setToolTip(0, {});
            item->setToolTip(1, {});
            if (!show) continue;
            const auto found = networkCost->byEntity.find(
                item->data(0, Qt::UserRole + 1).toString().toStdString());
            if (found == networkCost->byEntity.end()) continue;
            const NetworkCostEntity& cost = found->second;
            if (!everySender && !cost.expensive) continue;
            anyCost = true;
            item->setText(1, QString::fromStdString(cost.summary));
            const QString tip = cost.expensive
                ? QString::fromStdString(cost.warning)
                : QStringLiteral("Sends %1 over the network.").arg(QString::fromStdString(cost.summary));
            item->setToolTip(0, tip);
            item->setToolTip(1, tip);
            if (cost.expensive) item->setIcon(1, warning);
        }
        tree->setColumnHidden(1, !anyCost);

        const bool boxVisible = show && (everySender || networkCost->warnings > 0);
        networkBox->setVisible(boxVisible);
        networkList->clear();
        if (!boxVisible) return;

        QString summary = QStringLiteral("%1: %2 in all")
            .arg(networkPlaying ? QStringLiteral("Network now")
                                : QStringLiteral("Network in the last Play"),
                 QString::fromStdString(FormatBytesPerSecond(networkCost->totalBytesPerSecond)));
        if (networkCost->warnings == 1) summary += QStringLiteral(", 1 thing to look at");
        else if (networkCost->warnings > 1)
            summary += QStringLiteral(", %1 things to look at").arg(networkCost->warnings);
        summary += QStringLiteral(".");
        networkSummary->setText(summary);

        int rows = 0;
        for (const NetworkCostItem& cost : networkCost->items)
        {
            if (!everySender && !cost.expensive) continue;
            if (rows++ >= kMaxCostRows) break;
            const QString name = QString::fromStdString(cost.name.empty() ? cost.sender : cost.name);
            auto* row = new QTreeWidgetItem(QStringList{
                QStringLiteral("%1 \u00b7 %2").arg(name, QString::fromStdString(cost.what)),
                QString::fromStdString(cost.summary)});
            row->setData(0, kCostEntityRole, QString::fromStdString(cost.entityId));
            row->setToolTip(0, QStringLiteral("Sent by %1").arg(QString::fromStdString(cost.sender)));
            if (cost.expensive)
            {
                row->setIcon(0, warning);
                auto* why = new QTreeWidgetItem(QStringList{QString::fromStdString(cost.warning)});
                row->addChild(why);
                for (const std::string& suggestion : cost.suggestions)
                    row->addChild(new QTreeWidgetItem(QStringList{
                        QStringLiteral("Try: %1").arg(QString::fromStdString(suggestion))}));
            }
            networkList->addTopLevelItem(row);
            if (cost.expensive) row->setExpanded(true);
        }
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
        // The strip's cards are drawn big, as the Kit's are.
        std::unordered_map<int, QIcon> big;
        for (int row = 0; row < cards->count(); ++row)
        {
            auto* card = cards->item(row);
            const QVariant icon = card->data(kIconRole);
            if (!icon.isValid()) continue;
            auto& icons = stripView ? big : drawn;
            auto [it, inserted] = icons.try_emplace(icon.toInt());
            if (inserted)
                it->second = stripView ? MakeEditorIcon(static_cast<EditorIcon>(icon.toInt()),
                                                        EditorIconSurface::Theme,
                                                        EditorIconColor::Category, 48)
                                       : MakeEditorIcon(static_cast<EditorIcon>(icon.toInt()));
            card->setIcon(it->second);
        }
    }

    void PublishSelection(QAbstractItemView* source)
    {
        if (synchronizing || !selection) return;
        const auto indexes = source->selectionModel()->selectedIndexes();
        std::unordered_set<SelectableId> pending;
        for (const auto& index : indexes)
            if (index.column() == 0) pending.insert(index.data(Qt::UserRole).toULongLong());

        // Qt can return the rows in a different order after Ctrl or Shift.
        // Keep the primary and the other surviving objects in selection order.
        std::vector<SelectableId> ids;
        ids.reserve(pending.size());
        for (const auto id : selection->GetAll())
            if (pending.erase(id)) ids.push_back(id);
        for (const auto& index : indexes)
        {
            if (index.column() != 0) continue;
            const auto id = index.data(Qt::UserRole).toULongLong();
            if (pending.erase(id)) ids.push_back(id);
        }
        if (ids == selection->GetAll()) return;
        QScopedValueRollback<QAbstractItemView*> origin(selectionSource, source);
        selection->SetSelection(std::move(ids));
    }

    void SyncSelection(const std::vector<SelectableId>& selected)
    {
        QScopedValueRollback<bool> guard(synchronizing, true);
        QItemSelection treeRows;
        QItemSelection cardRows;
        for (const auto id : selected)
        {
            const auto found = objectRows.find(id);
            if (found == objectRows.end()) continue;
            const auto& [item, card] = found->second;
            if (selectionSource != tree)
                treeRows.select(tree->indexFromItem(item, 0), tree->indexFromItem(item, 1));
            if (selectionSource != cards)
            {
                const auto index = cards->indexFromItem(card);
                cardRows.select(index, index);
            }
        }
        // Apply one batch per view. Rewriting the source would reset its Shift anchor.
        if (selectionSource != tree)
            tree->selectionModel()->select(treeRows, QItemSelectionModel::ClearAndSelect);
        if (selectionSource != cards)
            cards->selectionModel()->select(cardRows, QItemSelectionModel::ClearAndSelect);
        if (selected.empty() || selectionSource) return;
        const auto primary = objectRows.find(selected.front());
        if (primary == objectRows.end()) return;
        const auto& [item, card] = primary->second;
        if (!item->isHidden()) tree->scrollToItem(item);
        if (!card->isHidden()) cards->scrollToItem(card);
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
        // The current scene already notifies us about entity edits. A script edit
        // should not detach the scene listener or walk the entire hierarchy.
        if (observedScene && workspace && observedScene == workspace->ActiveScene() &&
            observedGeneration == workspace->Generation() &&
            sceneSubscription != SceneDocument::InvalidChangeSubscription)
        {
            PopulateScenes();
            return;
        }
        DetachScene();
        Populate();
        if (workspace && workspace->ActiveScene())
        {
            observedScene = workspace->ActiveScene();
            observedGeneration = workspace->Generation();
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

HierarchyPanel::~HierarchyPanel()
{
    m_impl->networkTimer->stop();
    m_impl->networkSource = {};
    m_impl->DetachSelection();
    m_impl->DetachWorkspace();
}

PanelId     HierarchyPanel::GetPanelId()      const { return "saga.panel.hierarchy"; }
std::string HierarchyPanel::GetTitle()        const { return "Objects"; }
QWidget*    HierarchyPanel::Widget() const noexcept { return m_impl->widget; }

void HierarchyPanel::OnInit()     { m_impl->Populate(); }
void HierarchyPanel::OnShutdown()
{
    m_impl->DetachSelection();
    m_impl->DetachWorkspace();
    m_impl->networkTimer->stop();
    m_impl->networkSource = {};
}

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

void HierarchyPanel::SetNewSceneAction(std::function<void(SceneDimension)> action)
{
    m_impl->newScene = std::move(action);
    m_impl->PopulateScenes();
}

void HierarchyPanel::SetStartSceneAction(std::function<void(const std::string&)> action)
{
    m_impl->startScene = std::move(action);
    m_impl->PopulateScenes();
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

void HierarchyPanel::SetNetworkCostSource(std::function<HierarchyNetworkCostSource()> source)
{
    m_impl->networkSource = std::move(source);
}

void HierarchyPanel::SetCardView(bool cards)
{
    if (m_impl->cardView == cards) return;
    m_impl->ShowCards(cards);
}

bool HierarchyPanel::CardView() const noexcept { return m_impl->cardView; }

void HierarchyPanel::SetStripView(bool strip)
{
    if (m_impl->stripView == strip) return;
    m_impl->ShowStrip(strip);
}

bool HierarchyPanel::StripView() const noexcept { return m_impl->stripView; }

void HierarchyPanel::SetKindGroups(bool groups)
{
    if (m_impl->kindGroups == groups) return;
    m_impl->ShowKindGroups(groups);
}

bool HierarchyPanel::KindGroups() const noexcept { return m_impl->kindGroups; }

std::optional<std::string> HierarchyPanel::ObjectAt(int globalX, int globalY) const
{
    const QPoint global(globalX, globalY);
    const auto idOf = [](const QVariant& value) -> std::optional<std::string>
    {
        const auto id = value.toString().toStdString();
        return id.empty() ? std::nullopt : std::optional<std::string>(id);
    };
    if (m_impl->cards && m_impl->cards->isVisible())
    {
        const auto at = m_impl->cards->viewport()->mapFromGlobal(global);
        if (m_impl->cards->viewport()->rect().contains(at))
            if (auto* item = m_impl->cards->itemAt(at)) return idOf(item->data(Qt::UserRole + 1));
    }
    if (m_impl->tree && m_impl->tree->isVisible())
    {
        const auto at = m_impl->tree->viewport()->mapFromGlobal(global);
        if (m_impl->tree->viewport()->rect().contains(at))
            if (auto* item = m_impl->tree->itemAt(at))
                if (!item->data(0, kGroupRole).isValid()) return idOf(item->data(0, Qt::UserRole + 1));
    }
    return std::nullopt;
}

void HierarchyPanel::SetSearchText(const std::string& text)
{
    m_impl->searchBox->setText(QString::fromStdString(text));
}

void HierarchyPanel::SetNetworkCostVisibility(NetworkCostVisibility visibility)
{
    if (m_impl->networkVisibility == visibility) return;
    m_impl->networkVisibility = visibility;
    m_impl->ApplyNetworkCost();
}

void HierarchyPanel::ShowNetworkCost(const NetworkCostView& view, bool playing)
{
    m_impl->networkCost = view;
    m_impl->networkPlaying = playing;
    m_impl->ApplyNetworkCost();
}

} // namespace SagaEditor
