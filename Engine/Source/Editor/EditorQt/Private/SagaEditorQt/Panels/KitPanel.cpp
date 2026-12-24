// SPDX-License-Identifier: MPL-2.0
/// @file KitPanel.cpp
/// @brief Qt backend of the Kit. The public header lives outside UI/Qt/
///        (Panels/KitPanel.h); Qt headers are permitted only here.

#include "SagaEditor/Panels/KitPanel.h"

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/Kit/SagaAssets.h"
#include "SagaEditor/Panels/HierarchyPanel.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/SceneEditing/TilemapBrush.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"
#include "KitCardDelegate.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QAction>
#include <QButtonGroup>
#include <QBuffer>
#include <QByteArray>
#include <QComboBox>
#include <QImage>
#include <QPainter>
#include <QImageReader>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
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
    kSagaTab = 0,
    kAssetsTab = 1,
    kMineTab = 2,
    kObjectsTab = 3,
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

std::optional<SagaModelImage> DecodeModelPng(const std::vector<std::uint8_t>& png)
{
    QByteArray data = QByteArray::fromRawData(reinterpret_cast<const char*>(png.data()),
                                              static_cast<qsizetype>(png.size()));
    QBuffer buffer(&data);
    if (!buffer.open(QIODevice::ReadOnly)) return std::nullopt;
    QImageReader reader(&buffer, "png");
    reader.setAutoDetectImageFormat(false);
    const auto size = reader.size();
    if (size.isEmpty() || size.width() > 2048 || size.height() > 2048) return std::nullopt;
    const auto image = reader.read().convertToFormat(QImage::Format_RGBA8888);
    if (image.isNull() || image.size() != size) return std::nullopt;
    SagaModelImage result;
    result.width = static_cast<std::uint32_t>(image.width());
    result.height = static_cast<std::uint32_t>(image.height());
    result.rgba8.reserve(result.width * result.height * 4U);
    for (int y = 0; y < image.height(); ++y)
    {
        const auto* row = image.constScanLine(y);
        result.rgba8.insert(result.rgba8.end(), row, row + image.width() * 4);
    }
    return result;
}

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

struct KitPanel::Impl
{
    QWidget* widget = nullptr;
    QLineEdit* search = nullptr;
    QTabBar* sections = nullptr;
    QComboBox* category = nullptr;
    QListWidget* cards = nullptr;
    KitCardDelegate* cardDelegate = nullptr;
    QLabel* notice = nullptr;
    QToolButton* save = nullptr;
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
    std::string previewedId;
    QToolButton* packages = nullptr;
    QLabel* caption = nullptr;
    QFrame* divider = nullptr;
    /// True while the Kit is a tall column beside the scene.
    bool column = true;
    QStackedWidget* pages = nullptr;
    std::function<void(const std::string&)> runCommand;
    std::function<void(const std::string&, float, KitPanel::PlaceAtPoint, std::function<void()>)> beginPointing;
    std::function<void()> cancelPointing;
    std::string pointingKey; ///< The part being placed by pointing.
    std::function<void(const std::string&, const std::string&)> paintTiles;
    std::string chosenTile; ///< The Tiles card last clicked, kept chosen.

    /// In Quick the scene's objects are the first tab of the strip: the
    /// same cards, selection, Duplicate and Delete as the Hierarchy's.
    std::unique_ptr<HierarchyPanel> objects;
    QPointer<QWidget> objectsPage;
    /// What was typed in the search box on each tab.
    std::map<int, QString> searchTexts;
    int shownSection = kSagaTab;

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
        sections->setDrawBase(false);
        const auto addSection = [this](Section section, const char* title, const char* tip)
        {
            const int index = sections->addTab(QString::fromLatin1(title));
            sections->setTabData(index, static_cast<int>(section));
            sections->setTabToolTip(index, QString::fromLatin1(tip));
        };
        addSection(kSagaTab, "Kit", "Ready-made parts with their behavior. Double-click to add one.");
        addSection(kAssetsTab, "Assets", "Characters, props, models and backdrops to copy into your project.");
        addSection(kMineTab, "My Kit", "Parts you saved. They are here in every project.");
        top->addWidget(sections);
        divider = new QFrame(widget);
        SetStyleRole(divider, "kitDivider");
        divider->setFixedSize(1, 18);
        top->addWidget(divider);
        caption = new QLabel(widget);
        caption->setObjectName("SagaKitCaption");
        SetStyleRole(caption, "muted");
        top->addWidget(caption);
        top->addStretch(1);
        category = new QComboBox(widget);
        category->setObjectName("SagaKitCategory");
        category->setToolTip("Show one kind of asset");
        top->addWidget(category);
        save = new QToolButton(widget);
        save->setObjectName("SagaKitSave");
        save->setText("Save selected to My Kit");
        save->setToolTip("Keep the selected object, its children and their C# files as a part "
                         "you can add to any project.");
        save->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        BindThemedIcon(save, [this](const QIcon& icon) { save->setIcon(icon); }, EditorIcon::Save,
                       EditorIconSurface::Theme, EditorIconColor::Mono);
        top->addWidget(save);
        search = new QLineEdit(widget);
        search->setObjectName("SagaKitSearch");
        search->setPlaceholderText("Search the Kit");
        search->setClearButtonEnabled(true);
        search->setMinimumWidth(160);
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

        pages = new QStackedWidget(widget);
        pages->setObjectName("SagaKitPages");
        cards = new QListWidget(pages);
        cards->setObjectName("SagaKitCards");
        cards->setViewMode(QListWidget::IconMode);
        cardDelegate = new KitCardDelegate(cards);
        cards->setItemDelegate(cardDelegate);
        cards->setGridSize(KitCardDelegate::CardSize());
        cards->setIconSize(QSize(36, 36));
        cards->setResizeMode(QListWidget::Adjust);
        cards->setMovement(QListWidget::Static);
        cards->setUniformItemSizes(true);
        cards->setMouseTracking(true);
        cards->setFrameShape(QFrame::NoFrame);
        cards->setSelectionMode(QAbstractItemView::SingleSelection);
        cards->setContextMenuPolicy(Qt::CustomContextMenu);
        // Under the scene the Kit is one row of cards that scrolls sideways;
        // in a tall column the cards wrap.
        cards->setFlow(QListView::LeftToRight);
        cards->installEventFilter(new KitWrapWatcher(cards));
        pages->addWidget(cards);
        auto* body = new QBoxLayout(QBoxLayout::LeftToRight);
        body->setSpacing(12);
        body->addWidget(pages, 1);
        auto* parts = BuildPreview();
        body->addWidget(preview);
        layout->addLayout(body, 1);
        // Under the scene the Kit is a wide strip: one header row, and the
        // asset preview beside the cards in three columns. In a tall column
        // the header takes two rows, its buttons show only their icons and
        // the preview stands under the cards, one part above the next, so
        // the Kit fits beside the scene, as in the editor design.
        widget->installEventFilter(new KitShapeWatcher(widget,
            [this, top, findRow, body, parts](bool tall)
            {
                // Three narrow cards to a row in the column, the wide ones in the strip.
                cardDelegate->SetCompact(tall);
                cards->setGridSize(tall ? KitCardDelegate::CompactCardSize() : KitCardDelegate::CardSize());
                body->setDirection(tall ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
                parts->setDirection(tall ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
                QBoxLayout* row = tall ? findRow : top;
                for (QWidget* item : std::initializer_list<QWidget*>{category, save, search, packages})
                {
                    top->removeWidget(item);
                    findRow->removeWidget(item);
                    row->addWidget(item, item == search ? 1 : 0);
                }
                search->setMaximumWidth(tall ? QWIDGETSIZE_MAX : 220);
                column = tall;
                const bool onObjects = Current() == kObjectsTab && objectsPage;
                divider->setVisible(!tall && !onObjects);
                caption->setVisible(!tall && !onObjects);
                for (QToolButton* button : {save, packages})
                    button->setToolButtonStyle(tall ? Qt::ToolButtonIconOnly
                                                    : Qt::ToolButtonTextBesideIcon);
            }));

        notice = new QLabel(widget);
        notice->setObjectName("SagaKitNotice");
        notice->setWordWrap(true);
        notice->setTextInteractionFlags(Qt::TextSelectableByMouse);
        notice->setVisible(false);
        layout->addWidget(notice);


        QObject::connect(search, &QLineEdit::textChanged, [this] { Populate(); });
        QObject::connect(sections, &QTabBar::currentChanged, [this] { SwitchSection(); });
        QObject::connect(category, &QComboBox::currentIndexChanged, [this] { Populate(); });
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
        QObject::connect(cards, &QListWidget::currentItemChanged, preview, [this] { UpdateSave(); });
        QObject::connect(placeModel, &QToolButton::clicked, [this] { UseModel(); });
        QObject::connect(save, &QToolButton::clicked, [this] { SaveSelected(); });
        QObject::connect(packages, &QToolButton::clicked, [this]
        { if (runCommand) runCommand("saga.command.view.packages"); });
        BindThemedIcon(cards, [this](const QIcon&) { Populate(); }, EditorIcon::Part);
    }

    ~Impl()
    {
        Detach();
        // The objects' widget is a child of the Kit's. Stop the panel while
        // its widget lives, then take the widget away with it.
        if (objects && objectsPage)
        {
            objects->OnShutdown();
            QWidget* page = objectsPage;
            objects.reset();
            delete page;
        }
        else (void)objects.release(); // Its widget is already gone with the Kit's.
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
        parts->addWidget(previewPicture, 0, Qt::AlignTop);

        auto* about = new QVBoxLayout();
        about->setSpacing(4);
        about->addWidget(MakeKickerLabel("Asset preview", preview));
        previewTitle = new QLabel(preview);
        previewTitle->setObjectName("SagaKitPreviewTitle");
        about->addWidget(previewTitle);
        previewKind = new QLabel(preview);
        previewKind->setObjectName("SagaKitPreviewKind");
        SetStyleRole(previewKind, "muted");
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
        auto* heading = new QLabel("Use this model", preview);
        heading->setObjectName("SagaKitPreviewUse");
        use->addWidget(heading);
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

    void UpdatePreview()
    {
        const auto* item = CurrentModel();
        preview->setVisible(item != nullptr);
        if (!item) return;
        const auto* catalog = Assets();
        if (previewedId != item->id)
        {
            previewedId = item->id;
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
        ShowNotice(placed.entityId ? placed.note : placed.failure);
    }

    // ─── Sections ────────────────────────────────────────────────────────────

    [[nodiscard]] int Current() const
    {
        const int index = sections->currentIndex();
        return index < 0 ? kSagaTab : sections->tabData(index).toInt();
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

    void ShowObjectsTab(bool on)
    {
        const bool shown = sections->count() > 0 && sections->tabData(0).toInt() == kObjectsTab;
        if (on == shown) return;
        if (on)
        {
            if (!objects)
            {
                objects = std::make_unique<HierarchyPanel>();
                objects->SetStripView(true);
                objects->SetDocumentWorkspace(workspace);
                objects->SetSelectionManager(selection);
                objects->SetUndoRedoStack(journal);
                objects->OnInit();
                objectsPage = objects->Widget();
                objectsPage->setObjectName("SagaKitObjects");
                pages->addWidget(objectsPage);
            }
            const QSignalBlocker blocker(sections);
            sections->insertTab(0, "Objects");
            sections->setTabData(0, static_cast<int>(kObjectsTab));
            sections->setTabToolTip(0, "Every object in this scene. Click one to choose it.");
        }
        else
        {
            if (Current() == kObjectsTab) Show(kSagaTab);
            const QSignalBlocker blocker(sections);
            sections->removeTab(0);
        }
        SwitchSection();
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
            if (sections->tabData(index).toInt() == kSagaTab) kit = index;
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
            if (Current() == kTilesTab) Show(kSagaTab);
            const QSignalBlocker blocker(sections);
            sections->removeTab(at);
            chosenTile.clear();
        }
    }

    void WorkspaceChanged()
    {
        SyncTilesTab();
        // The tiles follow the scene's tilemap, so a new tile shows at once.
        if (Current() == kTilesTab) Populate();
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
            category->blockSignals(true);
            category->clear();
            category->addItem("All kinds", QString());
            if (assets)
                for (const auto& group : assets->categories)
                    category->addItem(Q(group.title), Q(group.id));
            category->blockSignals(false);
        }
        return assets ? &*assets : nullptr;
    }

    void ReloadBackpack()
    {
        std::vector<std::string> problems;
        backpack = LoadBackpack(backpackFolder, &problems);
        if (!problems.empty())
            ShowNotice("Some saved parts could not be read: " + problems.front());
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
        card->setToolTip(tip);
        card->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
    }

    void AddParts(const std::vector<KitItem>& parts, const QString& text)
    {
        for (const auto& part : parts)
        {
            if (!text.isEmpty() && !Q(part.displayName).contains(text, Qt::CaseInsensitive) &&
                !Q(part.description).contains(text, Qt::CaseInsensitive)) continue;
            QString tip = "<b>" + Q(part.displayName).toHtmlEscaped() + "</b>";
            if (!part.tagline.empty()) tip += "<br>" + Q(part.tagline).toHtmlEscaped();
            if (!part.description.empty()) tip += "<br>" + Q(part.description).toHtmlEscaped();
            if (part.objects.size() > 1) tip += "<br>" + QString::number(part.objects.size()) + " objects";
            tip += "<br><i>Double-click to add it to the scene.</i>";
            AddCard(MakeEditorIcon(IconForPart(part), EditorIconSurface::Theme,
                                   EditorIconColor::Category, 48),
                    part.displayName, part.key, tip, part.tagline, PartTag(part));
        }
    }

    void Populate()
    {
        const int tab = Current();
        const bool onObjects = tab == kObjectsTab && objectsPage;
        // The objects tab is the scene itself: no caption, kinds or Packages.
        // In a column the sections already say what they hold.
        divider->setVisible(!onObjects && !column);
        caption->setVisible(!onObjects && !column);
        packages->setVisible(!onObjects);
        search->setPlaceholderText(onObjects ? "Find in scene" : "Search the Kit");
        if (onObjects)
        {
            category->setVisible(false);
            ShowNotice({});
            objects->SetSearchText(search->text().trimmed().toStdString());
            pages->setCurrentWidget(objectsPage);
            UpdateSave();
            return;
        }
        pages->setCurrentWidget(cards);
        cards->clear();
        category->setVisible(tab == kAssetsTab);
        caption->setText(tab == kSagaTab ? "Ready-to-use objects" :
                         tab == kTilesTab ? "Paint the floor and walls" :
                         tab == kAssetsTab ? "Models and pictures" : "Parts you saved");
        const QString text = search->text().trimmed();
        if (tab == kSagaTab) AddParts(sagaItems, text);
        else if (tab == kTilesTab) AddTiles(text);
        else if (tab == kMineTab)
        {
            AddParts(backpack, text);
            if (backpack.empty() && text.isEmpty())
                ShowNotice("Nothing saved yet. Select an object and press Save selected to My Kit.");
        }
        else if (const auto* catalog = Assets())
        {
            const auto filter = category->currentData().toString().toStdString();
            for (const auto* item : SearchSagaAssets(*catalog, text.toStdString(), filter))
            {
                const auto* source = catalog->Source(item->source);
                QString tip = "<b>" + Q(item->title).toHtmlEscaped() + "</b><br>" +
                    Q(catalog->CategoryTitle(item->category)).toHtmlEscaped();
                QStringList parts;
                if (!item->models.empty()) parts << "3D model";
                if (!item->costumes.empty())
                    parts << (item->costumes.size() == 1 ? QString("2D picture")
                                                         : QString::number(item->costumes.size()) + " 2D looks");
                if (!item->clips.empty()) parts << QString::number(item->clips.size()) + " animations";
                tip += " · " + parts.join(", ");
                if (source) tip += "<br>" + Q(source->title).toHtmlEscaped() + ", " + Q(source->license);
                if (!item->models.empty())
                    tip += "<br>Select it to see how to use the model in a 3D scene.";
                tip += "<br><i>Double-click to copy it into your project.</i>";
                AddCard(Picture(*catalog, *item), item->title, "asset/" + item->id, tip,
                        parts.isEmpty() ? std::string{} : parts.front().toStdString());
            }
        }
        else ShowNotice(assetsProblem);
        UpdateSave();
    }

    const SagaAssetItem* CurrentModel() const
    {
        if (Current() != kAssetsTab || !assets || !cards->currentItem()) return nullptr;
        const auto key = cards->currentItem()->data(kKeyRole).toString().toStdString();
        const auto* item = key.starts_with("asset/") ? assets->Find(key.substr(6)) : nullptr;
        return item && !item->models.empty() ? item : nullptr;
    }

    void UpdateSave()
    {
        UpdatePreview();
        const bool canSave = Current() != kAssetsTab && !SelectedEntity().empty();
        // Saving belongs to My Kit, where the saved parts show.
        save->setVisible(Current() == kMineTab);
        save->setEnabled(canSave);
    }

    void ShowNotice(const std::string& text)
    {
        notice->setText(Q(text));
        notice->setVisible(!text.empty());
    }

    // ─── Actions ─────────────────────────────────────────────────────────────

    void Use(const std::string& key)
    {
        if (key.rfind("tile/", 0) == 0) { ChooseTile(key); return; }
        StopPointing();
        if (key.rfind("asset/", 0) == 0) CopyAsset(key.substr(6), SagaAssetParts::All);
        else Place(key);
    }

    /// One click on a part's card: place it by pointing in the scene.
    void Point(const std::string& key)
    {
        if (key.rfind("tile/", 0) == 0) { ChooseTile(key); return; }
        if (!beginPointing || key.rfind("asset/", 0) == 0) return;
        const auto* part = FindPart(key);
        if (!part) return;
        if (!workspace || !workspace->ActiveScene() || !journal)
        {
            ShowNotice("Open a project with a scene to add parts.");
            return;
        }
        if (key == pointingKey) return; // a second click on the same card
        StopPointing();
        const bool twoDimensional = workspace->ActiveScene()->Dimension() == SceneDimension::TwoD;
        pointingKey = key;
        ShowNotice("Click in the scene to place " + part->displayName + ". R turns it, Esc cancels.");
        auto begin = beginPointing;
        begin(part->displayName, KitItemFootprint(*part, twoDimensional),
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
        const auto* part = FindPart(key);
        if (!part || !workspace || !workspace->ActiveScene() || !journal) return false;
        KitPlacementAt at;
        at.position = position;
        at.turnDegrees = turnDegrees;
        at.twoDimensional = workspace->ActiveScene()->Dimension() == SceneDimension::TwoD;
        const auto placed = PlaceKitItem(*workspace, *journal, *part, std::nullopt, at);
        if (!placed.entityId)
        {
            ShowNotice(placed.failure);
            return false;
        }
        if (selection && workspace->ActiveScene())
            selection->SetSelection(SceneSelectionId(workspace->ActiveScene()->SceneId(), *placed.entityId));
        if (!placed.note.empty()) ShowNotice(placed.note);
        return true;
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
        const auto placed = PlaceKitItem(*workspace, *journal, *part, std::nullopt);
        if (!placed.entityId)
        {
            ShowNotice(placed.failure);
            return;
        }
        if (selection && workspace->ActiveScene())
            selection->SetSelection(SceneSelectionId(workspace->ActiveScene()->SceneId(), *placed.entityId));
        ShowNotice(placed.note);
    }

    void AddModel(const std::string& id)
    {
        const auto* catalog = Assets();
        const auto* item = catalog ? catalog->Find(id) : nullptr;
        if (!item) return;
        if (!workspace || !journal)
        {
            ShowNotice("Open a project with a 3D scene to add a model.");
            return;
        }
        const auto placed = PlaceSagaModel(*workspace, *journal, *catalog, *item, DecodeModelPng);
        if (!placed.entityId)
        {
            ShowNotice(placed.failure);
            return;
        }
        if (selection && workspace->ActiveScene())
            selection->SetSelection(SceneSelectionId(workspace->ActiveScene()->SceneId(), *placed.entityId));
        // The model is now listed in the project file, so the lock follows it.
        if (runCommand) runCommand("saga.command.package.refresh");
        ShowNotice(placed.note);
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
        ShowNotice(item->title + " is in your project at " + copied.folder.generic_string() +
                   ". Keep this credit with your game: " + copied.credit + ".");
    }

    void ShowMenu(const std::string& key, const QPoint& at)
    {
        if (key.rfind("tile/", 0) == 0) return; // a tile has nothing more to do
        QMenu menu(cards);
        if (key.rfind("asset/", 0) == 0)
        {
            const std::string id = key.substr(6);
            const auto* catalog = Assets();
            const auto* item = catalog ? catalog->Find(id) : nullptr;
            if (!item) return;
            if (!item->models.empty())
                menu.addAction("Add to scene", [this, id] { AddModel(id); });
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
        }
        menu.exec(at);
    }

    void SaveSelected()
    {
        const auto entityId = SelectedEntity();
        if (entityId.empty() || !workspace || !workspace->ActiveScene()) return;
        const auto* entity = workspace->ActiveScene()->FindEntity(entityId);
        std::string base = entity && !entity->name.empty() ? entity->name : std::string("Part");
        std::set<std::string> taken;
        for (const auto& part : backpack) taken.insert(part.displayName);
        std::string name = base;
        for (int number = 2; taken.contains(name); ++number) name = base + " " + std::to_string(number);
        const auto failure = SaveToBackpack(*workspace, entityId, name, backpackFolder);
        if (!failure.empty())
        {
            ShowNotice(failure);
            return;
        }
        ReloadBackpack();
        Show(kMineTab);
        Populate();
        ShowNotice("Saved " + name + " to My Kit. It is there in every project.");
    }
};

KitPanel::KitPanel() : m_impl(std::make_unique<Impl>()) {}
KitPanel::~KitPanel() = default;

PanelId KitPanel::GetPanelId() const { return "saga.panel.kit"; }
std::string KitPanel::GetTitle() const { return "Kit"; }
QWidget* KitPanel::Widget() const noexcept { return m_impl->widget; }

void KitPanel::OnInit()
{
    m_impl->ReloadBackpack();
    m_impl->Populate();
}

void KitPanel::OnShutdown()
{
    m_impl->StopPointing();
    m_impl->beginPointing = {};
    m_impl->cancelPointing = {};
    m_impl->Detach();
    if (m_impl->objects) m_impl->objects->OnShutdown();
}

void KitPanel::SetDocumentWorkspace(EditorDocumentWorkspace* workspace)
{
    if (m_impl->workspace && m_impl->workspaceSubscription != EditorDocumentWorkspace::InvalidChangeSubscription)
        m_impl->workspace->UnsubscribeChanges(m_impl->workspaceSubscription);
    m_impl->workspaceSubscription = EditorDocumentWorkspace::InvalidChangeSubscription;
    m_impl->workspace = workspace;
    if (m_impl->objects) m_impl->objects->SetDocumentWorkspace(workspace);
    if (workspace)
        m_impl->workspaceSubscription = workspace->SubscribeChanges([impl = m_impl.get()] { impl->WorkspaceChanged(); });
    m_impl->WorkspaceChanged();
}

void KitPanel::SetUndoRedoStack(UndoRedoStack* journal) noexcept
{
    m_impl->journal = journal;
    if (m_impl->objects) m_impl->objects->SetUndoRedoStack(journal);
}

void KitPanel::SetSelectionManager(SelectionManager* selection)
{
    if (m_impl->selection && m_impl->selectionSubscribed)
        m_impl->selection->Unsubscribe(m_impl->selectionSubscription);
    m_impl->selectionSubscribed = false;
    m_impl->selection = selection;
    if (m_impl->objects) m_impl->objects->SetSelectionManager(selection);
    if (selection)
    {
        m_impl->selectionSubscription =
            selection->Subscribe([impl = m_impl.get()](const auto&) { impl->UpdateSave(); });
        m_impl->selectionSubscribed = true;
    }
    m_impl->UpdateSave();
}

void KitPanel::SetCommandRunner(std::function<void(const std::string&)> run)
{
    m_impl->runCommand = std::move(run);
}

void KitPanel::SetBackpackFolder(const std::filesystem::path& folder)
{
    m_impl->backpackFolder = folder;
    m_impl->ReloadBackpack();
    m_impl->Populate();
}

void KitPanel::SetSagaAssetsFolder(const std::filesystem::path& folder)
{
    m_impl->assetsFolder = folder;
    m_impl->assetsLoaded = false;
    m_impl->pictures.clear();
    if (m_impl->Current() == kAssetsTab) m_impl->Populate();
}

void KitPanel::SetObjectsTab(bool on) { m_impl->ShowObjectsTab(on); }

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

bool KitPanel::ObjectsTab() const noexcept
{
    return m_impl->sections->count() > 0 && m_impl->sections->tabData(0).toInt() == kObjectsTab;
}

} // namespace SagaEditor
