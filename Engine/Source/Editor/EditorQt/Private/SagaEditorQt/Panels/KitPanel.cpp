// SPDX-License-Identifier: MPL-2.0
/// @file KitPanel.cpp
/// @brief Qt backend of the Kit. The public header lives outside UI/Qt/
///        (Panels/KitPanel.h); Qt headers are permitted only here.

#include "SagaEditor/Panels/KitPanel.h"

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/Kit/ModelFormat.h"
#include "SagaEditor/Kit/DrawingAppearance.h"
#include "SagaEditor/Kit/DrawingAssembly.h"
#include "SagaEditor/Kit/PartPicture.h"
#include "SagaEditor/Kit/SagaAssets.h"
#include "ModelPng.h"
#include "SagaEditor/Kit/Toolbox.h"
#include "SagaEditor/Kit/KitUses.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/SceneEditing/TilemapBrush.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"
#include "KitCardDelegate.h"
#include "DrawingDialog.h"
#include "AssemblyDialog.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QAction>
#include <QActionGroup>
#include <QButtonGroup>
#include <QByteArray>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QImage>
#include <QPainter>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QShortcut>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QInputDialog>
#include <QTimer>
#include <QApplication>
#include <QDrag>
#include <QMimeData>
#include <QMouseEvent>
#include <QPixmap>
#include <QPointer>
#include <QRadioButton>
#include <QStyle>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace SagaEditor
{
namespace
{
/// The tabs of the Kit. Each tab keeps its section in its tab data, so
/// the Objects tab can come and go in front of them.
enum Section : int
{
    kLibraryTab = 0, ///< Everything Saga brings, by category.
    kRecentTab = 1,  ///< What was added lately, in any project.
    kMineTab = 2,
    kProjectTab = 3,
    kTilesTab = 4, ///< Shown in a 2D scene, after the Kit tab.
};

/// A tile's card: a square of its color with a darker edge, or the part
/// icon for a tile that is not one of Saga's own.
QIcon TileCard(const TilemapTile& tile)
{
    const auto color = SagaTileColor(tile.meshAssetId);
    if (!color)
        return MakeEditorIcon(EditorIcon::Part, EditorIconSurface::Theme, EditorIconColor::Category, 48);
    QPixmap picture(48, 48);
    picture.fill(Qt::transparent);
    QPainter painter(&picture);
    const QColor fill(QRgb(0xFF000000u | *color));
    painter.setPen(QPen(fill.darker(135), 2));
    painter.setBrush(fill);
    painter.drawRect(QRectF(5, 5, 38, 38));
    // The grid tile shows its lines, as it does in the scene.
    if (tile.meshAssetId == "saga.primitive.tile-grid.mesh")
    {
        painter.setPen(QPen(fill.darker(150), 1));
        painter.drawLine(QPointF(24, 6), QPointF(24, 42));
        painter.drawLine(QPointF(6, 24), QPointF(42, 24));
    }
    return QIcon(picture);
}

constexpr int kKeyRole = Qt::UserRole + 1;

EditorIcon IconForPart(const KitItem& item)
{
    const std::string& role = item.iconRole;
    if (role == "player") return EditorIcon::Player;
    if (role == "camera") return EditorIcon::Camera;
    if (role == "light") return EditorIcon::Light;
    if (role == "coin") return EditorIcon::Success;
    if (role == "door") return EditorIcon::TriggerArea;
    if (role == "checkpoint") return EditorIcon::SpawnPoint;
    if (role == "goal") return EditorIcon::Event;
    if (role == "lava" || role == "chaser") return EditorIcon::Warning;
    if (role == "jump-pad" || role == "speed-pad") return EditorIcon::Move;
    if (role == "cube" || role == "plane") return EditorIcon::Part;
    if (!item.scripts.empty()) return EditorIcon::BlockBehavior;
    return EditorIcon::Model;
}

QString Q(const std::string& text) { return QString::fromStdString(text); }

/// What a part comes with, in one word for its card: a plain object is a
/// PART, a behavior with settings to tune says SETTINGS, and one that works
/// as it is placed is READY.
QString PartTag(const KitItem& part)
{
    if (part.scripts.empty()) return QStringLiteral("PART");
    for (const auto& object : part.objects)
    {
        const auto components = QJsonDocument::fromJson(QByteArray::fromStdString(object.componentsJson)).array();
        for (const auto& component : components)
        {
            const auto fields = component.toObject();
            if (fields.value(QStringLiteral("type")).toString() == QLatin1String("BehaviorAttachment") &&
                !fields.value(QStringLiteral("instanceConfiguration")).toObject().isEmpty())
                return QStringLiteral("SETTINGS");
        }
    }
    return QStringLiteral("READY");
}

/// Keeps the cards in one row that scrolls sideways while the Kit is a
/// strip under the scene, and lets them wrap when it is a tall column.
class KitWrapWatcher final : public QObject
{
public:
    explicit KitWrapWatcher(QListWidget* cards) : QObject(cards), cards_(cards) {}

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::Resize)
        {
            const bool wrap = cards_->height() >= 2 * KitCardDelegate::CardSize().height();
            if (cards_->isWrapping() != wrap)
            {
                cards_->setWrapping(wrap);
                cards_->setHorizontalScrollBarPolicy(wrap ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
                cards_->setVerticalScrollBarPolicy(wrap ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QListWidget* cards_;
};

/// Tells the Kit whether it is a wide strip under the scene or a tall
/// column beside it, each time its shape changes.
class KitShapeWatcher final : public QObject
{
public:
    KitShapeWatcher(QWidget* kit, std::function<void(bool tall)> shaped)
        : QObject(kit), kit_(kit), shaped_(std::move(shaped))
    {
        // The Kit starts as a column beside the scene, so a narrow left
        // side can hold it before it is first sized.
        tall_ = true;
        shaped_(true);
    }

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        // A size given before the Kit is shown is not yet its place's.
        if (event->type() == QEvent::Resize && kit_->isVisible())
        {
            const bool tall = kit_->height() > kit_->width();
            if (tall != tall_)
            {
                tall_ = tall;
                shaped_(tall);
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QWidget* kit_;
    std::function<void(bool)> shaped_;
    std::optional<bool> tall_;
};

/// A click anywhere on a choice's frame picks it, as on its round button.
class KitChoiceClicks final : public QObject
{
public:
    KitChoiceClicks(QWidget* frame, QRadioButton* choice) : QObject(frame), choice_(choice) {}

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::MouseButtonRelease && choice_->isEnabled()) choice_->setChecked(true);
        return QObject::eventFilter(watched, event);
    }

private:
    QRadioButton* choice_;
};

/// Dragging sideways on the preview picture turns the part or model.
class KitPictureTurner final : public QObject
{
public:
    KitPictureTurner(QWidget* picture, std::function<void(float degrees)> turn)
        : QObject(picture), picture_(picture), turn_(std::move(turn))
    {
        picture->setCursor(Qt::OpenHandCursor);
    }

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::MouseButtonPress)
        {
            last_ = static_cast<QMouseEvent*>(event)->position().x();
            dragging_ = true;
            picture_->setCursor(Qt::ClosedHandCursor);
        }
        else if (event->type() == QEvent::MouseMove && dragging_)
        {
            const qreal x = static_cast<QMouseEvent*>(event)->position().x();
            if (std::abs(x - last_) >= 2)
            {
                turn_(static_cast<float>(x - last_) * 1.2f);
                last_ = x;
            }
        }
        else if (event->type() == QEvent::MouseButtonRelease)
        {
            dragging_ = false;
            picture_->setCursor(Qt::OpenHandCursor);
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QWidget* picture_;
    std::function<void(float)> turn_;
    qreal last_ = 0;
    bool dragging_ = false;
};

/// Dragging a card out of the Kit: past the drag distance it calls `start`
/// with the card under the press.
class KitCardDragger final : public QObject
{
public:
    KitCardDragger(QListWidget* cards, std::function<void(QListWidgetItem*)> start)
        : QObject(cards), cards_(cards), start_(std::move(start)) {}

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::MouseButtonPress)
        {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            pressed_ = mouse->button() == Qt::LeftButton ? cards_->itemAt(mouse->position().toPoint()) : nullptr;
            from_ = mouse->position().toPoint();
        }
        else if (event->type() == QEvent::MouseMove && pressed_)
        {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->buttons().testFlag(Qt::LeftButton) &&
                (mouse->position().toPoint() - from_).manhattanLength() >= QApplication::startDragDistance())
            {
                auto* item = pressed_;
                pressed_ = nullptr;
                start_(item);
                return true;
            }
        }
        else if (event->type() == QEvent::MouseButtonRelease) pressed_ = nullptr;
        return QObject::eventFilter(watched, event);
    }

private:
    QListWidget* cards_;
    std::function<void(QListWidgetItem*)> start_;
    QListWidgetItem* pressed_ = nullptr;
    QPoint from_;
};

QIcon IconFromPicture(const SagaModelImage& picture, int side)
{
    const QImage image(picture.rgba8.data(), static_cast<int>(picture.width), static_cast<int>(picture.height),
                       static_cast<int>(picture.width) * 4, QImage::Format_RGBA8888);
    return QIcon(QPixmap::fromImage(image.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
}

/// "Arda Koyuncu  /  CC BY 4.0": who made it and its license, from the
/// source's credit line ("Saga Assets by Arda Koyuncu, licensed under ...").
std::string ShortCredit(const SagaAssetSource& source)
{
    std::string author = source.title;
    if (const auto by = source.attribution.find(" by "); by != std::string::npos)
    {
        const auto start = by + 4;
        const auto end = source.attribution.find_first_of(",(", start);
        author = source.attribution.substr(start, end == std::string::npos ? std::string::npos : end - start);
        while (!author.empty() && author.back() == ' ') author.pop_back();
    }
    std::string license = source.license;
    std::replace(license.begin(), license.end(), '-', ' ');
    return license.empty() ? author : author + "  /  " + license;
}

/// "starter-arena.door-controller" reads "door controller".
std::string BehaviorWords(const std::string& moduleId)
{
    const auto cut = moduleId.find_last_of("./");
    auto words = cut == std::string::npos ? moduleId : moduleId.substr(cut + 1);
    std::replace(words.begin(), words.end(), '-', ' ');
    std::replace(words.begin(), words.end(), '_', ' ');
    return words;
}
} // namespace

/// Up and Down in the quick insert box move through its results.
class KitQuickInsertKeys final : public QObject
{
public:
    KitQuickInsertKeys(QObject* parent, QListWidget* results) : QObject(parent), results_(results) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::KeyPress && results_)
        {
            const int key = static_cast<QKeyEvent*>(event)->key();
            if (key == Qt::Key_Down || key == Qt::Key_Up)
            {
                const int row = results_->currentRow() + (key == Qt::Key_Down ? 1 : -1);
                if (row >= 0 && row < results_->count()) results_->setCurrentRow(row);
                return true;
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QPointer<QListWidget> results_;
};

struct KitPanel::Impl
{
    QWidget* widget = nullptr;
    QLineEdit* search = nullptr;
    QTabBar* sections = nullptr;
    QComboBox* category = nullptr;
    QToolButton* filter = nullptr;
    QToolButton* sorting = nullptr;
    QAction* behaviorOnly = nullptr;
    QAction* fitsScene = nullptr;
    QAction* favoritesOnly = nullptr;
    QActionGroup* themes = nullptr;
    QMenu* themeMenu = nullptr;
    QActionGroup* sortOrders = nullptr;
    QListWidget* cards = nullptr;
    KitCardDelegate* cardDelegate = nullptr;
    QLabel* notice = nullptr;
    QToolButton* save = nullptr;
    QToolButton* drawing = nullptr;
    QToolButton* importPart = nullptr;
    std::string lastChosenPart; ///< The last part chosen in the Library or My Kit.
    /// Lives exactly as long as this Impl, so calls queued for it and its
    /// shortcuts stop with it, though the Kit's widget may outlive it.
    std::unique_ptr<QObject> lifetime = std::make_unique<QObject>();
    bool repopulateQueued = false;
    QPointer<QWidget> quickInsertOver; ///< What the quick insert opens over: the scene view.
    QToolButton* undoDelete = nullptr;
    std::filesystem::path deleted; ///< The part last deleted, in My Kit's bin.
    std::function<std::optional<KitPartDetails>(const std::string&, const KitPartDetails&,
                                                const std::vector<std::string>&)> askDetails;
    std::function<std::filesystem::path(bool, const std::string&)> askFile;
    // The asset preview: what a model is, and what choosing it does.
    QFrame* preview = nullptr;
    QLabel* previewPicture = nullptr;
    QLabel* previewTitle = nullptr;
    QLabel* previewKind = nullptr;
    QLabel* previewCredit = nullptr;
    QLabel* previewNote = nullptr;
    QFrame* newChoice = nullptr;
    QFrame* replaceChoice = nullptr;
    QRadioButton* newButton = nullptr;
    QRadioButton* replaceButton = nullptr;
    QLabel* newText = nullptr;
    QLabel* replaceText = nullptr;
    QToolButton* placeModel = nullptr;
    QToolButton* copyCanvas = nullptr;
    QWidget* drawingActions = nullptr;
    QToolButton* applyDrawing = nullptr;
    std::string previewedId;
    QLabel* previewKicker = nullptr;
    QLabel* previewUse = nullptr;
    float previewYaw = 35.0f;   ///< How the dragged preview is turned.
    bool previewTurned = false; ///< The picture was dragged: draw it, do not show the shipped one.
    QToolButton* packages = nullptr;
    QLabel* caption = nullptr;
    QFrame* divider = nullptr;
    /// True while the Kit is a tall column beside the scene.
    bool column = true;
    QStackedWidget* pages = nullptr;
    std::function<void(const std::string&)> runCommand;
    std::function<void(const std::string&, float, KitPanel::PlaceAtPoint, std::function<void()>)> beginPointing;
    std::function<void()> cancelPointing;
    std::function<std::optional<std::array<float, 3>>()> viewCentre;
    std::string pointingKey; ///< The part being placed by pointing.
    std::function<void(const std::string&, const std::string&)> paintTiles;
    std::string chosenTile; ///< The Tiles card last clicked, kept chosen.

    /// What was typed in the search box on each tab.
    std::map<int, QString> searchTexts;
    int shownSection = kLibraryTab;

    EditorDocumentWorkspace* workspace = nullptr;
    UndoRedoStack* journal = nullptr;
    SelectionManager* selection = nullptr;
    EditorDocumentWorkspace::ChangeSubscription workspaceSubscription =
        EditorDocumentWorkspace::InvalidChangeSubscription;
    SelectionSubscription selectionSubscription = kInvalidSelectionSubscription;
    bool selectionSubscribed = false;

    std::vector<KitItem> sagaItems = SagaKitItems();
    std::vector<KitItem> backpack;
    std::filesystem::path backpackFolder = DefaultBackpackFolder();
    std::optional<std::filesystem::path> assetsFolder;
    std::optional<SagaAssetCatalog> assets;
    std::string assetsProblem;
    bool assetsLoaded = false;
    std::map<std::string, QIcon> pictures; ///< Asset card pictures, by item id.
    std::map<std::string, QIcon> partPictures; ///< Part card pictures, by key and kind of scene.
    std::unique_ptr<PictureMeshes> pictureMeshes;
    std::filesystem::path picturedProject; ///< The project the meshes were read for.
    std::filesystem::path pictureContent; ///< Published by this project's viewport.
    /// The library: Saga's parts, the Saga Assets and My Kit, as one list.
    std::vector<ToolboxEntry> entries;
    std::optional<std::filesystem::path> toolboxFolder;
    ToolboxHistory history{DefaultToolboxFolder()};
    bool emptyNotice = false; ///< The notice says that nothing is shown.
    std::optional<bool> shownDimension; ///< Whether the scene the cards were made for is 2D.

    Impl()
    {
        widget = new QWidget();
        widget->setObjectName("SagaKit");
        // The tab row names the panel, so its dock shows no title bar.
        widget->setProperty("sagaNamedByOwnTabs", true);
        auto* layout = new QVBoxLayout(widget);
        layout->setContentsMargins(6, 6, 6, 6);
        layout->setSpacing(6);

        // One header row, as in the editor design: the sections as tabs,
        // what they hold, then search and Packages on the right.
        auto* top = new QHBoxLayout();
        top->setSpacing(8);
        sections = new QTabBar(widget);
        sections->setObjectName("SagaKitSections");
        sections->setDocumentMode(true);
        sections->setExpanding(false);
        // Native styles can prefer all four full labels even in a dock.
        sections->setUsesScrollButtons(true);
        sections->setElideMode(Qt::ElideRight);
        sections->setDrawBase(false);
        const auto addSection = [this](Section section, const char* title, const char* tip)
        {
            const int index = sections->addTab(QString::fromLatin1(title));
            sections->setTabData(index, static_cast<int>(section));
            sections->setTabToolTip(index, QString::fromLatin1(tip));
        };
        addSection(kLibraryTab, "Library",
                   "Everything Saga brings: parts with their behavior, models, characters and pictures. "
                   "Click a part to place it, double-click to add it.");
        addSection(kMineTab, "My Kit", "Parts you saved. They are here in every project.");
        addSection(kRecentTab, "Recent", "What you added lately, in any project.");
        addSection(kProjectTab, "In this project",
                   "What this scene uses from the Kit, and the models this project keeps. "
                   "Select every copy, update or replace them, or take out what nothing uses.");
        top->addWidget(sections);
        divider = new QFrame(widget);
        SetStyleRole(divider, "kitDivider");
        divider->setFixedSize(1, 18);
        top->addWidget(divider);
        caption = new QLabel(widget);
        caption->setObjectName("SagaKitCaption");
        SetStyleRole(caption, "muted");
        // The caption gives way first when the strip gets narrow.
        caption->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        caption->setMinimumWidth(0);
        top->addWidget(caption, 1);
        category = new QComboBox(widget);
        category->setObjectName("SagaKitCategory");
        category->setToolTip("Show one category, or the Library's first page");
        category->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        category->setMinimumContentsLength(9);
        top->addWidget(category);
        filter = new QToolButton(widget);
        filter->setObjectName("SagaKitFilter");
        filter->setText("Filter");
        filter->setToolTip("Keep only some of the Library: parts with a behavior, what fits this scene, "
                           "your favorites or one theme");
        filter->setPopupMode(QToolButton::InstantPopup);
        auto* filters = new QMenu(filter);
        filters->setObjectName("SagaKitFilterMenu");
        fitsScene = filters->addAction("Only what fits this scene");
        fitsScene->setObjectName("SagaKitFitsScene");
        fitsScene->setCheckable(true);
        fitsScene->setChecked(true);
        fitsScene->setToolTip("A 3D scene shows models, a 2D scene shows pictures");
        behaviorOnly = filters->addAction("Only parts with a behavior");
        behaviorOnly->setObjectName("SagaKitBehaviorOnly");
        behaviorOnly->setCheckable(true);
        favoritesOnly = filters->addAction("Only my favorites");
        favoritesOnly->setObjectName("SagaKitFavoritesOnly");
        favoritesOnly->setCheckable(true);
        filters->addSeparator();
        themeMenu = filters->addMenu("Theme");
        themeMenu->setObjectName("SagaKitThemeMenu");
        themes = new QActionGroup(themeMenu);
        themes->setExclusive(true);
        filter->setMenu(filters);
        top->addWidget(filter);
        sorting = new QToolButton(widget);
        sorting->setObjectName("SagaKitSort");
        sorting->setText("Sort");
        sorting->setToolTip("The order of the cards");
        sorting->setPopupMode(QToolButton::InstantPopup);
        auto* sorts = new QMenu(sorting);
        sorts->setObjectName("SagaKitSortMenu");
        sortOrders = new QActionGroup(sorts);
        sortOrders->setExclusive(true);
        for (const auto& [title, order] : {std::pair{"Recommended", ToolboxSort::Recommended},
                                           std::pair{"Name, A to Z", ToolboxSort::Name},
                                           std::pair{"Used lately first", ToolboxSort::RecentlyUsed}})
        {
            auto* action = sorts->addAction(QString::fromLatin1(title));
            action->setCheckable(true);
            action->setData(static_cast<int>(order));
            action->setChecked(order == ToolboxSort::Recommended);
            sortOrders->addAction(action);
        }
        sorting->setMenu(sorts);
        top->addWidget(sorting);
        drawing = new QToolButton(widget);
        drawing->setObjectName("SagaKitNewDrawing");
        drawing->setText("Canvas");
        drawing->setToolTip("Open Saga Canvas to paint in 2D or build in 3D.");
        drawing->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        BindThemedIcon(drawing, [this](const QIcon& icon) { drawing->setIcon(icon); }, EditorIcon::Add,
                       EditorIconSurface::Theme, EditorIconColor::Mono);
        auto* drawingMenu = new QMenu(drawing);
        drawing->setMenu(drawingMenu);
        drawing->setPopupMode(QToolButton::MenuButtonPopup);
        drawingMenu->addAction("Paint in 2D", [this] { EditDrawing({}, DrawingDialog::Start::Paint); });
        drawingMenu->addAction("Build in 3D", [this] { EditDrawing({}, DrawingDialog::Start::Model); })
            ->setObjectName("SagaKitBuild3D");
        top->addWidget(drawing);
        save = new QToolButton(widget);
        save->setObjectName("SagaKitSave");
        save->setText("Save selected to My Kit");
        save->setToolTip("Keep selected objects at the same level, their children and their C# files as a part "
                         "you can add to any project.");
        save->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        BindThemedIcon(save, [this](const QIcon& icon) { save->setIcon(icon); }, EditorIcon::Save,
                       EditorIconSurface::Theme, EditorIconColor::Mono);
        top->addWidget(save);
        importPart = new QToolButton(widget);
        importPart->setObjectName("SagaKitImport");
        importPart->setText("Import");
        importPart->setToolTip("Add a part someone shared as a .sagapart file to My Kit");
        importPart->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        BindThemedIcon(importPart, [this](const QIcon& icon) { importPart->setIcon(icon); }, EditorIcon::Import,
                       EditorIconSurface::Theme, EditorIconColor::Mono);
        top->addWidget(importPart);
        search = new QLineEdit(widget);
        search->setObjectName("SagaKitSearch");
        search->setPlaceholderText("Search the Library");
        search->setClearButtonEnabled(true);
        search->setMinimumWidth(130);
        search->setMaximumWidth(220);
        auto* lens = search->addAction(QIcon(), QLineEdit::LeadingPosition);
        BindThemedIcon(search, [lens](const QIcon& icon) { lens->setIcon(icon); }, EditorIcon::Search,
                       EditorIconSurface::Theme, EditorIconColor::Mono);
        top->addWidget(search, 1);
        packages = new QToolButton(widget);
        packages->setObjectName("SagaKitPackages");
        packages->setText("Packages");
        packages->setToolTip("Add blocks and parts from packages");
        packages->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        BindThemedIcon(packages, [this](const QIcon& icon) { packages->setIcon(icon); },
                       EditorIcon::Package, EditorIconSurface::Theme, EditorIconColor::Category);
        top->addWidget(packages);
        layout->addLayout(top);
        // In a column the search, the asset kind and the buttons get a row
        // of their own under the sections.
        auto* findRow = new QHBoxLayout();
        findRow->setSpacing(8);
        layout->addLayout(findRow);
        // ... and the category, Filter and Sort a row under the search.
        auto* browseRow = new QHBoxLayout();
        browseRow->setSpacing(8);
        layout->addLayout(browseRow);

        pages = new QStackedWidget(widget);
        pages->setObjectName("SagaKitPages");
        cards = new QListWidget(pages);
        cards->setObjectName("SagaKitCards");
        cards->setViewMode(QListWidget::IconMode);
        cardDelegate = new KitCardDelegate(cards);
        cards->setItemDelegate(cardDelegate);
        // Cards and shelf headings differ in size, so the cards take the
        // delegate's sizes and no grid.
        cards->setIconSize(QSize(36, 36));
        cards->setResizeMode(QListWidget::Adjust);
        cards->setMovement(QListWidget::Static);
        cards->setSpacing(0);
        cards->setMouseTracking(true);
        cards->setFrameShape(QFrame::NoFrame);
        cards->setSelectionMode(QAbstractItemView::SingleSelection);
        cards->setContextMenuPolicy(Qt::CustomContextMenu);
        // Under the scene the Kit is one row of cards that scrolls sideways;
        // in a tall column the cards wrap.
        cards->setFlow(QListView::LeftToRight);
        cards->installEventFilter(new KitWrapWatcher(cards));
        cards->viewport()->installEventFilter(new KitCardDragger(cards, [this](QListWidgetItem* item) { Drag(item); }));
        pages->addWidget(cards);
        auto* body = new QBoxLayout(QBoxLayout::LeftToRight);
        body->setSpacing(12);
        body->addWidget(pages, 1);
        auto* parts = BuildPreview();
        body->addWidget(preview);
        layout->addLayout(body, 1);
        // Under the scene the Kit is a wide strip: one header row, and the
        // asset preview beside the cards in three columns. In a tall column
        // the header keeps Draw readable beside the compact buttons and
        // the preview stands under the cards, one part above the next, so
        // the Kit fits beside the scene, as in the editor design.
        widget->installEventFilter(new KitShapeWatcher(widget,
            [this, top, findRow, browseRow, body, parts](bool tall)
            {
                // Three narrow cards to a row in the column, the wide ones in the strip.
                cardDelegate->SetCompact(tall);
                cards->doItemsLayout();
                body->setDirection(tall ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
                parts->setDirection(tall ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
                for (QWidget* item : std::initializer_list<QWidget*>{category, filter, sorting, drawing,
                                                                     save, importPart, search, packages})
                {
                    top->removeWidget(item);
                    findRow->removeWidget(item);
                    browseRow->removeWidget(item);
                    const bool browsing = item == category || item == filter || item == sorting;
                    QBoxLayout* row = !tall ? top : browsing ? browseRow : findRow;
                    row->addWidget(item, item == search || (tall && item == category) ? 1 : 0);
                }
                // In a column the tabs own their row and scroll inside
                // it instead of making the dock as wide as all labels.
                sections->setSizePolicy(tall ? QSizePolicy::Ignored : QSizePolicy::Preferred,
                                        QSizePolicy::Fixed);
                top->setStretchFactor(sections, tall ? 1 : 0);
                category->setMinimumContentsLength(tall ? 5 : 9);
                category->setSizePolicy(tall ? QSizePolicy::Ignored : QSizePolicy::Preferred,
                                        QSizePolicy::Fixed);
                category->setMinimumWidth(tall ? 68 : 0);
                findRow->setSpacing(tall ? 4 : 8);
                search->setMinimumWidth(tall ? 84 : 130);
                search->setMaximumWidth(tall ? QWIDGETSIZE_MAX : 220);
                column = tall;
                divider->setVisible(!tall);
                caption->setVisible(!tall);
                drawing->setToolButtonStyle(tall ? Qt::ToolButtonTextOnly : Qt::ToolButtonTextBesideIcon);
                for (QToolButton* button : {save, importPart, packages})
                    button->setToolButtonStyle(tall ? Qt::ToolButtonIconOnly
                                                    : Qt::ToolButtonTextBesideIcon);
            }));

        notice = new QLabel(widget);
        notice->setObjectName("SagaKitNotice");
        notice->setWordWrap(true);
        notice->setTextInteractionFlags(Qt::TextSelectableByMouse);
        notice->setVisible(false);
        layout->addWidget(notice);
        undoDelete = new QToolButton(widget);
        undoDelete->setObjectName("SagaKitUndoDelete");
        undoDelete->setText("Bring it back");
        undoDelete->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        BindThemedIcon(undoDelete, [this](const QIcon& icon) { undoDelete->setIcon(icon); }, EditorIcon::Undo,
                       EditorIconSurface::Theme, EditorIconColor::Mono);
        undoDelete->setVisible(false);
        layout->addWidget(undoDelete, 0, Qt::AlignLeft);
        QObject::connect(undoDelete, &QToolButton::clicked, [this] { BringBackDeleted(); });
        QObject::connect(importPart, &QToolButton::clicked, [this] { ImportPart(); });
        // "/" anywhere in the editor but a text box opens the quick insert.
        auto* slash = new QShortcut(QKeySequence(QStringLiteral("/")), widget);
        slash->setContext(Qt::ApplicationShortcut);
        QObject::connect(slash, &QShortcut::activated, lifetime.get(), [this] { OpenQuickInsert(quickInsertOver); });


        QObject::connect(search, &QLineEdit::textChanged, [this] { Populate(); });
        QObject::connect(sections, &QTabBar::currentChanged, [this] { SwitchSection(); });
        QObject::connect(category, &QComboBox::currentIndexChanged, [this] { Populate(); });
        for (QAction* action : {fitsScene, behaviorOnly, favoritesOnly})
            QObject::connect(action, &QAction::toggled, [this] { Populate(); });
        QObject::connect(themes, &QActionGroup::triggered, [this] { Populate(); });
        QObject::connect(sortOrders, &QActionGroup::triggered, [this] { Populate(); });
        QObject::connect(cards, &QListWidget::itemActivated,
                         [this](QListWidgetItem* item) { Use(item->data(kKeyRole).toString().toStdString()); });
        QObject::connect(cards, &QListWidget::itemClicked,
                         [this](QListWidgetItem* item) { Point(item->data(kKeyRole).toString().toStdString()); });
        QObject::connect(cards, &QListWidget::customContextMenuRequested, [this](const QPoint& at)
        {
            auto* item = cards->itemAt(at);
            if (!item) return;
            ShowMenu(item->data(kKeyRole).toString().toStdString(), cards->viewport()->mapToGlobal(at));
        });
        QObject::connect(cards, &QListWidget::currentItemChanged, preview, [this]
        {
            // The last part chosen in the Library or My Kit is what copies can be replaced with.
            if (cards->currentItem() && (Current() == kLibraryTab || Current() == kMineTab))
            {
                const auto key = cards->currentItem()->data(kKeyRole).toString().toStdString();
                if (FindPart(key)) lastChosenPart = key;
            }
            UpdateSave();
        });
        QObject::connect(placeModel, &QToolButton::clicked, [this] { UseModel(); });
        QObject::connect(save, &QToolButton::clicked, [this] { SaveSelected(); });
        QObject::connect(drawing, &QToolButton::clicked, widget,
                         [this] { EditDrawing({}, DrawingDialog::Start::Paint); });
        QObject::connect(packages, &QToolButton::clicked, [this]
        { if (runCommand) runCommand("saga.command.view.packages"); });
        BindThemedIcon(cards, [this](const QIcon&) { Populate(); }, EditorIcon::Part);
    }

    ~Impl()
    {
        // Nothing queued for this Impl runs once it is gone.
        lifetime.reset();
        if (quickInsert) quickInsert->close();
        Detach();
    }

    // ─── Asset preview ───────────────────────────────────────────────────────

    QFrame* MakeChoice(const char* name, QRadioButton*& button, QLabel*& text)
    {
        auto* frame = new QFrame(preview);
        frame->setObjectName(QStringLiteral("SagaKitPreviewChoice"));
        auto* rows = new QVBoxLayout(frame);
        rows->setContentsMargins(10, 8, 10, 8);
        rows->setSpacing(2);
        button = new QRadioButton(frame);
        button->setObjectName(QString::fromLatin1(name));
        rows->addWidget(button);
        text = new QLabel(frame);
        text->setObjectName(QString::fromLatin1(name) + QStringLiteral("Text"));
        SetStyleRole(text, "muted");
        text->setWordWrap(true);
        text->setContentsMargins(22, 0, 0, 0);
        rows->addWidget(text);
        frame->installEventFilter(new KitChoiceClicks(frame, button));
        text->installEventFilter(new KitChoiceClicks(text, button));
        QObject::connect(button, &QRadioButton::toggled, frame, [this] { UpdatePreview(); });
        return frame;
    }

    /// Builds the preview and returns the layout that holds its three parts.
    QBoxLayout* BuildPreview()
    {
        preview = new QFrame(widget);
        preview->setObjectName("SagaKitAssetPreview");
        preview->setVisible(false);
        auto* parts = new QBoxLayout(QBoxLayout::LeftToRight, preview);
        parts->setContentsMargins(12, 0, 0, 0);
        parts->setSpacing(14);

        previewPicture = new QLabel(preview);
        previewPicture->setObjectName("SagaKitPreviewPicture");
        previewPicture->setAlignment(Qt::AlignCenter);
        previewPicture->setFixedSize(132, 132);
        previewPicture->setToolTip("Drag to turn it");
        previewPicture->installEventFilter(new KitPictureTurner(previewPicture, [this](float degrees)
        {
            previewYaw += degrees;
            previewTurned = true;
            DrawTurnedPreview();
        }));
        parts->addWidget(previewPicture, 0, Qt::AlignTop);

        auto* about = new QVBoxLayout();
        about->setSpacing(4);
        previewKicker = MakeKickerLabel("Asset preview", preview);
        about->addWidget(previewKicker);
        previewTitle = new QLabel(preview);
        previewTitle->setObjectName("SagaKitPreviewTitle");
        about->addWidget(previewTitle);
        previewKind = new QLabel(preview);
        previewKind->setObjectName("SagaKitPreviewKind");
        SetStyleRole(previewKind, "muted");
        previewKind->setWordWrap(true);
        about->addWidget(previewKind);
        about->addStretch(1);
        previewCredit = new QLabel(preview);
        previewCredit->setObjectName("SagaKitPreviewCredit");
        SetStyleRole(previewCredit, "muted");
        previewCredit->setWordWrap(true);
        previewCredit->setTextInteractionFlags(Qt::TextSelectableByMouse);
        about->addWidget(previewCredit);
        auto* aboutBox = new QWidget(preview);
        aboutBox->setLayout(about);
        aboutBox->setFixedWidth(180);
        about->setContentsMargins(0, 0, 0, 0);
        parts->addWidget(aboutBox);

        auto* use = new QVBoxLayout();
        use->setContentsMargins(0, 0, 0, 0);
        use->setSpacing(6);
        previewUse = new QLabel("Use this model", preview);
        previewUse->setObjectName("SagaKitPreviewUse");
        use->addWidget(previewUse);
        newChoice = MakeChoice("SagaKitPreviewNew", newButton, newText);
        use->addWidget(newChoice);
        replaceChoice = MakeChoice("SagaKitPreviewReplace", replaceButton, replaceText);
        use->addWidget(replaceChoice);
        // The two choices sit in frames of their own, so a group keeps one picked.
        auto* choices = new QButtonGroup(preview);
        choices->addButton(newButton);
        choices->addButton(replaceButton);
        newButton->setChecked(true);
        previewNote = new QLabel(preview);
        previewNote->setObjectName("SagaKitPreviewNote");
        SetStyleRole(previewNote, "muted");
        previewNote->setWordWrap(true);
        use->addWidget(previewNote);
        placeModel = new QToolButton(preview);
        placeModel->setObjectName("SagaKitPlaceModel");
        placeModel->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        placeModel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        SetButtonKind(placeModel, "primary");
        BindThemedIcon(placeModel, [this](const QIcon& icon) { placeModel->setIcon(icon); }, EditorIcon::Add,
                       EditorIconSurface::Inverse, EditorIconColor::Mono);
        use->addWidget(placeModel);
        copyCanvas = new QToolButton(preview);
        copyCanvas->setObjectName("SagaKitCopyCanvas");
        copyCanvas->setText("Add independent copy");
        copyCanvas->setToolButtonStyle(Qt::ToolButtonTextOnly);
        copyCanvas->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        copyCanvas->setToolTip("Add an independent copy, or use the arrow to apply or attach it to the selection.");
        copyCanvas->setPopupMode(QToolButton::MenuButtonPopup);
        auto* copyOptions = new QMenu(copyCanvas);
        copyOptions->setObjectName("SagaKitCopyCanvasOptions");
        copyOptions->setToolTipsVisible(true);
        copyCanvas->setMenu(copyOptions);
        QObject::connect(copyOptions, &QMenu::aboutToShow, preview, [this, copyOptions]
        {
            copyOptions->clear();
            if (const auto* part = CurrentPart(); part && CanCopyKitCanvas(*part))
                AddCanvasActions(*copyOptions, part->key, part);
            if (copyOptions->isEmpty())
                copyOptions->addAction("Select one object in the scene first")->setEnabled(false);
        });
        copyCanvas->hide();
        QObject::connect(copyCanvas, &QToolButton::clicked, preview, [this]
        {
            if (const auto* part = CurrentPart()) AddCanvasCopy(part->key);
        });
        use->addWidget(copyCanvas);
        drawingActions = new QWidget(preview);
        drawingActions->setObjectName("SagaKitDrawingActions");
        auto* shortcuts = new QHBoxLayout(drawingActions);
        shortcuts->setContentsMargins(0, 0, 0, 0);
        auto* edit = new QToolButton(drawingActions);
        edit->setObjectName("SagaKitOpenCanvas");
        edit->setText("Edit drawing");
        edit->setToolTip("Open this drawing in Canvas. A drawing in use opens as a copy.");
        edit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        QObject::connect(edit, &QToolButton::clicked, preview, [this]
        {
            const auto id = ProjectDrawingId();
            if (!id.empty()) Use("model/" + id);
        });
        shortcuts->addWidget(edit);
        applyDrawing = new QToolButton(drawingActions);
        applyDrawing->setObjectName("SagaKitUseCanvas");
        applyDrawing->setText("Use on...");
        applyDrawing->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        applyDrawing->setPopupMode(QToolButton::InstantPopup);
        auto* targets = new QMenu(applyDrawing);
        applyDrawing->setMenu(targets);
        QObject::connect(targets, &QMenu::aboutToShow, preview, [this, targets]
        {
            targets->clear();
            const auto id = ProjectDrawingId();
            if (!id.empty()) AddCanvasActions(*targets, "model/" + id, nullptr);
            if (targets->isEmpty())
                targets->addAction("Choose an object with a visible part")->setEnabled(false);
        });
        shortcuts->addWidget(applyDrawing);
        drawingActions->hide();
        use->addWidget(drawingActions);
        use->addStretch(1);
        auto* useBox = new QWidget(preview);
        useBox->setLayout(use);
        useBox->setFixedWidth(260);
        parts->addWidget(useBox);
        return parts;
    }

    /// The object a model can give its look to: the selected one, in a 3D
    /// scene, when it already shows a model or shape.
    const SceneEntityReadModel* LookTarget() const
    {
        const auto* scene = workspace ? workspace->ActiveScene() : nullptr;
        if (!scene || scene->Dimension() != SceneDimension::ThreeD) return nullptr;
        const auto id = SelectedEntity();
        const auto* entity = id.empty() ? nullptr : scene->FindEntity(id);
        if (!entity) return nullptr;
        for (const auto& component : entity->components)
            if (component.type == "MeshRenderer") return entity;
        return nullptr;
    }

    static std::string Named(const SceneEntityReadModel& entity)
    {
        return entity.name.empty() ? entity.entityId : entity.name;
    }

    /// "Keep its door controller behavior." from the object's behaviors.
    static std::string KeepsText(const SceneEntityReadModel& entity)
    {
        std::vector<std::string> behaviors;
        for (const auto& component : entity.components)
        {
            if (component.type != "BehaviorAttachment") continue;
            // Canonical properties are compact JSON: "behaviorModuleId":"...".
            const std::string key = "\"behaviorModuleId\":\"";
            const auto& text = component.canonicalProperties;
            const auto start = text.find(key);
            const auto end = start == std::string::npos ? start : text.find('"', start + key.size());
            behaviors.push_back(end == std::string::npos ? std::string{}
                                : BehaviorWords(text.substr(start + key.size(), end - start - key.size())));
        }
        if (behaviors.empty()) return "Keep its place and size.";
        if (behaviors.size() == 1 && !behaviors.front().empty())
            return "Keep its " + behaviors.front() + " behavior.";
        return "Keep its " + std::to_string(behaviors.size()) + " behaviors.";
    }

    /// The preview drawn at its dragged turn.
    void DrawTurnedPreview()
    {
        PictureView view{static_cast<int>(previewPicture->width() - 12), previewYaw};
        std::optional<SagaModelImage> picture;
        if (const auto id = ProjectDrawingId(); !id.empty())
        {
            KitItem model;
            model.objects.push_back({id, R"([{"type":"MeshRenderer","meshAssetId":")" +
                id + R"(.mesh"}])", std::nullopt});
            picture = RenderPartPicture(model, Meshes(), view);
        }
        else if (const auto* part = CurrentPart())
        {
            view.tint = part->cardTint;
            picture = RenderPartPicture(PictureOf(*part), Meshes(), view);
        }
        else if (const auto* item = CurrentModel())
        {
            KitItem model;
            model.objects.push_back({item->title,
                R"([{"type":"MeshRenderer","meshAssetId":")" + item->id + R"(.mesh"}])", std::nullopt});
            picture = RenderPartPicture(model, Meshes(), view);
        }
        if (picture) previewPicture->setPixmap(IconFromPicture(*picture, view.size).pixmap(view.size, view.size));
    }

    void UpdatePartPreview(const KitItem& part)
    {
        preview->setVisible(true);
        previewKicker->setText(QStringLiteral("PART PREVIEW"));
        previewUse->setText(QStringLiteral("Use this part"));
        newChoice->setVisible(false);
        replaceChoice->setVisible(false);
        if (previewedId != "part:" + part.key)
        {
            previewedId = "part:" + part.key;
            copyCanvas->setVisible(CanCopyKitCanvas(part));
            previewYaw = 35.0f;
            previewTurned = false;
            const int side = previewPicture->width() - 12;
            const auto* look = LookOf(part);
            QPixmap shipped;
            if (look && !look->models.front().preview.empty() &&
                shipped.load(QString::fromStdWString((Assets()->root / look->models.front().preview).wstring())))
                previewPicture->setPixmap(shipped.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            else if (const auto picture = RenderPartPicture(PictureOf(part), Meshes(), PictureView{side, 35.0f, 24.0f, true, part.cardTint}))
                previewPicture->setPixmap(IconFromPicture(*picture, side).pixmap(side, side));
            else
                previewPicture->setPixmap(PartIcon(part).pixmap(48, 48));
            previewTitle->setText(Q(part.displayName));
            QStringList kind;
            kind << (part.section == KitSection::Mine ? QStringLiteral("My Kit")
                     : part.scripts.empty()          ? QStringLiteral("Part")
                                                     : QStringLiteral("Part with a behavior"));
            if (part.objects.size() > 1) kind << QString::number(part.objects.size()) + " objects";
            if (look) kind << Q("looks like " + look->title);
            previewKind->setText(kind.join(QStringLiteral("  /  ")));
            QStringList files;
            for (const auto& script : part.scripts) files << Q(script.fileName);
            previewCredit->setText(files.isEmpty() ? QString() : QStringLiteral("C#: ") + files.join(", "));
            previewCredit->setToolTip(files.isEmpty() ? QString()
                : QStringLiteral("These files go into your project, where you can read and change them."));
        }
        const bool scene = workspace && workspace->ActiveScene() && journal;
        previewNote->setText(Q(part.description.empty() ? part.tagline : part.description));
        previewNote->setVisible(!previewNote->text().isEmpty());
        placeModel->setText(Q("Place " + part.displayName));
        placeModel->setEnabled(scene);
        copyCanvas->setEnabled(scene);
    }

    std::string ProjectDrawingId() const
    {
        if (Current() != kProjectTab || !cards->currentItem()) return {};
        const auto key = cards->currentItem()->data(kKeyRole).toString().toStdString();
        if (!key.starts_with("model/drawing.")) return {};
        const auto id = key.substr(6);
        return EditorDocumentWorkspace::IsStaticModelId(id) ? id : std::string{};
    }

    void ShowDrawingPreview(const std::string& id)
    {
        preview->show();
        previewKicker->setText("CANVAS");
        previewUse->setText("Use this drawing");
        previewTitle->setText(Q(id.substr(8)));
        previewKind->setText("Project drawing");
        previewCredit->clear();
        previewCredit->setToolTip({});
        previewNote->hide();
        newChoice->hide();
        replaceChoice->hide();
        copyCanvas->hide();
        drawingActions->show();
        const bool scene = workspace && workspace->ActiveScene() && journal;
        drawingActions->setEnabled(workspace && workspace->IsOpen());
        placeModel->setText("Add to scene");
        placeModel->setEnabled(scene);
        const bool selected = scene && selection && selection->Count() == 1 && !SelectedEntity().empty();
        applyDrawing->setEnabled(selected);
        applyDrawing->setToolTip(selected ? "Change only the selected object's appearance"
                                          : "Select one scene object to use this drawing on it");
        if (previewedId != "model/" + id)
        {
            previewedId = "model/" + id;
            previewYaw = 35.0f;
            previewTurned = false;
            const int side = previewPicture->width() - 12;
            previewPicture->setPixmap(cards->currentItem()->icon().pixmap(side, side));
            DrawTurnedPreview();
        }
    }

    void UpdatePreview()
    {
        if (drawingActions)
        {
            const auto id = ProjectDrawingId();
            if (!id.empty()) { ShowDrawingPreview(id); return; }
            drawingActions->hide();
        }
        const auto* item = CurrentModel();
        if (!item)
        {
            if (const auto* part = CurrentPart())
            {
                UpdatePartPreview(*part);
                return;
            }
        }
        preview->setVisible(item != nullptr);
        if (!item) return;
        if (copyCanvas) copyCanvas->hide();
        previewKicker->setText(QStringLiteral("ASSET PREVIEW"));
        previewUse->setText(QStringLiteral("Use this model"));
        newChoice->setVisible(true);
        replaceChoice->setVisible(true);
        const auto* catalog = Assets();
        if (previewedId != item->id)
        {
            previewedId = item->id;
            previewYaw = 35.0f;
            previewTurned = false;
            QPixmap picture;
            const auto& model = item->models.front();
            if (!model.preview.empty() && picture.load(QString::fromStdWString((catalog->root / model.preview).wstring())))
                previewPicture->setPixmap(picture.scaled(previewPicture->size() - QSize(12, 12),
                                                         Qt::KeepAspectRatio, Qt::SmoothTransformation));
            else previewPicture->setPixmap(MakeEditorIcon(EditorIcon::Model, EditorIconSurface::Theme,
                                                          EditorIconColor::Category, 48).pixmap(48, 48));
            previewTitle->setText(Q(item->title));
            const auto* source = catalog->Source(item->source);
            previewKind->setText((source ? Q(source->title) + QStringLiteral("  /  ") : QString()) +
                                 QStringLiteral("3D model"));
            previewCredit->setText(source ? Q(ShortCredit(*source)) : QString());
            previewCredit->setToolTip(source ? Q("Keep this credit with your game: " + source->attribution)
                                             : QString());
        }

        const auto* scene = workspace ? workspace->ActiveScene() : nullptr;
        const bool threeD = scene && scene->Dimension() == SceneDimension::ThreeD && journal;
        const auto* target = LookTarget();
        newButton->setText(QStringLiteral("Add a new object"));
        newText->setText(Q("Place a new " + item->title + " with no behavior."));
        newText->setToolTip(QStringLiteral("It starts in the middle of the scene. Move it from there."));
        newButton->setEnabled(threeD);
        replaceButton->setEnabled(target != nullptr);
        if (target)
        {
            replaceButton->setText(Q("Replace " + Named(*target) + "'s appearance"));
            replaceText->setText(Q(KeepsText(*target)));
        }
        else
        {
            replaceButton->setText(QStringLiteral("Replace an object's appearance"));
            replaceText->setText(QStringLiteral("Select an object in the scene first."));
            if (replaceButton->isChecked())
            {
                const QSignalBlocker keepNew(newButton);
                const QSignalBlocker keepReplace(replaceButton);
                newButton->setChecked(true);
            }
        }
        const bool replacing = target && replaceButton->isChecked();
        for (auto* choice : {newChoice, replaceChoice})
        {
            const bool chosen = threeD && (choice == replaceChoice ? replacing : !replacing);
            if (choice->property("chosen").toBool() == chosen) continue;
            choice->setProperty("chosen", chosen);
            choice->style()->unpolish(choice);
            choice->style()->polish(choice);
        }
        placeModel->setText(replacing ? Q("Change " + Named(*target) + "'s appearance")
                                      : Q("Place " + item->title));
        placeModel->setEnabled(threeD);
        previewNote->setText(threeD ? QString()
                                    : QStringLiteral("Open a 3D scene to use a model. A 2D scene uses pictures."));
        previewNote->setVisible(!threeD);
    }

    void UseModel()
    {
        if (const auto id = ProjectDrawingId(); !id.empty())
        {
            AddDrawing(id);
            return;
        }
        if (const auto* part = CurrentModel() ? nullptr : CurrentPart())
        {
            const auto key = part->key;
            if (beginPointing) Point(key);
            else Place(key);
            return;
        }
        const auto* item = CurrentModel();
        if (!item) return;
        const auto* target = LookTarget();
        if (!target || !replaceButton->isChecked())
        {
            AddModel(item->id);
            return;
        }
        const auto placed = ReplaceSagaModelAppearance(*workspace, *journal, *Assets(), *item,
                                                       target->entityId, DecodeModelPng);
        if (placed.entityId) Used("asset/" + item->id);
        ShowNotice(placed.entityId ? placed.note : placed.failure);
    }

    // ─── Sections ────────────────────────────────────────────────────────────

    [[nodiscard]] int Current() const
    {
        const int index = sections->currentIndex();
        return index < 0 ? kLibraryTab : sections->tabData(index).toInt();
    }

    void Show(Section section)
    {
        for (int index = 0; index < sections->count(); ++index)
            if (sections->tabData(index).toInt() == section) sections->setCurrentIndex(index);
    }

    /// Each tab keeps its own search, so "Find in scene" never filters the Kit.
    void SwitchSection()
    {
        const int section = Current();
        if (section != shownSection)
        {
            searchTexts[shownSection] = search->text();
            shownSection = section;
            const QSignalBlocker blocker(search);
            search->setText(searchTexts[section]);
        }
        Populate();
    }

    /// The Tiles tab comes after the Kit tab while the open scene is 2D.
    void SyncTilesTab()
    {
        const auto* scene = workspace ? workspace->ActiveScene() : nullptr;
        const bool on = scene && scene->Dimension() == SceneDimension::TwoD;
        int at = -1, kit = -1;
        for (int index = 0; index < sections->count(); ++index)
        {
            if (sections->tabData(index).toInt() == kTilesTab) at = index;
            if (sections->tabData(index).toInt() == kLibraryTab) kit = index;
        }
        if (on == (at >= 0)) return;
        if (on)
        {
            const QSignalBlocker blocker(sections);
            const int index = sections->insertTab(kit + 1, "Tiles");
            sections->setTabData(index, static_cast<int>(kTilesTab));
            sections->setTabToolTip(index, "Tiles to paint on this 2D scene. Click one, then click or drag in the scene.");
        }
        else
        {
            // Leaving the tab shows the Kit; the tab shown otherwise stays as it is.
            if (Current() == kTilesTab) Show(kLibraryTab);
            const QSignalBlocker blocker(sections);
            sections->removeTab(at);
            chosenTile.clear();
        }
    }

    void WorkspaceChanged()
    {
        const bool changedProject = ProjectRoot() != picturedProject;
        if (changedProject)
        {
            picturedProject = ProjectRoot();
            pictureContent.clear();
            pictureMeshes.reset();
            partPictures.clear();
            previewedId.clear();
        }
        SyncTilesTab();
        // The Library shows what fits the scene, so a scene that turns 2D or
        // 3D, or another scene, changes the cards.
        const auto dimension = SceneIsTwoDimensional();
        const bool otherKind = dimension != shownDimension;
        shownDimension = dimension;
        // The tiles follow the scene's tilemap, so a new tile shows at once.
        if (changedProject || Current() == kTilesTab || (otherKind && Current() == kLibraryTab)) Populate();
        else UpdateSave();
    }

    void AddTiles(const QString& text)
    {
        const auto* scene = workspace ? workspace->ActiveScene() : nullptr;
        if (!scene) return;
        for (const auto& tile : TilemapBrushTiles(*scene, SelectedEntity()))
        {
            if (!text.isEmpty() && !Q(tile.name).contains(text, Qt::CaseInsensitive)) continue;
            QString tip = "<b>" + Q(tile.name).toHtmlEscaped() + "</b>";
            if (tile.solid) tip += "<br>Solid: players and bodies cannot pass it.";
            if (!tile.terrain.empty()) tip += "<br>Its edges and corners fit themselves as you paint.";
            tip += "<br><i>Click, then click or drag in the scene to paint it. Esc stops.</i>";
            AddCard(TileCard(tile), tile.name, "tile/" + tile.tileId, tip, tile.solid ? "Solid" : "");
        }
        if (text.isEmpty() || QStringLiteral("Erase").contains(text, Qt::CaseInsensitive))
            AddCard(MakeEditorIcon(EditorIcon::Delete, EditorIconSurface::Theme, EditorIconColor::Mono, 48),
                    "Erase", "tile/", "<b>Erase</b><br><i>Click, then click or drag over tiles to take them away.</i>");
        for (int row = 0; row < cards->count(); ++row)
            if (cards->item(row)->data(kKeyRole).toString().toStdString() == chosenTile)
                cards->setCurrentRow(row);
    }

    /// One click on a Tiles card: the scene paints with that tile.
    void ChooseTile(const std::string& key)
    {
        StopPointing();
        if (!paintTiles) return;
        chosenTile = key;
        const std::string tileId = key.substr(5);
        std::string name = "Erase";
        if (const auto* scene = workspace ? workspace->ActiveScene() : nullptr)
            for (const auto& tile : TilemapBrushTiles(*scene, SelectedEntity()))
                if (tile.tileId == tileId) name = tile.name;
        auto paint = paintTiles;
        paint(tileId, name);
    }

    void Detach()
    {
        if (workspace && workspaceSubscription != EditorDocumentWorkspace::InvalidChangeSubscription)
            workspace->UnsubscribeChanges(workspaceSubscription);
        workspaceSubscription = EditorDocumentWorkspace::InvalidChangeSubscription;
        if (selection && selectionSubscribed) selection->Unsubscribe(selectionSubscription);
        selectionSubscribed = false;
    }

    // ─── Data ────────────────────────────────────────────────────────────────

    const SagaAssetCatalog* Assets()
    {
        if (!assetsLoaded)
        {
            assetsLoaded = true;
            const auto folder = assetsFolder ? *assetsFolder : EditorSagaAssetsFolder();
            assets = folder.empty() ? std::nullopt : LoadSagaAssetCatalog(folder, &assetsProblem);
            if (folder.empty()) assetsProblem = "Saga Assets were not found next to the editor.";
            RebuildEntries();
        }
        return assets ? &*assets : nullptr;
    }

    void ReloadBackpack()
    {
        std::vector<std::string> problems;
        backpack = LoadBackpack(backpackFolder, &problems);
        if (previewedId.starts_with("part:")) previewedId.clear();
        if (!problems.empty())
            ShowNotice("Some saved parts could not be read: " + problems.front());
        RebuildEntries();
    }

    /// The library follows the parts, the catalog and My Kit; the
    /// category list shows the categories that hold something.
    void RebuildEntries()
    {
        entries = BuildToolboxEntries(sagaItems, assets ? &*assets : nullptr, backpack);
        // The Library opens on its first page; later it keeps the category shown.
        const QString chosen = category->count() > 0 ? category->currentData().toString() : QStringLiteral("home");
        const QSignalBlocker blocker(category);
        category->clear();
        category->addItem("Home", QStringLiteral("home"));
        category->addItem("Everything", QString());
        for (const auto& group : ToolboxCategories())
        {
            if (group.id == "my-kit") continue;
            std::set<std::string> held;
            bool any = false;
            for (const auto& entry : entries)
                if (entry.category == group.id)
                {
                    any = true;
                    held.insert(entry.subcategory);
                }
            if (!any) continue;
            category->addItem(Q(group.title), Q(group.id));
            for (const auto& sub : group.subcategories)
                if (held.contains(sub.id))
                    category->addItem(QStringLiteral("    ") + Q(sub.title), Q(group.id + "/" + sub.id));
        }
        const int again = category->findData(chosen);
        category->setCurrentIndex(again >= 0 ? again : 0);

        const QString theme = themes->checkedAction() ? themes->checkedAction()->data().toString() : QString();
        themeMenu->clear(); // its actions go, and leave the group with them
        const auto addTheme = [this, &theme](const QString& title, const QString& id)
        {
            auto* action = themeMenu->addAction(title);
            action->setCheckable(true);
            action->setData(id);
            action->setChecked(id == theme);
            themes->addAction(action);
        };
        addTheme("Any theme", QString());
        for (const auto& group : ToolboxThemes(entries)) addTheme(Q(group.title), Q(group.id));
        if (!themes->checkedAction()) themes->actions().front()->setChecked(true);
    }

    [[nodiscard]] std::filesystem::path HistoryFolder() const
    {
        // Favorites and Recent live next to My Kit's folder; a My Kit kept
        // elsewhere keeps them in a folder of its own inside it.
        if (toolboxFolder) return *toolboxFolder;
        return backpackFolder == DefaultBackpackFolder() ? DefaultToolboxFolder() : backpackFolder / ".toolbox";
    }

    void ReloadHistory()
    {
        history = ToolboxHistory(HistoryFolder());
        history.Load();
    }

    /// The card was used: it goes first in Recent, in every project.
    void Used(const std::string& key, const std::string& entityId = {})
    {
        history.Use(key);
        // Suggestions and the project's uses follow what was just added.
        if ((Current() == kLibraryTab || Current() == kProjectTab) && !repopulateQueued)
        {
            repopulateQueued = true;
            QMetaObject::invokeMethod(lifetime.get(), [this]
            {
                repopulateQueued = false;
                Populate();
            }, Qt::QueuedConnection);
        }
        // A copy of a My Kit part is remembered, so it can be updated with it.
        if (const auto* part = FindPart(key); part && !entityId.empty() && workspace && workspace->ActiveScene())
            RecordKitUse(ProjectRoot(), workspace->ActiveScene()->SceneId(), entityId, *part);
    }

    const KitItem* FindPart(const std::string& key) const
    {
        for (const auto* list : {&sagaItems, &backpack})
            for (const auto& item : *list)
                if (item.key == key) return &item;
        return nullptr;
    }

    [[nodiscard]] std::filesystem::path ProjectRoot() const
    {
        const auto* project = workspace && workspace->IsOpen() ? workspace->Project() : nullptr;
        return project ? std::filesystem::path(project->rootPath) : std::filesystem::path{};
    }

    /// The scene id of the selected object, or empty.
    [[nodiscard]] std::string SelectedEntity() const
    {
        if (!selection || selection->IsEmpty() || !workspace || !workspace->ActiveScene()) return {};
        const auto& scene = *workspace->ActiveScene();
        const auto primary = selection->GetPrimary();
        for (const auto& entity : scene.Entities())
            if (SceneSelectionId(scene.SceneId(), entity.entityId) == primary) return entity.entityId;
        return {};
    }

    // ─── Cards ───────────────────────────────────────────────────────────────

    QIcon Picture(const SagaAssetCatalog& catalog, const SagaAssetItem& item)
    {
        if (const auto found = pictures.find(item.id); found != pictures.end()) return found->second;
        QPixmap pixmap;
        const auto file = catalog.CardPicture(item);
        if (!file.empty() && pixmap.load(QString::fromStdWString(file.wstring())))
            pixmap = pixmap.scaled(96, 96, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QIcon icon = pixmap.isNull() ? MakeEditorIcon(EditorIcon::Model, EditorIconSurface::Theme,
                                                      EditorIconColor::Category, 48)
                                     : QIcon(pixmap);
        pictures.emplace(item.id, icon);
        return icon;
    }

    void AddCard(const QIcon& icon, const std::string& title, const std::string& key, const QString& tip,
                 const std::string& tagline = {}, const QString& tag = {})
    {
        auto* card = new QListWidgetItem(icon, Q(title), cards);
        card->setData(kKeyRole, Q(key));
        card->setData(kKitCardTaglineRole, Q(tagline));
        card->setData(kKitCardTagRole, tag);
        card->setData(kKitCardFavoriteRole, history.IsFavorite(key));
        card->setToolTip(history.IsFavorite(key) ? tip + "<br><i>One of your favorites.</i>" : tip);
        card->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
    }

    /// A shelf's heading, in front of its cards. It is not a card: it can
    /// not be chosen and has no key.
    void AddHeader(const std::string& title, std::size_t count)
    {
        auto* header = new QListWidgetItem(Q(title), cards);
        header->setData(kKitCardHeaderRole, true);
        header->setData(kKitCardCountRole, static_cast<int>(count));
        header->setFlags(Qt::ItemIsEnabled);
    }

    void AddPartCard(const KitItem& part)
    {
        QString tip = "<b>" + Q(part.displayName).toHtmlEscaped() + "</b>";
        if (!part.tagline.empty()) tip += "<br>" + Q(part.tagline).toHtmlEscaped();
        if (!part.description.empty()) tip += "<br>" + Q(part.description).toHtmlEscaped();
        if (part.objects.size() > 1) tip += "<br>" + QString::number(part.objects.size()) + " objects";
        if (!part.scripts.empty())
            tip += "<br>Comes with " + QString::number(part.scripts.size()) +
                   (part.scripts.size() == 1 ? " C# file" : " C# files") + " that you can read and change.";
        tip += "<br><i>Click, then click in the scene to place it. Double-click adds it at once.</i>";
        AddCard(PartIcon(part), part.displayName, part.key, tip, part.tagline, PartTag(part));
    }

    /// The meshes the pictures draw: Saga's shapes, the Saga Assets and
    /// the open project's models.
    PictureMeshes& Meshes()
    {
        const auto root = ProjectRoot();
        if (!pictureMeshes || root != picturedProject)
        {
            pictureMeshes = std::make_unique<PictureMeshes>(Assets(), root, DecodeModelPng, pictureContent);
            picturedProject = root;
            partPictures.clear();
        }
        return *pictureMeshes;
    }

    /// The model a part wears in this scene, or nullptr when it shows its shape.
    const SagaAssetItem* LookOf(const KitItem& part)
    {
        if (part.look.empty() || SceneIsTwoDimensional().value_or(false)) return nullptr;
        const auto* catalog = Assets();
        const auto* item = catalog ? catalog->Find(part.look) : nullptr;
        return item && !item->models.empty() ? item : nullptr;
    }

    /// A part's card picture, as it looks in this scene: the picture it was
    /// saved with, the model it wears, or its own objects drawn in 3D. A
    /// part with nothing to draw (a light, a camera) keeps its icon.
    QIcon PartIcon(const KitItem& part)
    {
        const auto* look = LookOf(part);
        const std::string key = part.key + (look ? "|look" : "|shape");
        if (const auto found = partPictures.find(key); found != partPictures.end()) return found->second;
        QIcon icon;
        QPixmap pixmap;
        if (!part.picture.empty() && pixmap.load(QString::fromStdWString(part.picture.wstring())))
            icon = QIcon(pixmap.scaled(96, 96, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        else if (look && !look->models.front().preview.empty() &&
                 pixmap.load(QString::fromStdWString((Assets()->root / look->models.front().preview).wstring())))
            icon = QIcon(pixmap.scaled(96, 96, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        else if (const auto picture = RenderPartPicture(PictureOf(part), Meshes(), PictureView{96, 35.0f, 24.0f, true, part.cardTint}))
            icon = IconFromPicture(*picture, 96);
        if (icon.isNull())
            icon = MakeEditorIcon(IconForPart(part), EditorIconSurface::Theme, EditorIconColor::Category, 48);
        partPictures.emplace(key, icon);
        return icon;
    }

    /// The part as the picture shows it: wearing its model in a 3D scene.
    KitItem PictureOf(const KitItem& part)
    {
        const auto* look = LookOf(part);
        if (!look || part.objects.empty()) return part;
        KitItem dressed = part;
        const auto components = QJsonDocument::fromJson(QByteArray::fromStdString(part.objects.front().componentsJson)).array();
        QJsonArray changed;
        for (const auto& value : components)
        {
            auto component = value.toObject();
            const auto type = component.value(QStringLiteral("type")).toString();
            if (type == QLatin1String("Transform")) component.insert(QStringLiteral("scale"), QJsonArray{1, 1, 1});
            if (type == QLatin1String("MeshRenderer"))
                component.insert(QStringLiteral("meshAssetId"), Q(look->id + ".mesh"));
            changed.append(component);
        }
        dressed.objects.front().componentsJson = QJsonDocument(changed).toJson(QJsonDocument::Compact).toStdString();
        return dressed;
    }

    void AddAssetCard(const SagaAssetCatalog& catalog, const SagaAssetItem& item)
    {
        const auto* source = catalog.Source(item.source);
        QString tip = "<b>" + Q(item.title).toHtmlEscaped() + "</b><br>" +
            Q(catalog.CategoryTitle(item.category)).toHtmlEscaped();
        QStringList parts;
        if (!item.models.empty()) parts << "3D model";
        if (!item.costumes.empty())
            parts << (item.costumes.size() == 1 ? QString("2D picture")
                                                : QString::number(item.costumes.size()) + " 2D looks");
        if (!item.clips.empty()) parts << QString::number(item.clips.size()) + " animations";
        tip += " · " + parts.join(", ");
        if (source) tip += "<br>" + Q(source->title).toHtmlEscaped() + ", " + Q(source->license);
        if (!item.models.empty()) tip += "<br>Select it to see how to use the model in a 3D scene.";
        tip += "<br><i>Double-click to copy it into your project.</i>";
        AddCard(Picture(catalog, item), item.title, "asset/" + item.id, tip,
                parts.isEmpty() ? std::string{} : parts.front().toStdString(),
                item.models.empty() ? QStringLiteral("PICTURE") : QStringLiteral("MODEL"));
    }

    void AddEntryCard(const ToolboxEntry& entry)
    {
        if (entry.kind == ToolboxKind::Model || entry.kind == ToolboxKind::Picture)
        {
            const auto* catalog = Assets();
            if (const auto* item = catalog ? catalog->Find(entry.key.substr(6)) : nullptr)
                AddAssetCard(*catalog, *item);
            return;
        }
        if (const auto* part = FindPart(entry.key)) AddPartCard(*part);
    }

    /// "Nothing matches ..." in the notice, taken away with the next list.
    void ShowEmpty(const std::string& text)
    {
        ShowNotice(text);
        emptyNotice = true;
    }

    [[nodiscard]] std::optional<bool> SceneIsTwoDimensional() const
    {
        const auto* scene = workspace ? workspace->ActiveScene() : nullptr;
        if (!scene) return std::nullopt;
        return scene->Dimension() == SceneDimension::TwoD;
    }

    void AddLibrary(const QString& text)
    {
        const QString choice = category->currentData().toString();
        const auto twoD = fitsScene->isChecked() ? SceneIsTwoDimensional() : std::nullopt;
        const QString theme = themes->checkedAction() ? themes->checkedAction()->data().toString() : QString();
        const bool narrowed = behaviorOnly->isChecked() || favoritesOnly->isChecked() || !theme.isEmpty();
        std::vector<ToolboxShelf> shelves;
        if (choice == QLatin1String("home") && text.isEmpty() && !narrowed)
            shelves = ToolboxHome(entries, &history, twoD);
        else
        {
            ToolboxQuery query;
            query.text = text.toStdString();
            if (choice != QLatin1String("home"))
            {
                const auto parts = choice.split('/');
                query.category = parts.value(0).toStdString();
                query.subcategory = parts.value(1).toStdString();
            }
            query.theme = theme.toStdString();
            query.behaviorOnly = behaviorOnly->isChecked();
            query.favoritesOnly = favoritesOnly->isChecked();
            query.fitsTwoDimensional = twoD;
            if (sortOrders->checkedAction())
                query.sort = static_cast<ToolboxSort>(sortOrders->checkedAction()->data().toInt());
            shelves = SearchToolbox(entries, query, &history);
        }
        const bool home = choice == QLatin1String("home") && text.isEmpty() && !narrowed;
        bool suggested = !home;
        const auto addSuggestions = [&]
        {
            suggested = true;
            const auto suggestions = Suggestions(twoD);
            if (suggestions.empty()) return;
            AddHeader("Suggested for this scene", suggestions.size());
            for (const auto& suggestion : suggestions)
                if (const auto* part = FindPart(suggestion.entry->key))
                    AddSuggestionCard(*part, suggestion.reason);
        };
        for (const auto& shelf : shelves)
        {
            // What the scene could use comes after Favorites and Recent.
            if (!suggested && shelf.id != "favorites" && shelf.id != "recent") addSuggestions();
            AddHeader(shelf.title, shelf.entries.size());
            for (const auto* entry : shelf.entries) AddEntryCard(*entry);
        }
        if (!suggested) addSuggestions();
        int active = (behaviorOnly->isChecked() ? 1 : 0) + (favoritesOnly->isChecked() ? 1 : 0) +
                     (theme.isEmpty() ? 0 : 1);
        filter->setText(active ? QStringLiteral("Filter (%1)").arg(active) : QStringLiteral("Filter"));
        if (!shelves.empty()) return;
        if (!text.isEmpty())
            ShowEmpty("Nothing in the Library matches \"" + text.toStdString() +
                      "\". Try fewer words, or choose Everything.");
        else if (!Assets() && choice != QLatin1String("home"))
            ShowEmpty(assetsProblem);
        else
            ShowEmpty("Nothing here fits these filters. Turn some of them off under Filter.");
    }

    void AddRecent(const QString& text)
    {
        std::size_t shown = 0;
        for (const auto& key : history.Recent())
        {
            const auto* entry = FindToolboxEntry(entries, key);
            if (!entry || !ToolboxMatches(*entry, text.toStdString())) continue;
            AddEntryCard(*entry);
            ++shown;
        }
        if (shown > 0) return;
        if (text.isEmpty())
            ShowEmpty("What you add from the Library and My Kit shows here, in every project.");
        else
            ShowEmpty("Nothing you used lately matches \"" + text.toStdString() + "\".");
    }

    void Populate()
    {
        const int tab = Current();
        // In a column the sections already say what they hold.
        divider->setVisible(!column);
        caption->setVisible(!column);
        const bool library = tab == kLibraryTab;
        category->setVisible(library);
        filter->setVisible(library);
        sorting->setVisible(library);
        search->setPlaceholderText(tab == kMineTab ? "Search My Kit" :
                                   tab == kProjectTab ? "Search this project" :
                                   tab == kRecentTab ? "Search Recent" :
                                   tab == kTilesTab ? "Search tiles" : "Search the Library");
        if (emptyNotice)
        {
            ShowNotice({});
            emptyNotice = false;
        }
        pages->setCurrentWidget(cards);
        // The chosen card stays chosen when the list is made again.
        const QString chosen = cards->currentItem() ? cards->currentItem()->data(kKeyRole).toString() : QString();
        {
            const QSignalBlocker quiet(cards);
            cards->clear();
        }
        (void)Assets(); // the library holds the catalog's items
        caption->setText(tab == kLibraryTab ? "Parts, models and pictures" :
                         tab == kProjectTab ? "Used in this scene and kept in this project" :
                         tab == kTilesTab ? "Paint the floor and walls" :
                         tab == kRecentTab ? "Used lately, in every project" : "Parts you saved");
        const QString text = search->text().trimmed();
        if (tab == kTilesTab) AddTiles(text);
        else if (tab == kRecentTab) AddRecent(text);
        else if (tab == kProjectTab) AddProjectUses(text);
        else if (tab == kMineTab)
        {
            // Each folder under its heading, after the parts at the top.
            std::map<std::string, std::vector<const ToolboxEntry*>> folders;
            for (const auto& entry : entries)
                if (entry.kind == ToolboxKind::Saved && ToolboxMatches(entry, text.toStdString()))
                    folders[entry.subcategory].push_back(&entry);
            for (const auto& [folder, shelf] : folders)
            {
                if (!folder.empty() || folders.size() > 1)
                    AddHeader(folder.empty() ? "Not in a folder" : folder, shelf.size());
                for (const auto* entry : shelf) AddEntryCard(*entry);
            }
            if (backpack.empty() && text.isEmpty())
                ShowEmpty("Nothing saved yet. Select an object and press Save selected to My Kit.");
            else if (cards->count() == 0)
                ShowEmpty("Nothing in My Kit matches \"" + text.toStdString() + "\".");
        }
        else AddLibrary(text);
        if (!chosen.isEmpty())
            for (int row = 0; row < cards->count(); ++row)
                if (cards->item(row)->data(kKeyRole).toString() == chosen)
                {
                    const QSignalBlocker quiet(cards);
                    cards->setCurrentRow(row);
                    break;
                }
        UpdateSave();
    }

    /// The part whose card is chosen, for its preview.
    const KitItem* CurrentPart() const
    {
        if (Current() == kTilesTab || !cards->currentItem()) return nullptr;
        const auto key = cards->currentItem()->data(kKeyRole).toString().toStdString();
        if (key.empty() || key.starts_with("asset/") || key.starts_with("tile/")) return nullptr;
        return FindPart(key);
    }

    const SagaAssetItem* CurrentModel() const
    {
        if (Current() == kTilesTab || !assets || !cards->currentItem())
            return nullptr;
        const auto key = cards->currentItem()->data(kKeyRole).toString().toStdString();
        const auto* item = key.starts_with("asset/") ? assets->Find(key.substr(6)) : nullptr;
        return item && !item->models.empty() ? item : nullptr;
    }

    void UpdateSave()
    {
        UpdatePreview();
        const bool canSave = !SelectedEntity().empty();
        // Saving belongs to My Kit, where the saved parts show.
        save->setVisible(Current() == kMineTab);
        save->setEnabled(canSave);
        drawing->setEnabled(workspace && workspace->IsOpen());
        importPart->setVisible(Current() == kMineTab);
    }

    void ShowNotice(const std::string& text)
    {
        notice->setText(Q(text));
        notice->setVisible(!text.empty());
    }

    // ─── Actions ─────────────────────────────────────────────────────────────

    void RefreshAppearance()
    {
        pictureMeshes.reset();
        partPictures.clear();
        previewedId.clear();
        if (Current() == kProjectTab) Populate();
        if (runCommand) runCommand("saga.command.package.refresh");
    }

    std::function<void(const std::string&)> AppearanceReplay()
    {
        // History can outlive the panel. Refresh after the journal moves its cursor.
        return [this, guard = QPointer<QObject>(lifetime.get())](const std::string& error)
        {
            if (!guard) return;
            QTimer::singleShot(0, guard, [this, error]
            {
                if (!error.empty()) QMessageBox::warning(widget, "Edit appearance", Q(error));
                else RefreshAppearance();
            });
        };
    }

    void EditAssembly(DrawingAssembly draft)
    {
        StopPointing();
        std::vector<std::string> models;
        if (draft.layers && draft.rootId.empty())
        {
            for (const auto& entry : workspace->SourceListing())
            {
                if (entry.kind != "static-model" || EditorDocumentWorkspace::IsImportedModelId(entry.id)) continue;
                const auto drawingSource = workspace->OpenDrawing(entry.id);
                if (drawingSource && IsFlatDrawing(entry.id, drawingSource->source)) models.push_back(entry.id);
            }
        }
        const auto original = workspace;
        const auto generation = draft.generation;
        const auto unchanged = [&] { return workspace == original && workspace->Generation() == generation; };
        KitPlacement placed;
        const bool newStack = draft.layers && draft.rootId.empty();
        AssemblyDialog dialog(widget, std::move(draft), models,
            [&](const std::string& id) -> std::string
            {
                if (unchanged())
                    if (auto source = workspace->OpenDrawing(id)) return std::move(source->source);
                return {};
            },
            [&](const DrawingAssembly& result) -> std::string
            {
                if (!unchanged() || !journal) return "The project changed. Reopen the assembly.";
                if (!result.rootId.empty() && (!selection || selection->Count() != 1 ||
                    SelectedEntity() != result.rootId)) return "The selection changed. Reopen the assembly.";
                std::optional<KitPlacementAt> at;
                if (result.rootId.empty() && viewCentre)
                    if (const auto centre = viewCentre()) at = KitPlacementAt{*centre, 0.f, result.layers};
                placed = ApplyDrawingAssembly(*workspace, *journal, result, at);
                return placed.failure;
            });
        if (dialog.exec() != QDialog::Accepted || !placed.entityId) return;
        if (newStack && workspace == original) RefreshAppearance();
        if (selection && workspace == original && workspace->ActiveScene())
            selection->SetSelection(SceneSelectionId(workspace->ActiveScene()->SceneId(), *placed.entityId));
        ShowNotice(placed.note);
    }

    void EditAppearance(const std::string& selected)
    {
        if (!workspace || !journal || !selection || selection->Count() != 1 || SelectedEntity() != selected)
            return;
        StopPointing();
        const auto targets = DrawingTargets(*workspace, selected);
        if (targets.empty())
        {
            QMessageBox::information(widget, "Edit appearance", "This object has no drawable parts.");
            return;
        }
        const auto* target = &targets.front();
        if (targets.size() > 1)
        {
            const bool flat = SceneIsTwoDimensional().value_or(false);
            auto assembly = flat ? OpenDrawingLayers(*workspace, selected) : OpenDrawingAssembly(*workspace, selected);
            QStringList choices;
            if (assembly) choices << (flat ? "Arrange layers..." : "Arrange all parts...");
            for (const auto& item : targets)
                choices << Q(item.name) + "  (" + Q(item.entityId) + ")";
            const auto choice = QInputDialog::getItem(widget, "Edit appearance", "Which part?",
                                                       choices, 0, false);
            auto index = choices.indexOf(choice);
            if (index < 0 || !workspace || !journal || !selection || selection->Count() != 1 ||
                SelectedEntity() != selected || workspace->Generation() != target->generation) return;
            if (assembly && index == 0) { EditAssembly(std::move(*assembly)); return; }
            if (assembly) --index;
            target = &targets[std::size_t(index)];
        }
        if (!workspace || !selection || selection->Count() != 1 || SelectedEntity() != selected ||
            workspace->Generation() != target->generation) return;
        if (workspace->OpenDrawing(target->modelId))
        {
            EditDrawing(target->modelId, DrawingDialog::Start::Drawing, *target);
            return;
        }
        // A mesh without a profile cannot be reverse-engineered into editable
        // points. Offer an explicit replacement from this project instead.
        QStringList names;
        std::vector<std::string> ids;
        for (const auto& entry : workspace->SourceListing())
            if (entry.kind == "static-model" && entry.id.starts_with("drawing."))
            {
                names << Q(entry.id.substr(8));
                ids.push_back(entry.id);
            }
        if (ids.empty())
        {
            QMessageBox::information(widget, "Edit appearance",
                "Create a drawing or model in Kit first. You can then apply it to this part.");
            return;
        }
        const auto choice = QInputDialog::getItem(widget, "Edit appearance",
            "Apply a project drawing only to " + Q(target->name) + ":", names, 0, false);
        const auto index = names.indexOf(choice);
        if (index < 0 || !workspace || !journal || !selection || selection->Count() != 1 ||
            SelectedEntity() != selected) return;
        const auto& id = ids[std::size_t(index)];
        const auto drawingSource = workspace->OpenDrawing(id);
        const auto problem = drawingSource ? ApplyDrawingAppearance(*workspace, *journal, *target,
            id, {}, drawingSource->source, AppearanceReplay()) : "The drawing is unavailable.";
        if (!problem.empty()) QMessageBox::warning(widget, "Edit appearance", Q(problem));
        else RefreshAppearance();
    }

    void EditDrawing(const std::string& id, DrawingDialog::Start start = DrawingDialog::Start::Drawing,
                     std::optional<DrawingTarget> target = {})
    {
        if (!workspace || !workspace->IsOpen()) return;
        StopPointing();
        const auto opened = id.empty() ? std::nullopt : workspace->OpenDrawing(id);
        if (!id.empty() && !opened)
        {
            ShowNotice("This project drawing could not be opened. Check its source file.");
            return;
        }
        const bool copy = opened && (target || opened->copyOnly);
        std::string name = opened ? (id.starts_with("drawing.") ? id.substr(8) : id)
            : start == DrawingDialog::Start::Box ? "box" :
              start == DrawingDialog::Start::Cylinder ? "cylinder" :
              (start == DrawingDialog::Start::Paint || start == DrawingDialog::Start::Model) ? "drawing" : "shape";
        std::replace(name.begin(), name.end(), '.', '-');
        if (copy) name = name.substr(0, 36) + "-copy";
        if (!opened || copy)
        {
            const auto& listing = workspace->SourceListing();
            const auto base = name;
            for (int n = 2; std::any_of(listing.begin(), listing.end(), [&](const auto& entry)
                 { return entry.id == "drawing." + name; }); ++n)
                name = base + "-" + std::to_string(n);
        }
        const auto original = workspace;
        const auto generation = workspace->Generation();
        const auto selected = target ? SelectedEntity() : std::string{};
        Canvas::PaintPreview preview;
        const bool painting = opened && QJsonDocument::fromJson(QByteArray::fromStdString(opened->source))
            .object()["geometry"].toObject().contains("paint");
        if (target && painting)
        {
            if (const auto* scene = workspace->ActiveScene())
            {
                const auto* entity = scene->FindEntity(target->entityId);
                if (entity && scene->Dimension() == SceneDimension::TwoD)
                    preview = Canvas::PaintPreview::Capture(*entity, scene->Entities(), Meshes());
                preview.scene = Q(scene->SceneId());
            }
        }
        const auto* scene = workspace->ActiveScene();
        const auto* historyAtOpen = journal;
        const bool creating = id.empty() && !target &&
            (start == DrawingDialog::Start::Paint || start == DrawingDialog::Start::Model);
        const bool unified = creating || (painting && !target);
        const bool forScene = creating && scene && historyAtOpen;
        const auto root = ProjectRoot();
        auto savedGeneration = generation;
        std::string saved, storedPart;
        KitPlacement placed;
        CanvasModel canvas;
        if (unified)
        {
            canvas.startIn3D = start == DrawingDialog::Start::Model;
            for (const auto& entry : workspace->SourceListing())
                if (entry.kind == "static-model" && (entry.id.starts_with("drawing.") || workspace->OpenDrawing(entry.id)))
                    canvas.models.push_back(entry.id);
            canvas.read = [&, this](const std::string& key) -> std::string
            {
                if (workspace == original && workspace->Generation() == generation)
                    if (auto drawingSource = workspace->OpenDrawing(key)) return std::move(drawingSource->source);
                return {};
            };
            canvas.store = [&, this](const DrawingAssembly& draft) -> std::string
            {
                if (workspace != original || workspace->Generation() != generation || ProjectRoot() != root)
                    return "The project changed. Reopen Canvas before saving.";
                return SaveDrawingModel(draft, backpackFolder, &storedPart);
            };
            const auto model = scene && historyAtOpen ? OpenDrawingAssembly(*workspace) : std::nullopt;
            if (model)
            {
                canvas.draft = *model;
                canvas.place = [&, this](const DrawingAssembly& draft) -> std::string
                {
                    if (workspace != original || journal != historyAtOpen || ProjectRoot() != root ||
                        workspace->Generation() != generation || workspace->ActiveScene() != scene)
                        return "The scene changed. Reopen Canvas before adding the model.";
                    std::optional<KitPlacementAt> at;
                    if (viewCentre)
                        if (const auto centre = viewCentre()) at = KitPlacementAt{*centre, 0.f, false};
                    placed = ApplyDrawingAssembly(*workspace, *journal, draft, at);
                    return placed.failure;
                };
            }
            canvas.draft.name = "Model";
        }
        DrawingDialog dialog(widget, name, opened ? opened->source : std::string{}, copy,
            [&](const std::string& next, const std::string& bytes) -> std::string
            {
                if (workspace != original || workspace->Generation() != generation)
                    return "The project changed. Reopen the drawing before saving.";
                if (target && (!journal || !selection || selection->Count() != 1 || SelectedEntity() != selected))
                    return "The selection changed. Reopen the appearance editor.";
                if (copy && !target)
                {
                    const auto now = workspace->OpenDrawing(id);
                    if (!now || now->source != opened->source)
                        return "The original changed. Reopen it before making a copy.";
                }
                const auto problem = target
                    ? ApplyDrawingAppearance(*workspace, *journal, *target, next, bytes,
                                             opened->source, AppearanceReplay())
                    : workspace->SaveDrawing(next, opened && !copy ? opened->source : std::string{}, bytes);
                if (problem.empty())
                {
                    saved = next;
                    // Registering a drawing advances the workspace generation.
                    if (workspace == original) savedGeneration = workspace->Generation();
                }
                return problem;
            }, forScene ? DrawingDialog::Start::PaintForScene : creating ? DrawingDialog::Start::Paint : start,
            target ? (target->name.empty() ? target->entityId : target->name) : std::string{}, preview,
            unified ? &canvas : nullptr);
        const int result = dialog.exec();
        if (!storedPart.empty())
        {
            if (saved.empty() && !placed.entityId)
            {
                Show(kMineTab);
                AfterMineChange("Saved " + storedPart + " to My Kit.");
                return;
            }
            ReloadBackpack();
        }
        if (result == QDialog::Accepted && placed.entityId)
        {
            if (workspace == original && workspace->ActiveScene() == scene)
            {
                RefreshAppearance();
                if (selection) selection->SetSelection(SceneSelectionId(scene->SceneId(), *placed.entityId));
                ShowNotice(placed.note);
            }
            return;
        }
        if (saved.empty() || (result != QDialog::Accepted && result != DrawingDialog::AddToScene)) return;
        if (forScene && result == DrawingDialog::AddToScene)
        {
            // Do not switch tabs or clear a search to place a newly saved drawing.
            // Save notifications and closing the modal can change the active scene.
            if (workspace != original || journal != historyAtOpen || ProjectRoot() != root ||
                workspace->Generation() != savedGeneration || workspace->ActiveScene() != scene)
            {
                ShowNotice("Drawing saved. The scene changed, so nothing was added.");
                return;
            }
            AddDrawing(saved, true);
            RefreshAppearance();
            return;
        }
        RefreshAppearance();
        if (target) return;
        Show(kProjectTab);
        search->clear();
        Populate();
        for (int row = 0; row < cards->count(); ++row)
            if (cards->item(row)->data(kKeyRole).toString() == Q("model/" + saved))
                cards->setCurrentRow(row);
        ShowNotice("Saved " + saved.substr(8) + " in this project.");
    }

    void AddDrawing(const std::string& id, bool justSaved = false)
    {
        if (!workspace || !journal || !workspace->ActiveScene())
        {
            ShowNotice("Open a scene and check that the drawing is still in this project.");
            return;
        }
        StopPointing();
        std::optional<KitPlacementAt> at;
        if (viewCentre)
            if (const auto centre = viewCentre())
                at = KitPlacementAt{*centre, 0.0f, SceneIsTwoDimensional().value_or(false)};
        const auto placed = PlaceKitDrawing(*workspace, *journal, id, at);
        if (!placed.entityId)
        {
            ShowNotice(justSaved ? "Drawing saved in this project. " + placed.failure : placed.failure);
            return;
        }
        if (selection && workspace->ActiveScene())
            selection->SetSelection(SceneSelectionId(workspace->ActiveScene()->SceneId(), *placed.entityId));
        ShowNotice(placed.note);
    }

    static std::string ImportedModelTitle(const KitModelUse& model)
    {
        if (!model.instanceName.empty()) return model.instanceName;
        const auto* format = ModelFormatForId(model.id);
        if (!format) return model.id;
        return std::string(format->label) + " " + model.id.substr(format->idPrefix.size(), 8);
    }

    void AddImportedModel(const std::string& id)
    {
        if (!workspace || !journal) { ShowNotice("Open a project with a 3D scene first."); return; }
        StopPointing();
        std::optional<KitPlacementAt> at;
        if (viewCentre)
            if (const auto centre = viewCentre()) at = KitPlacementAt{*centre, 0.0f, false};
        const auto uses = ProjectUses();
        for (const auto& model : uses.models)
        {
            if (model.id != id) continue;
            const auto placed = PlaceImportedModel(*workspace, *journal, id, ImportedModelTitle(model), at);
            if (!placed.entityId) { ShowNotice(placed.failure); return; }
            if (selection && workspace->ActiveScene())
                selection->SetSelection(SceneSelectionId(workspace->ActiveScene()->SceneId(), *placed.entityId));
            ShowNotice(placed.note);
            return;
        }
        ShowNotice("This model is no longer in the project.");
    }

    void Use(const std::string& key)
    {
        if (key.empty()) return; // a shelf's heading
        if (key.rfind("tile/", 0) == 0) { ChooseTile(key); return; }
        if (key.rfind("use/", 0) == 0) { SelectCopies(key.substr(4)); return; }
        if (key.rfind("model/", 0) == 0)
        {
            if (key.starts_with("model/drawing.")) EditDrawing(key.substr(6));
            else if (EditorDocumentWorkspace::IsImportedModelId(key.substr(6))) AddImportedModel(key.substr(6));
            return;
        }
        StopPointing();
        if (key.rfind("asset/", 0) == 0) CopyAsset(key.substr(6), SagaAssetParts::All);
        else Place(key);
    }

    /// One click on a part's card: place it by pointing in the scene.
    void Point(const std::string& key)
    {
        if (key.empty()) return; // a shelf's heading
        if (key.rfind("tile/", 0) == 0) { ChooseTile(key); return; }
        if (!beginPointing) return;
        std::string name;
        float footprint = 1.0f;
        const bool twoDimensional = SceneIsTwoDimensional().value_or(false);
        if (key.rfind("asset/", 0) == 0)
        {
            // A model is placed the same way, in a 3D scene; a picture is copied.
            const auto* catalog = Assets();
            const auto* item = catalog ? catalog->Find(key.substr(6)) : nullptr;
            if (!item || item->models.empty() || twoDimensional) return;
            name = item->title;
            const auto& size = item->models.front().dimensions;
            footprint = static_cast<float>(std::clamp(std::max(size[0], size[2]), 0.5, 8.0));
        }
        else
        {
            const auto* part = FindPart(key);
            if (!part) return;
            name = part->displayName;
            footprint = KitItemFootprint(*part, twoDimensional);
        }
        if (!workspace || !workspace->ActiveScene() || !journal)
        {
            ShowNotice("Open a project with a scene to add parts.");
            return;
        }
        if (key == pointingKey) return; // a second click on the same card
        StopPointing();
        pointingKey = key;
        ShowNotice("Click in the scene to place " + name +
                   ". R turns it, Alt+click an object to give it this, Esc cancels.");
        auto begin = beginPointing;
        begin(name, footprint,
              [this, key](const std::array<float, 3>& position, float turnDegrees)
              { return PlaceAt(key, position, turnDegrees); },
              [this, key]
              {
                  if (pointingKey != key) return;
                  pointingKey.clear();
                  ShowNotice({});
              });
    }

    void StopPointing()
    {
        if (pointingKey.empty()) return;
        pointingKey.clear();
        ShowNotice({});
        if (cancelPointing) cancelPointing();
    }

    bool PlaceAt(const std::string& key, const std::array<float, 3>& position, float turnDegrees)
    {
        if (key.rfind("asset/", 0) == 0)
        {
            KitPlacementAt at;
            at.position = position;
            at.turnDegrees = turnDegrees;
            return AddModel(key.substr(6), at);
        }
        const auto* part = FindPart(key);
        if (!part || !workspace || !workspace->ActiveScene() || !journal) return false;
        KitPlacementAt at;
        at.position = position;
        at.turnDegrees = turnDegrees;
        at.twoDimensional = workspace->ActiveScene()->Dimension() == SceneDimension::TwoD;
        std::string lookNote;
        const auto dressed = KitItemInScene(*workspace, *part, Assets(), DecodeModelPng, &lookNote);
        const auto placed = PlaceKitItem(*workspace, *journal, dressed, std::nullopt, at);
        if (!placed.entityId)
        {
            ShowPartFailure(dressed, placed.failure);
            return false;
        }
        Used(key, *placed.entityId);
        ModelsChanged(*part, dressed);
        if (selection && workspace->ActiveScene())
            selection->SetSelection(SceneSelectionId(workspace->ActiveScene()->SceneId(), *placed.entityId));
        const auto note = lookNote.empty() ? placed.note : placed.note + " " + lookNote;
        if (!note.empty()) ShowNotice(note);
        return true;
    }

    void ShowPartFailure(const KitItem& item, const std::string& problem)
    {
        if (workspace && CanCopyKitCanvas(item))
            for (const auto& model : item.models)
                if (const auto local = workspace->OpenDrawing(model.id); local && local->source != model.assetJson)
                {
                    ShowNotice(model.id + " already has a different drawing. Choose Add independent copy to keep both.");
                    return;
                }
        ShowNotice(problem);
    }

    // Keep the original selection for a replacement. Attaching selects the
    // new child instead, so the creator can immediately drag it into place.
    void AddCanvasActions(QMenu& menu, const std::string& key, const KitItem* part)
    {
        if (!workspace || !journal || !selection || selection->Count() != 1) return;
        const auto selected = SelectedEntity();
        auto* scene = workspace->ActiveScene();
        const auto* root = scene ? scene->FindEntity(selected) : nullptr;
        if (!root || root->place != "World") return;
        const auto name = Named(*root);
        menu.setToolTipsVisible(true);
        const auto revision = scene->Snapshot().inMemoryRevision;
        const auto generation = workspace->Generation();
        const auto* original = workspace;
        const auto current = [this, original, scene, selected, generation, revision]
        {
            if (workspace == original && journal && selection && selection->Count() == 1 &&
                workspace->ActiveScene() == scene && workspace->Generation() == generation &&
                scene->Snapshot().inMemoryRevision == revision && SelectedEntity() == selected) return true;
            ShowNotice("The scene or selection changed. Open the menu again.");
            return false;
        };

        // A menu can outlive the card list during a library refresh.
        std::shared_ptr<const KitItem> saved;
        std::shared_ptr<const std::string> source;
        std::string id;
        if (part)
        {
            saved = std::make_shared<KitItem>(*part);
            if (root->transform)
            {
                auto* attach = menu.addAction(Q("Attach copy to " + name),
                    [this, current, original, scene, selected, saved]
                    {
                        StopPointing();
                        if (!current()) return;
                        const auto added = AttachKitCanvasCopy(*workspace, *journal, *saved, selected);
                        if (workspace != original || workspace->ActiveScene() != scene) return;
                        if (!added.entityId) { ShowNotice(added.failure); return; }
                        Used(saved->key);
                        if (selection) selection->SetSelection(SceneSelectionId(scene->SceneId(), *added.entityId));
                        RefreshAppearance();
                        ShowNotice(added.note);
                    });
                attach->setObjectName("SagaKitAttachCanvas");
                attach->setToolTip("Add an editable child that follows the object. Keep its existing appearance.");
            }
            if (part->objects.size() != 1) return;
        }
        else
        {
            id = key.substr(6); // model/drawing.*
            auto drawingFile = workspace->OpenDrawing(id);
            if (!drawingFile) return;
            source = std::make_shared<std::string>(std::move(drawingFile->source));
        }

        const auto targets = DrawingTargets(*workspace, selected);
        if (targets.empty()) return;
        auto* choices = &menu;
        if (targets.size() > 1)
        {
            choices = menu.addMenu(Q("Choose a part of " + name));
            choices->setObjectName("SagaKitCanvasTargets");
            choices->setToolTipsVisible(true);
        }
        for (const auto& target : targets)
        {
            const auto label = targets.size() > 1 ? target.name + " (" + target.entityId + ")"
                : target.entityId == selected ? name : name + " / " + target.name;
            auto* use = choices->addAction(Q("Apply look to " + label),
                [this, current, original, saved, source, id, target]
                {
                    StopPointing();
                    if (!current()) return;
                    if (saved)
                    {
                        const auto applied = ApplyKitCanvasLook(*workspace, *journal, *saved, target);
                        if (workspace != original) return;
                        if (!applied.entityId) { ShowNotice(applied.failure); return; }
                        Used(saved->key);
                        ShowNotice(applied.note);
                    }
                    else
                    {
                        const auto problem = ApplyDrawingAppearance(*workspace, *journal, target,
                            id, {}, *source, AppearanceReplay());
                        if (workspace != original) return;
                        if (!problem.empty()) { ShowNotice(problem); return; }
                        ShowNotice("Applied " + id.substr(8) + " to " + target.name + " only.");
                    }
                    RefreshAppearance();
                });
            use->setObjectName("SagaKitApplyCanvasLook");
            use->setData(Q(target.entityId));
            use->setEnabled(saved || target.modelId != id);
            use->setToolTip(Q("Change only the mesh and material. " + KeepsText(*root)));
        }
    }

    void AddCanvasCopy(std::string key)
    {
        StopPointing();
        if (!workspace || !workspace->ActiveScene() || !journal)
        {
            ShowNotice("Open a scene to add a Canvas copy.");
            return;
        }
        std::optional<KitPlacementAt> at;
        if (viewCentre)
            if (const auto center = viewCentre())
                at = KitPlacementAt{*center, 0.f, SceneIsTwoDimensional().value_or(false)};
        const auto* part = FindPart(key);
        if (!part) { ShowNotice("This part is no longer in My Kit."); return; }
        const auto* original = workspace;
        const auto placed = PlaceKitCanvasCopy(*workspace, *journal, *part, at);
        if (workspace != original) return;
        if (!placed.entityId) { ShowNotice(placed.failure); return; }

        // Do not record a live My Kit use. Updating the original part must
        // not replace the independent drawings created by this action.
        Used(key);
        if (selection && workspace && workspace->ActiveScene())
            selection->SetSelection(SceneSelectionId(workspace->ActiveScene()->SceneId(), *placed.entityId));
        RefreshAppearance();
        ShowNotice(placed.note + " Edit its appearance in the scene.");
    }

    void Place(const std::string& key)
    {
        const auto* part = FindPart(key);
        if (!part) return;
        if (!workspace || !workspace->ActiveScene() || !journal)
        {
            ShowNotice("Open a project with a scene to add parts.");
            return;
        }
        // A double-click puts it where the view looks, when the view can tell.
        if (viewCentre)
            if (const auto centre = viewCentre())
            {
                (void)PlaceAt(key, *centre, 0.0f);
                return;
            }
        std::string lookNote;
        const auto dressed = KitItemInScene(*workspace, *part, Assets(), DecodeModelPng, &lookNote);
        const auto placed = PlaceKitItem(*workspace, *journal, dressed, std::nullopt);
        if (!placed.entityId)
        {
            ShowPartFailure(dressed, placed.failure);
            return;
        }
        Used(key, *placed.entityId);
        ModelsChanged(*part, dressed);
        if (selection && workspace->ActiveScene())
            selection->SetSelection(SceneSelectionId(workspace->ActiveScene()->SceneId(), *placed.entityId));
        ShowNotice(lookNote.empty() ? placed.note : placed.note + " " + lookNote);
    }

    /// A part that put on its model listed the model in the project file,
    /// so the lock follows it, as for a placed model.
    void ModelsChanged(const KitItem& part, const KitItem& dressed)
    {
        if (!part.objects.empty() && !dressed.objects.empty() &&
            part.objects.front().componentsJson != dressed.objects.front().componentsJson && runCommand)
            runCommand("saga.command.package.refresh");
    }

    bool AddModel(const std::string& id, std::optional<KitPlacementAt> at = std::nullopt)
    {
        const auto* catalog = Assets();
        const auto* item = catalog ? catalog->Find(id) : nullptr;
        if (!item) return false;
        if (!workspace || !journal)
        {
            ShowNotice("Open a project with a 3D scene to add a model.");
            return false;
        }
        const auto placed = PlaceSagaModel(*workspace, *journal, *catalog, *item, DecodeModelPng, at);
        if (!placed.entityId)
        {
            ShowNotice(placed.failure);
            return false;
        }
        Used("asset/" + id);
        if (selection && workspace->ActiveScene())
            selection->SetSelection(SceneSelectionId(workspace->ActiveScene()->SceneId(), *placed.entityId));
        // The model is now listed in the project file, so the lock follows it.
        if (runCommand) runCommand("saga.command.package.refresh");
        ShowNotice(placed.note);
        return true;
    }

    void CopyAsset(const std::string& id, SagaAssetParts parts)
    {
        const auto* catalog = Assets();
        const auto* item = catalog ? catalog->Find(id) : nullptr;
        if (!item) return;
        const auto root = ProjectRoot();
        if (root.empty())
        {
            ShowNotice("Open a project to copy " + item->title + " into it.");
            return;
        }
        const auto copied = ImportSagaAsset(*catalog, *item, root, parts);
        if (!copied.failure.empty())
        {
            ShowNotice(copied.failure);
            return;
        }
        Used("asset/" + id);
        ShowNotice(item->title + " is in your project at " + copied.folder.generic_string() +
                   ". Keep this credit with your game: " + copied.credit + ".");
    }

    /// Gives the object the card's model look, the part's behaviors, or a
    /// shape's look, as Alt+click or an Alt drop in the scene does.
    bool Give(const std::string& key, const std::string& entityId)
    {
        if (!workspace || !workspace->ActiveScene() || !journal) return false;
        KitPlacement given;
        if (key.rfind("asset/", 0) == 0)
        {
            const auto* catalog = Assets();
            const auto* item = catalog ? catalog->Find(key.substr(6)) : nullptr;
            if (!item || item->models.empty()) return false;
            given = ReplaceSagaModelAppearance(*workspace, *journal, *catalog, *item, entityId, DecodeModelPng);
        }
        else if (const auto* part = FindPart(key))
            given = GiveKitItemTo(*workspace, *journal, KitItemInScene(*workspace, *part, Assets(), DecodeModelPng),
                                  entityId);
        else return false;
        if (!given.entityId)
        {
            ShowNotice(given.failure);
            return false;
        }
        Used(key);
        if (runCommand) runCommand("saga.command.package.refresh");
        if (selection)
            selection->SetSelection(SceneSelectionId(workspace->ActiveScene()->SceneId(), entityId));
        ShowNotice(given.note);
        return true;
    }

    /// A card dragged toward the scene: placing starts, so the mark follows
    /// it there and a drop places it.
    void Drag(QListWidgetItem* item)
    {
        const auto key = item ? item->data(kKeyRole).toString().toStdString() : std::string{};
        if (key.empty() || key.rfind("tile/", 0) == 0) return;
        Point(key);
        if (pointingKey != key) return; // nothing to place here (a picture, no scene)
        auto* drag = new QDrag(cards);
        auto* data = new QMimeData();
        data->setData(QString::fromLatin1(kKitCardMime), QByteArray::fromStdString(key));
        drag->setMimeData(data);
        drag->setPixmap(item->icon().pixmap(56, 56));
        drag->setHotSpot(QPoint(28, 28));
        (void)drag->exec(Qt::CopyAction);
        // Let go anywhere else: nothing is placed.
        if (pointingKey == key) StopPointing();
    }

    void PlaceWithoutBehavior(const std::string& key)
    {
        const auto* part = FindPart(key);
        if (!part || !workspace || !workspace->ActiveScene() || !journal) return;
        const auto plain = KitItemWithoutBehavior(KitItemInScene(*workspace, *part, Assets(), DecodeModelPng));
        const auto placed = PlaceKitItem(*workspace, *journal, plain, std::nullopt);
        if (!placed.entityId)
        {
            ShowNotice(placed.failure);
            return;
        }
        Used(key);
        ModelsChanged(*part, plain);
        if (selection)
            selection->SetSelection(SceneSelectionId(workspace->ActiveScene()->SceneId(), *placed.entityId));
        ShowNotice(part->displayName + " added without its behavior. It is only its look now.");
    }

    void ShowMenu(const std::string& key, const QPoint& at)
    {
        if (key.empty() || key.rfind("tile/", 0) == 0) return; // a heading or a tile has nothing more to do
        QMenu menu(cards);
        if (key.rfind("use/", 0) == 0 || key.rfind("model/", 0) == 0)
        {
            AddProjectActions(menu, key);
            if (key.starts_with("model/drawing.")) AddCanvasActions(menu, key, nullptr);
            if (!menu.isEmpty()) menu.exec(at);
            return;
        }
        if (key.rfind("asset/", 0) == 0)
        {
            const std::string id = key.substr(6);
            const auto* catalog = Assets();
            const auto* item = catalog ? catalog->Find(id) : nullptr;
            if (!item) return;
            if (!item->models.empty())
                menu.addAction("Add to scene", [this, id] { (void)AddModel(id); });
            const auto target = SelectedEntity();
            const auto* entity = target.empty() || !workspace->ActiveScene() ? nullptr
                                 : workspace->ActiveScene()->FindEntity(target);
            if (!item->models.empty() && entity && !SceneIsTwoDimensional().value_or(true))
                menu.addAction(Q("Give " + Named(*entity) + " this look"), [this, key, target] { (void)Give(key, target); });
            menu.addAction("Copy into project", [this, id] { CopyAsset(id, SagaAssetParts::All); });
            if (!item->models.empty() && !item->costumes.empty())
            {
                menu.addAction("Copy only the 3D model", [this, id] { CopyAsset(id, SagaAssetParts::Models); });
                menu.addAction("Copy only the 2D looks", [this, id] { CopyAsset(id, SagaAssetParts::Costumes); });
            }
            menu.addSeparator();
            if (const auto* source = catalog->Source(item->source))
                menu.addAction("Where it comes from", [this, credit = source->attribution]
                    { ShowNotice("Credit: " + credit + "."); });
        }
        else
        {
            menu.addAction("Add to scene", [this, key] { Place(key); });
            const auto* part = FindPart(key);
            const bool canvas = part && CanCopyKitCanvas(*part);
            if (canvas)
            {
                auto* independent = menu.addAction("Add independent copy", [this, key] { AddCanvasCopy(key); });
                independent->setObjectName("SagaKitCopyCanvasAction");
                independent->setEnabled(workspace && workspace->ActiveScene() && journal);
                AddCanvasActions(menu, key, part);
            }
            if (part && !part->scripts.empty())
                menu.addAction("Add without its behavior", [this, key] { PlaceWithoutBehavior(key); });
            const auto target = SelectedEntity();
            const auto* entity = target.empty() || !workspace || !workspace->ActiveScene() ? nullptr
                                 : workspace->ActiveScene()->FindEntity(target);
            if (!canvas && part && entity)
                menu.addAction(Q((part->scripts.empty() ? "Give " + Named(*entity) + " this look"
                                                        : "Give " + Named(*entity) + " this behavior")),
                               [this, key, target] { (void)Give(key, target); });
        }
        menu.addSeparator();
        const bool favorite = history.IsFavorite(key);
        auto* star = menu.addAction(favorite ? "Remove from favorites" : "Add to favorites", [this, key]
        {
            const bool now = history.ToggleFavorite(key);
            Populate();
            ShowNotice(now ? "Added to your favorites. They are on the Library's first page, in every project."
                           : "Taken out of your favorites.");
        });
        star->setObjectName(QStringLiteral("SagaKitFavoriteAction"));
        if (Current() == kRecentTab)
            menu.addAction("Remove from Recent", [this, key] { history.Forget(key); Populate(); });
        if (key.rfind("mine/", 0) == 0) AddMineActions(menu, key);
        menu.exec(at);
    }

    // ─── Suggestions and quick insert ───────────────────────────────────

    /// What to add next, for the open scene: what works with the part added
    /// last, then what the scene's parts need around them.
    std::vector<ToolboxSuggestion> Suggestions(std::optional<bool> twoD) const
    {
        if (!workspace || !workspace->ActiveScene()) return {};
        std::vector<std::string> used;
        for (const auto& use : ProjectUses().parts) used.push_back(use.key);
        // Anything solid is ground a jumping player can stand on.
        for (const auto& entity : workspace->ActiveScene()->Entities())
            if (std::any_of(entity.components.begin(), entity.components.end(),
                            [](const auto& component) { return component.type == "Collider"; }))
            {
                used.push_back("saga/solid-block");
                break;
            }
        const auto& recent = history.Recent();
        const std::string last = recent.empty() ? std::string{} : recent.front();
        // The part added last counts only while the scene still has it.
        const bool stillThere = std::find(used.begin(), used.end(), last) != used.end();
        return ToolboxSuggestions(entries, used, stillThere ? last : std::string{}, twoD);
    }

    void AddSuggestionCard(const KitItem& part, const std::string& reason)
    {
        QString tip = "<b>" + Q(part.displayName).toHtmlEscaped() + "</b><br>" + Q(reason).toHtmlEscaped();
        if (!part.description.empty()) tip += "<br>" + Q(part.description).toHtmlEscaped();
        tip += "<br><i>Click, then click in the scene to place it. Double-click adds it at once.</i>";
        AddCard(PartIcon(part), part.displayName, part.key, tip, reason, PartTag(part));
    }

    QPointer<QFrame> quickInsert;

    /// A search box over the scene: type, then Enter adds the first match
    /// where the scene view looks. Escape closes it.
    void OpenQuickInsert(QWidget* over)
    {
        if (quickInsert) quickInsert->close();
        QWidget* host = over ? over : widget;
        auto* frame = new QFrame(host->window(), Qt::Popup);
        frame->setObjectName(QStringLiteral("SagaKitQuickInsert"));
        frame->setAttribute(Qt::WA_DeleteOnClose);
        frame->setFrameShape(QFrame::StyledPanel);
        auto* rows = new QVBoxLayout(frame);
        rows->setContentsMargins(8, 8, 8, 8);
        auto* box = new QLineEdit(frame);
        box->setObjectName(QStringLiteral("SagaKitQuickInsertSearch"));
        box->setPlaceholderText("Add to the scene: type what you want");
        auto* found = new QListWidget(frame);
        found->setObjectName(QStringLiteral("SagaKitQuickInsertResults"));
        found->setMinimumHeight(220);
        rows->addWidget(box);
        rows->addWidget(found);
        const auto fill = [this, found](const QString& text)
        {
            found->clear();
            const auto twoD = SceneIsTwoDimensional();
            std::vector<const ToolboxEntry*> matches;
            if (text.trimmed().isEmpty())
            {
                for (const auto& suggestion : Suggestions(twoD)) matches.push_back(suggestion.entry);
                for (const auto& key : history.Recent())
                    if (const auto* entry = FindToolboxEntry(entries, key)) matches.push_back(entry);
            }
            else
            {
                ToolboxQuery query;
                query.text = text.trimmed().toStdString();
                query.category = "";
                query.fitsTwoDimensional = twoD;
                for (const auto& shelf : SearchToolbox(entries, query, &history))
                    for (const auto* entry : shelf.entries) matches.push_back(entry);
                // Saved parts too.
                ToolboxQuery mine = query;
                mine.category = "my-kit";
                for (const auto& shelf : SearchToolbox(entries, mine, &history))
                    for (const auto* entry : shelf.entries) matches.push_back(entry);
                // What the name itself says comes first: the whole name, then a name that starts so.
                const QString typed = text.trimmed();
                const auto rank = [&typed](const ToolboxEntry* entry)
                {
                    const QString title = Q(entry->title);
                    if (title.compare(typed, Qt::CaseInsensitive) == 0) return 0;
                    if (title.startsWith(typed, Qt::CaseInsensitive)) return 1;
                    if (title.contains(typed, Qt::CaseInsensitive)) return 2;
                    return 3;
                };
                std::stable_sort(matches.begin(), matches.end(),
                                 [&rank](const ToolboxEntry* a, const ToolboxEntry* b) { return rank(a) < rank(b); });
            }
            // An explicit request can start a drawing without opening the Kit.
            // Keep empty searches and ordinary part suggestions in their usual order.
            const auto request = text.trimmed().toLower();
            if (workspace && workspace->IsOpen() &&
                (request == "draw" || request == "paint" || request == "canvas" || request == "saga canvas"))
            {
                auto* draw = new QListWidgetItem(drawing->icon(), QStringLiteral("Saga Canvas"), found);
                draw->setData(kKeyRole, QStringLiteral("command/draw"));
            }
            std::set<std::string> shown;
            for (const auto* entry : matches)
            {
                if (found->count() >= 12 || !shown.insert(entry->key).second) continue;
                if (entry->kind == ToolboxKind::Picture) continue; // pictures are copied, not placed
                auto* row = new QListWidgetItem(Q(entry->title + (entry->tagline.empty() ? "" : "  ·  " + entry->tagline)), found);
                row->setData(kKeyRole, Q(entry->key));
                if (const auto* part = FindPart(entry->key)) row->setIcon(PartIcon(*part));
                else if (const auto* item = assets && entry->key.starts_with("asset/") ? assets->Find(entry->key.substr(6))
                                                                                        : nullptr)
                    row->setIcon(Picture(*assets, *item));
            }
            if (found->count() > 0) found->setCurrentRow(0);
        };
        QObject::connect(box, &QLineEdit::textChanged, frame, fill);
        const auto add = [this, frame, found]
        {
            auto* row = found->currentItem();
            if (!row) return;
            const auto key = row->data(kKeyRole).toString().toStdString();
            frame->close();
            if (key == "command/draw")
            {
                // Let the popup finish closing before entering the modal event loop.
                QTimer::singleShot(0, lifetime.get(), [this] { drawing->click(); });
                return;
            }
            if (key.rfind("asset/", 0) == 0)
            {
                std::optional<KitPlacementAt> at;
                if (viewCentre)
                    if (const auto centre = viewCentre()) at = KitPlacementAt{*centre, 0.0f, false};
                (void)AddModel(key.substr(6), at);
            }
            else Place(key);
        };
        QObject::connect(box, &QLineEdit::returnPressed, frame, add);
        QObject::connect(found, &QListWidget::itemActivated, frame, [add](QListWidgetItem*) { add(); });
        box->installEventFilter(new KitQuickInsertKeys(box, found));
        fill({});
        frame->resize(360, 300);
        const QPoint centre = host->mapToGlobal(host->rect().center());
        frame->move(centre - QPoint(180, 150));
        frame->show();
        box->setFocus();
        quickInsert = frame;
    }

    // ─── In this project ────────────────────────────────────────────────

    std::vector<KitItem> AllParts() const
    {
        std::vector<KitItem> all = sagaItems;
        all.insert(all.end(), backpack.begin(), backpack.end());
        return all;
    }

    KitProjectUses ProjectUses() const
    {
        if (!workspace || !workspace->ActiveScene()) return {};
        return FindKitUses(*workspace, AllParts(), assets ? &*assets : nullptr);
    }

    QIcon ProjectModelIcon(const std::string& id)
    {
        if (const auto* item = assets ? assets->Find(id) : nullptr) return Picture(*assets, *item);
        if (const auto image = RenderModelPicture(id, Meshes(), 96)) return IconFromPicture(*image, 96);
        return MakeEditorIcon(EditorIcon::Model, EditorIconSurface::Theme, EditorIconColor::Category, 48);
    }

    void AddProjectUses(const QString& text)
    {
        const auto uses = ProjectUses();
        const auto matches = [&text](const std::string& title)
        { return text.isEmpty() || Q(title).contains(text, Qt::CaseInsensitive); };
        std::vector<const KitUse*> shown;
        for (const auto& use : uses.parts)
            if (matches(use.title)) shown.push_back(&use);
        if (!shown.empty()) AddHeader("In this scene", shown.size());
        for (const auto* use : shown)
        {
            const auto copies = use->entityIds.size();
            std::string tagline = std::to_string(copies) + (copies == 1 ? " copy" : " copies");
            if (use->OutOfDate()) tagline += ", update ready";
            QString tip = "<b>" + Q(use->title).toHtmlEscaped() + "</b><br>" + Q(tagline).toHtmlEscaped() +
                          "<br><i>Double-click to select them. Right-click to update or replace them.</i>";
            QIcon icon;
            if (const auto* part = FindPart(use->key)) icon = PartIcon(*part);
            else if (const auto* item = assets && use->key.starts_with("asset/") ? assets->Find(use->key.substr(6))
                                                                               : nullptr)
                icon = Picture(*assets, *item);
            AddCard(icon, use->title, "use/" + use->key, tip, tagline,
                    use->OutOfDate() ? QStringLiteral("UPDATE") : QString());
        }
        std::vector<const KitModelUse*> models;
        for (const auto& model : uses.models)
            if (matches(model.id) || (EditorDocumentWorkspace::IsImportedModelId(model.id) &&
                                     matches(ImportedModelTitle(model)))) models.push_back(&model);
        if (!models.empty()) AddHeader("Models kept in this project", models.size());
        for (const auto* model : models)
        {
            const auto* item = assets ? assets->Find(model->id) : nullptr;
            const bool isDrawing = model->id.starts_with("drawing.");
            const bool imported = EditorDocumentWorkspace::IsImportedModelId(model->id);
            const std::string title = imported ? ImportedModelTitle(*model)
                : isDrawing ? model->id.substr(8) : item ? item->title : model->id;
            const std::string tagline = model->objects == 0 ? std::string("Not used")
                : "On " + std::to_string(model->objects) + (model->objects == 1 ? " object" : " objects");
            QString tip = "<b>" + Q(title).toHtmlEscaped() + "</b><br>" + Q(tagline).toHtmlEscaped();
            if (isDrawing) tip += "<br><i>Double-click to edit. Right-click to add to the scene.</i>";
            else if (imported) tip += "<br><i>Double-click to place another copy in a 3D scene.</i>";
            else if (model->objects == 0) tip += "<br><i>Right-click to take it out of the project.</i>";
            AddCard(ProjectModelIcon(model->id), title, "model/" + model->id, tip, tagline,
                    model->objects == 0 ? QStringLiteral("UNUSED") : QString());
        }
        if (cards->count() == 0)
            ShowEmpty(text.isEmpty() ? "Nothing from the Kit is in this scene yet."
                                     : "Nothing in this project matches \"" + text.toStdString() + "\".");
    }

    const KitUse* FindUse(const KitProjectUses& uses, const std::string& key) const
    {
        for (const auto& use : uses.parts)
            if (use.key == key) return &use;
        return nullptr;
    }

    void SelectCopies(const std::string& key)
    {
        const auto uses = ProjectUses();
        const auto* use = FindUse(uses, key);
        if (!use || !selection || !workspace || !workspace->ActiveScene()) return;
        std::vector<SelectableId> ids;
        for (const auto& id : use->entityIds) ids.push_back(SceneSelectionId(workspace->ActiveScene()->SceneId(), id));
        selection->SetSelection(std::move(ids));
        ShowNotice("Selected the " + std::to_string(use->entityIds.size()) + " " + use->title +
                   (use->entityIds.size() == 1 ? " copy." : " copies."));
    }

    void ReplaceCopies(const std::string& key, const std::string& withKey)
    {
        const auto uses = ProjectUses();
        const auto* use = FindUse(uses, key);
        const auto* with = FindPart(withKey);
        if (!use || !with || !workspace || !journal) return;
        const auto dressed = KitItemInScene(*workspace, *with, Assets(), DecodeModelPng, nullptr);
        auto result = ReplaceKitCopies(*workspace, *journal, use->entityIds, dressed);
        if (!result.entityId)
        {
            ShowNotice(result.failure);
            return;
        }
        Used(withKey);
        ModelsChanged(*with, dressed);
        Populate();
        ShowNotice(result.note);
    }

    void AddProjectActions(QMenu& menu, const std::string& key)
    {
        if (key.rfind("use/", 0) == 0)
        {
            const auto partKey = key.substr(4);
            const auto uses = ProjectUses();
            const auto* use = FindUse(uses, partKey);
            if (!use) return;
            const auto copies = use->entityIds.size();
            auto* select = menu.addAction(Q("Select the " + std::to_string(copies) +
                                            (copies == 1 ? " copy" : " copies")), [this, partKey] { SelectCopies(partKey); });
            select->setObjectName(QStringLiteral("SagaKitSelectCopies"));
            if (use->OutOfDate())
            {
                auto* update = menu.addAction(Q("Update to version " + std::to_string(use->newestVersion)),
                                              [this, partKey] { ReplaceCopies(partKey, partKey); });
                update->setObjectName(QStringLiteral("SagaKitUpdateCopies"));
            }
            if (const auto* with = FindPart(lastChosenPart); with && lastChosenPart != partKey)
            {
                auto* replace = menu.addAction(Q("Replace every copy with " + with->displayName),
                    [this, partKey, withKey = lastChosenPart] { ReplaceCopies(partKey, withKey); });
                replace->setObjectName(QStringLiteral("SagaKitReplaceCopies"));
            }
            return;
        }
        if (key.rfind("model/", 0) == 0)
        {
            const auto id = key.substr(6);
            if (id.starts_with("drawing."))
            {
                menu.addAction("Edit drawing...", [this, id] { EditDrawing(id); })
                    ->setObjectName("SagaKitEditDrawing");
                menu.addAction("Add to scene", [this, id] { AddDrawing(id); })
                    ->setObjectName("SagaKitAddDrawing");
                if (journal && SceneIsTwoDimensional().value_or(false))
                    menu.addAction("Arrange drawing layers...", [this]
                    {
                        if (!workspace || !journal) return;
                        if (auto draft = OpenDrawingLayers(*workspace)) EditAssembly(std::move(*draft));
                    })->setObjectName("SagaKitNewLayers");
            }
            else if (EditorDocumentWorkspace::IsImportedModelId(id))
            {
                menu.addAction("Add to scene", [this, id] { AddImportedModel(id); })
                    ->setObjectName("SagaKitAddImportedModel");
            }
            else if (workspace && workspace->OpenDrawing(id))
            {
                menu.addAction("Design a copy...", [this, id] { EditDrawing(id); })
                    ->setObjectName("SagaKitCopyProfile");
            }
            const auto uses = ProjectUses();
            for (const auto& model : uses.models)
                if (model.id == id && model.objects == 0)
                {
                    const bool isDrawing = id.starts_with("drawing.");
                    auto* remove = menu.addAction(isDrawing ? "Delete drawing..." : "Take out of the project", [this, id, isDrawing]
                    {
                        if (!workspace) return;
                        if (isDrawing)
                        {
                            const auto original = workspace;
                            const auto before = original->OpenDrawing(id);
                            if (!before || before->copyOnly)
                            {
                                ShowNotice("This drawing is in use or its source is unavailable.");
                                return;
                            }
                            if (QMessageBox::question(widget, "Delete drawing?",
                                "Permanently delete " + Q(id.substr(8)) + " and its source file?",
                                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes ||
                                workspace != original) return;
                            const auto now = workspace->OpenDrawing(id);
                            if (!now || now->copyOnly || before->source != now->source)
                            {
                                ShowNotice("The drawing changed. Nothing was deleted.");
                                return;
                            }
                        }
                        if (auto problem = workspace->UnregisterStaticModel(id); !problem.empty())
                        {
                            ShowNotice(problem);
                            return;
                        }
                        if (runCommand) runCommand("saga.command.package.refresh");
                        partPictures.clear();
                        Populate();
                        ShowNotice("Took " + id + " out of the project. Nothing used it.");
                    });
                    remove->setObjectName(QStringLiteral("SagaKitRemoveModel"));
                }
        }
    }

    // ─── My Kit ─────────────────────────────────────────────────────────

    std::optional<KitPartDetails> AskDetails(const std::string& title, const KitPartDetails& now)
    {
        const auto folders = BackpackFolders(backpackFolder);
        if (askDetails) return askDetails(title, now, folders);
        QDialog dialog(widget);
        dialog.setWindowTitle(Q(title));
        auto* form = new QFormLayout(&dialog);
        auto* name = new QLineEdit(Q(now.name), &dialog);
        auto* folder = new QComboBox(&dialog);
        folder->setEditable(true);
        folder->addItem(QString());
        for (const auto& known : folders) folder->addItem(Q(known));
        folder->setCurrentText(Q(now.folder));
        folder->lineEdit()->setPlaceholderText("No folder");
        auto* description = new QLineEdit(Q(now.description), &dialog);
        description->setPlaceholderText("What it does, in a sentence");
        form->addRow("Name", name);
        form->addRow("Folder", folder);
        form->addRow("Description", description);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        form->addRow(buttons);
        if (dialog.exec() != QDialog::Accepted) return std::nullopt;
        return KitPartDetails{name->text().trimmed().toStdString(), folder->currentText().trimmed().toStdString(),
                              description->text().trimmed().toStdString()};
    }

    std::filesystem::path AskFile(bool save, const std::string& suggested)
    {
        if (askFile) return askFile(save, suggested);
        const QString filter = QStringLiteral("Saga part (*.sagapart)");
        const QString chosen = save
            ? QFileDialog::getSaveFileName(widget, "Share a part", Q(suggested + kKitPartFileExtension), filter)
            : QFileDialog::getOpenFileName(widget, "Import a part", QString(), filter);
        return chosen.isEmpty() ? std::filesystem::path{} : std::filesystem::path(chosen.toStdWString());
    }

    void AfterMineChange(const std::string& message)
    {
        partPictures.clear();
        ReloadBackpack();
        Populate();
        ShowNotice(message);
    }

    void AddMineActions(QMenu& menu, const std::string& key)
    {
        const auto* part = FindPart(key);
        if (!part || part->folder.empty()) return;
        menu.addSeparator();
        auto* change = menu.addAction("Rename, describe or file in a folder…", [this, key]
        {
            const auto* found = FindPart(key);
            if (!found) return;
            const auto details = AskDetails("Change " + found->displayName,
                {found->displayName, found->subcategory, found->description});
            if (!details) return;
            const auto name = details->name;
            if (auto problem = ChangeSavedPart(*found, {details->name, details->folder, details->description},
                                               backpackFolder); !problem.empty())
            {
                ShowNotice(problem);
                return;
            }
            AfterMineChange(details->folder.empty() ? "Changed " + name + "."
                                                    : "Changed " + name + ", in the " + details->folder + " folder.");
        });
        change->setObjectName(QStringLiteral("SagaKitChangePart"));
        const auto target = SelectedEntity();
        if (!target.empty())
        {
            auto* update = menu.addAction("Update from the selected object", [this, key, target]
            {
                const auto* found = FindPart(key);
                if (!found || !workspace) return;
                const KitSaveOptions options{found->displayName, found->subcategory, found->description};
                std::filesystem::path folder;
                if (auto problem = SaveToBackpack(*workspace, target, options, backpackFolder, true, &folder);
                    !problem.empty())
                {
                    ShowNotice(problem);
                    return;
                }
                SavePicture(folder);
                AfterMineChange("Updated " + options.name + ". Its earlier version is kept: right-click it to go back.");
            });
            update->setObjectName(QStringLiteral("SagaKitUpdatePart"));
        }
        const auto versions = SavedVersions(*part);
        if (!versions.empty())
        {
            auto* earlier = menu.addMenu("Go back to an earlier version");
            earlier->setObjectName(QStringLiteral("SagaKitVersions"));
            for (const int version : versions)
                earlier->addAction(Q("Version " + std::to_string(version)), [this, key, version]
                {
                    const auto* found = FindPart(key);
                    if (!found) return;
                    const auto name = found->displayName;
                    if (auto problem = RestoreSavedVersion(*found, version); !problem.empty())
                    {
                        ShowNotice(problem);
                        return;
                    }
                    AfterMineChange(name + " is back to version " + std::to_string(version) +
                                    ". The one you had is kept as a version too.");
                });
        }
        auto* share = menu.addAction("Share as a file…", [this, key]
        {
            const auto* found = FindPart(key);
            if (!found) return;
            const auto file = AskFile(true, found->displayName);
            if (file.empty()) return;
            if (auto problem = ExportSavedPart(*found, file); !problem.empty())
            {
                ShowNotice(problem);
                return;
            }
            ShowNotice("Saved " + found->displayName + " as " + file.filename().string() +
                       ". Anyone can add it to their My Kit with Import.");
        });
        share->setObjectName(QStringLiteral("SagaKitSharePart"));
        auto* remove = menu.addAction("Delete from My Kit", [this, key]
        {
            const auto* found = FindPart(key);
            if (!found) return;
            const auto name = found->displayName;
            std::string problem;
            const auto binned = DeleteSavedPart(*found, backpackFolder, &problem);
            if (binned.empty())
            {
                ShowNotice(problem);
                return;
            }
            history.Forget(key);
            deleted = binned;
            AfterMineChange("Deleted " + name + " from My Kit.");
            undoDelete->setVisible(true);
        });
        remove->setObjectName(QStringLiteral("SagaKitDeletePart"));
    }

    void BringBackDeleted()
    {
        undoDelete->setVisible(false);
        const auto name = deleted.stem().string();
        if (auto problem = RestoreSavedPart(deleted, backpackFolder); !problem.empty())
        {
            ShowNotice(problem);
            return;
        }
        deleted.clear();
        AfterMineChange(name + " is back in My Kit.");
    }

    void ImportPart()
    {
        const auto file = AskFile(false, {});
        if (file.empty()) return;
        std::string name;
        if (auto problem = ImportPartFile(file, backpackFolder, {}, &name); !problem.empty())
        {
            ShowNotice(problem);
            return;
        }
        Show(kMineTab);
        AfterMineChange("Added " + name + " to My Kit. It is there in every project.");
    }

    /// Draws a saved part's card picture into its folder, so other
    /// projects show it at once.
    void SavePicture(const std::filesystem::path& folder)
    {
        std::vector<std::string> problems;
        for (const auto& part : LoadBackpack(backpackFolder, &problems))
            if (part.folder == folder)
                if (const auto picture = RenderPartPicture(part, Meshes(), PictureView{192}))
                {
                    const QImage image(picture->rgba8.data(), static_cast<int>(picture->width),
                                       static_cast<int>(picture->height), static_cast<int>(picture->width) * 4,
                                       QImage::Format_RGBA8888);
                    (void)image.save(QString::fromStdWString((folder / kKitItemPictureFile).wstring()), "PNG");
                }
    }

    void SaveSelected()
    {
        const auto entityId = SelectedEntity();
        if (entityId.empty() || !workspace || !workspace->ActiveScene()) return;
        const auto& scene = *workspace->ActiveScene();
        std::vector<std::string> ids;
        for (const auto& entity : scene.Entities())
            if (selection->IsSelected(SceneSelectionId(scene.SceneId(), entity.entityId)))
                ids.push_back(entity.entityId);
        if (ids.size() != selection->Count())
        {
            ShowNotice("Some selected objects are missing. Select the objects again.");
            return;
        }
        const auto* entity = scene.FindEntity(entityId);
        std::string base = entity && !entity->name.empty() ? entity->name : std::string("Part");
        if (ids.size() > 1) base += " Group";
        std::set<std::string> taken;
        for (const auto& part : backpack) taken.insert(part.displayName);
        std::string name = base;
        for (int number = 2; taken.contains(name); ++number) name = base + " " + std::to_string(number);
        std::filesystem::path folder;
        const auto failure = SaveSelectionToBackpack(*workspace, ids, KitSaveOptions{name, {}, {}},
                                                     backpackFolder, false, &folder);
        if (!failure.empty())
        {
            ShowNotice(failure);
            return;
        }
        // Its card picture goes with it, so other projects show it at once.
        SavePicture(folder);
        partPictures.clear();
        ReloadBackpack();
        Show(kMineTab);
        Populate();
        ShowNotice("Saved " + name + " to My Kit, with its C#, models and controls. It is there in every "
                   "project; right-click it to rename it or file it in a folder.");
    }
};

KitPanel::KitPanel() : m_impl(std::make_unique<Impl>()) {}
KitPanel::~KitPanel() = default;

PanelId KitPanel::GetPanelId() const { return "saga.panel.kit"; }
std::string KitPanel::GetTitle() const { return "Kit"; }
QWidget* KitPanel::Widget() const noexcept { return m_impl->widget; }

void KitPanel::OnInit()
{
    m_impl->ReloadHistory();
    m_impl->ReloadBackpack();
    m_impl->Populate();
}

void KitPanel::OnShutdown()
{
    m_impl->StopPointing();
    m_impl->beginPointing = {};
    m_impl->cancelPointing = {};
    m_impl->Detach();
}

void KitPanel::SetDocumentWorkspace(EditorDocumentWorkspace* workspace)
{
    if (m_impl->workspace && m_impl->workspaceSubscription != EditorDocumentWorkspace::InvalidChangeSubscription)
        m_impl->workspace->UnsubscribeChanges(m_impl->workspaceSubscription);
    m_impl->workspaceSubscription = EditorDocumentWorkspace::InvalidChangeSubscription;
    m_impl->workspace = workspace;
    if (workspace)
        m_impl->workspaceSubscription = workspace->SubscribeChanges([impl = m_impl.get()] { impl->WorkspaceChanged(); });
    m_impl->WorkspaceChanged();
}

void KitPanel::SetPictureContent(const std::filesystem::path& root)
{
    auto& kit = *m_impl;
    if (root == kit.pictureContent) return;
    kit.pictureContent = root;
    const bool refresh = kit.pictureMeshes && kit.pictureMeshes->TriedProfiles();
    kit.pictureMeshes.reset();
    if (!refresh && kit.Current() != kProjectTab) return;

    // A profile may have been requested before its first build. Replace
    // the icons in place so a late result cannot lose the user's selection.
    kit.partPictures.clear();
    for (int i = 0; i < kit.cards->count(); ++i)
    {
        auto* card = kit.cards->item(i);
        auto key = card->data(kKeyRole).toString().toStdString();
        if (key.starts_with("use/")) key.erase(0, 4);
        if (key.starts_with("model/"))
            card->setIcon(kit.ProjectModelIcon(key.substr(6)));
        else if (const auto* part = kit.FindPart(key))
            card->setIcon(kit.PartIcon(*part));
    }
    const auto drawingId = kit.ProjectDrawingId();
    const auto* part = kit.CurrentPart();
    if (!drawingId.empty() || part)
    {
        const bool turned = kit.previewTurned;
        const auto yaw = kit.previewYaw;
        kit.previewedId.clear();
        if (!drawingId.empty()) kit.ShowDrawingPreview(drawingId);
        else kit.UpdatePartPreview(*part);
        if (turned)
        {
            kit.previewTurned = true;
            kit.previewYaw = yaw;
            kit.DrawTurnedPreview();
        }
    }
}

void KitPanel::SetUndoRedoStack(UndoRedoStack* journal) noexcept
{
    m_impl->journal = journal;
}

void KitPanel::SetSelectionManager(SelectionManager* selection)
{
    if (m_impl->selection && m_impl->selectionSubscribed)
        m_impl->selection->Unsubscribe(m_impl->selectionSubscription);
    m_impl->selectionSubscribed = false;
    m_impl->selection = selection;
    if (selection)
    {
        m_impl->selectionSubscription =
            selection->Subscribe([impl = m_impl.get()](const auto&) { impl->UpdateSave(); });
        m_impl->selectionSubscribed = true;
    }
    m_impl->UpdateSave();
}

void KitPanel::EditAppearance(const std::string& entityId)
{
    m_impl->EditAppearance(entityId);
}

void KitPanel::RefreshCanvas()
{
    m_impl->RefreshAppearance();
}

void KitPanel::SetCommandRunner(std::function<void(const std::string&)> run)
{
    m_impl->runCommand = std::move(run);
}

void KitPanel::SetBackpackFolder(const std::filesystem::path& folder)
{
    m_impl->backpackFolder = folder;
    m_impl->ReloadHistory();
    m_impl->ReloadBackpack();
    m_impl->Populate();
}

void KitPanel::SetToolboxFolder(const std::filesystem::path& folder)
{
    m_impl->toolboxFolder = folder;
    m_impl->ReloadHistory();
    m_impl->Populate();
}

void KitPanel::SetSagaAssetsFolder(const std::filesystem::path& folder)
{
    m_impl->assetsFolder = folder;
    m_impl->assetsLoaded = false;
    m_impl->pictures.clear();
    m_impl->partPictures.clear();
    m_impl->pictureMeshes.reset();
    m_impl->assets.reset();
    m_impl->Populate();
}

void KitPanel::SetPartDetailsAsker(std::function<std::optional<KitPartDetails>(
    const std::string& title, const KitPartDetails& now, const std::vector<std::string>& folders)> ask)
{
    m_impl->askDetails = std::move(ask);
}

void KitPanel::OpenQuickInsert(QWidget* over)
{
    if (over) m_impl->quickInsertOver = over;
    m_impl->OpenQuickInsert(m_impl->quickInsertOver);
}

void KitPanel::SetQuickInsertHost(QWidget* over) { m_impl->quickInsertOver = over; }

void KitPanel::SetPartFileAsker(std::function<std::filesystem::path(bool save, const std::string& suggestedName)> ask)
{
    m_impl->askFile = std::move(ask);
}

void KitPanel::SetPointPlacer(std::function<void(const std::string&, float, PlaceAtPoint, std::function<void()>)> begin,
                              std::function<void()> cancel)
{
    m_impl->StopPointing();
    m_impl->beginPointing = std::move(begin);
    m_impl->cancelPointing = std::move(cancel);
}

void KitPanel::SetTilePainter(std::function<void(const std::string&, const std::string&)> paint)
{
    m_impl->paintTiles = std::move(paint);
}

std::string KitPanel::PlacingKey() const { return m_impl->pointingKey; }

bool KitPanel::GiveToObject(const std::string& sceneEntityId)
{
    const auto key = m_impl->pointingKey;
    if (key.empty()) return false;
    return m_impl->Give(key, sceneEntityId);
}

void KitPanel::SetViewCentre(std::function<std::optional<std::array<float, 3>>()> centre)
{
    m_impl->viewCentre = std::move(centre);
}

} // namespace SagaEditor
