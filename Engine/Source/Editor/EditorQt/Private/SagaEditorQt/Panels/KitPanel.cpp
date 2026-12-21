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
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"
#include "KitCardDelegate.h"

#include <QAction>
#include <QBuffer>
#include <QByteArray>
#include <QComboBox>
#include <QImage>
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
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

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
};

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
} // namespace

struct KitPanel::Impl
{
    QWidget* widget = nullptr;
    QLineEdit* search = nullptr;
    QTabBar* sections = nullptr;
    QComboBox* category = nullptr;
    QListWidget* cards = nullptr;
    QLabel* notice = nullptr;
    QToolButton* save = nullptr;
    QToolButton* addModel = nullptr;
    QToolButton* packages = nullptr;
    QLabel* caption = nullptr;
    QFrame* divider = nullptr;
    QStackedWidget* pages = nullptr;
    std::function<void(const std::string&)> runCommand;
    std::function<void(const std::string&, float, KitPanel::PlaceAtPoint, std::function<void()>)> beginPointing;
    std::function<void()> cancelPointing;
    std::string pointingKey; ///< The part being placed by pointing.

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
        addModel = new QToolButton(widget);
        addModel->setObjectName("SagaKitAddModel");
        addModel->setText("Add to scene");
        addModel->setToolTip("Keep this model in the project and place a copy at the scene origin.");
        top->addWidget(addModel);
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

        pages = new QStackedWidget(widget);
        pages->setObjectName("SagaKitPages");
        cards = new QListWidget(pages);
        cards->setObjectName("SagaKitCards");
        cards->setViewMode(QListWidget::IconMode);
        cards->setItemDelegate(new KitCardDelegate(cards));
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
        layout->addWidget(pages, 1);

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
        QObject::connect(cards, &QListWidget::currentItemChanged, addModel, [this] { UpdateSave(); });
        QObject::connect(addModel, &QToolButton::clicked, [this]
        {
            if (const auto* item = CurrentModel()) AddModel(item->id);
        });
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
                 const std::string& tagline = {})
    {
        auto* card = new QListWidgetItem(icon, Q(title), cards);
        card->setData(kKeyRole, Q(key));
        card->setData(kKitCardTaglineRole, Q(tagline));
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
            if (!part.description.empty()) tip += "<br>" + Q(part.description).toHtmlEscaped();
            if (part.objects.size() > 1) tip += "<br>" + QString::number(part.objects.size()) + " objects";
            tip += "<br><i>Double-click to add it to the scene.</i>";
            AddCard(MakeEditorIcon(IconForPart(part), EditorIconSurface::Theme,
                                   EditorIconColor::Category, 48),
                    part.displayName, part.key, tip, part.tagline);
        }
    }

    void Populate()
    {
        const int tab = Current();
        const bool onObjects = tab == kObjectsTab && objectsPage;
        // The objects tab is the scene itself: no caption, kinds or Packages.
        divider->setVisible(!onObjects);
        caption->setVisible(!onObjects);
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
                         tab == kAssetsTab ? "Models and pictures" : "Parts you saved");
        const QString text = search->text().trimmed();
        if (tab == kSagaTab) AddParts(sagaItems, text);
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
                    tip += "<br>Choose Add to scene to place the model in a 3D scene.";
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
        addModel->setVisible(CurrentModel() != nullptr);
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
        StopPointing();
        if (key.rfind("asset/", 0) == 0) CopyAsset(key.substr(6), SagaAssetParts::All);
        else Place(key);
    }

    /// One click on a part's card: place it by pointing in the scene.
    void Point(const std::string& key)
    {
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
        m_impl->workspaceSubscription = workspace->SubscribeChanges([impl = m_impl.get()] { impl->UpdateSave(); });
    m_impl->UpdateSave();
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

std::string KitPanel::PlacingKey() const { return m_impl->pointingKey; }

bool KitPanel::ObjectsTab() const noexcept
{
    return m_impl->sections->count() > 0 && m_impl->sections->tabData(0).toInt() == kObjectsTab;
}

} // namespace SagaEditor
