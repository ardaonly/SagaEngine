// SPDX-License-Identifier: MPL-2.0
/// @file AssetBrowserPanel.cpp
/// @brief Qt backend implementation. The public header lives outside
///        UI/Qt/ (Panels/AssetBrowserPanel.h);
///        Qt headers are permitted only inside this folder. If you
///        need to use Qt for something new, add a sibling here.

#include "SagaEditor/Panels/AssetBrowserPanel.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"

#include <QAction>
#include <QEvent>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QSet>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <filesystem>
#include <map>
#include <vector>
#include <system_error>

namespace SagaEditor
{

namespace
{
constexpr int kKindRole = Qt::UserRole;      ///< "folder", "scene", "script", "packages", "file", "project".
constexpr int kValueRole = Qt::UserRole + 1; ///< The scene id, or the file's path.
constexpr int kIconRole = Qt::UserRole + 2;  ///< The EditorIcon drawn for the row.
/// More files than this in Assets are left out; the panel stays quick.
constexpr int kMostAssets = 400;
} // namespace

// --- Qt widget implementation ------------------------------------------------

struct AssetBrowserPanel::Impl
{
    QWidget*     widget = nullptr;
    QLineEdit*   search = nullptr;
    QTreeWidget* tree = nullptr;
    EditorDocumentWorkspace* workspace = nullptr;
    EditorDocumentWorkspace::ChangeSubscription subscription =
        EditorDocumentWorkspace::InvalidChangeSubscription;
    std::function<void(const std::string&)> openScene;
    std::function<void(CSharpSourceDocument&)> openScript;
    std::function<void()> openPackages;
    /// Folders the creator closed, by name, kept when the list is made again.
    QSet<QString> shut = {QStringLiteral("Assets")};
    bool populating = false;
    /// What the list was made from; typing in a script changes nothing here.
    std::string shownFrom;

    Impl()
    {
        widget = new QWidget();
        widget->setObjectName(QStringLiteral("SagaProjectPanel"));
        auto* layout = new QVBoxLayout(widget);
        layout->setContentsMargins(10, 10, 10, 0);
        layout->setSpacing(8);
        search = new QLineEdit(widget);
        search->setObjectName(QStringLiteral("SagaProjectSearch"));
        search->setPlaceholderText(QStringLiteral("Find files"));
        search->setAccessibleName(QStringLiteral("Find files"));
        search->setClearButtonEnabled(true);
        search->addAction(MakeEditorIcon(EditorIcon::Search, EditorIconSurface::Theme, EditorIconColor::Mono),
                          QLineEdit::LeadingPosition);
        layout->addWidget(search);
        tree = new QTreeWidget(widget);
        tree->setObjectName(QStringLiteral("SagaProjectTree"));
        tree->setAccessibleName(QStringLiteral("Project files"));
        tree->setHeaderHidden(true);
        tree->setIndentation(16);
        tree->setUniformRowHeights(true);
        tree->setFrameShape(QFrame::NoFrame);
        tree->setIconSize(QSize(16, 16));
        tree->setToolTip(QStringLiteral("Double-click to open"));
        layout->addWidget(tree, 1);
        // Icons follow the theme between light and dark.
        BindThemedIcon(tree, [this](const QIcon&) { RefreshIcons(); }, EditorIcon::Folder);

        QObject::connect(tree, &QTreeWidget::itemActivated, tree, [this](QTreeWidgetItem* item, int) { Open(item); });
        QObject::connect(tree, &QTreeWidget::itemExpanded, tree, [this](QTreeWidgetItem* item)
        { if (!populating && search->text().isEmpty()) shut.remove(item->text(0)); });
        QObject::connect(tree, &QTreeWidget::itemCollapsed, tree, [this](QTreeWidgetItem* item)
        { if (!populating && search->text().isEmpty()) shut.insert(item->text(0)); });
        QObject::connect(search, &QLineEdit::textChanged, tree, [this] { Filter(); });
    }

    QTreeWidgetItem* AddRow(QTreeWidgetItem* parent, const QString& text, const char* kind,
                            const QString& value, EditorIcon icon)
    {
        auto* item = parent ? new QTreeWidgetItem(parent, QStringList{text})
                            : new QTreeWidgetItem(tree, QStringList{text});
        item->setData(0, kKindRole, QString::fromLatin1(kind));
        item->setData(0, kValueRole, value);
        item->setData(0, kIconRole, static_cast<int>(icon));
        item->setIcon(0, MakeEditorIcon(icon));
        return item;
    }

    void RefreshIcons()
    {
        for (QTreeWidgetItemIterator it(tree); *it; ++it)
            (*it)->setIcon(0, MakeEditorIcon(static_cast<EditorIcon>((*it)->data(0, kIconRole).toInt())));
    }

    /// The scenes, scripts and controls the list is made from.
    [[nodiscard]] std::string Signature() const
    {
        if (!workspace || !workspace->IsOpen()) return {};
        std::string signature = workspace->Project() ? workspace->Project()->rootPath : std::string{};
        const auto* active = workspace->ActiveScene();
        for (const auto& scene : workspace->Scenes())
            signature += "|s" + scene->SceneId() + (scene.get() == active ? "*" : "");
        for (const auto& script : workspace->Scripts())
            signature += "|c" + script->Snapshot().canonicalSourcePath.generic_string();
        for (const auto& input : workspace->InputMaps())
            signature += "|i" + input->Snapshot().canonicalSourcePath.generic_string();
        return signature;
    }

    void Populate(bool always = false)
    {
        const auto signature = Signature();
        if (!always && signature == shownFrom && tree->topLevelItemCount() > 0) return;
        shownFrom = signature;
        populating = true;
        tree->clear();
        if (!workspace || !workspace->IsOpen()) { populating = false; return; }
        const auto* project = workspace->Project();
        const std::filesystem::path root = project ? std::filesystem::path(project->rootPath) : std::filesystem::path{};
        const auto relative = [&root](const std::filesystem::path& path)
        {
            std::error_code error;
            auto shown = root.empty() ? path.filename() : std::filesystem::relative(path, root, error);
            if (error || shown.empty()) shown = path.filename();
            return shown;
        };

        auto* scenes = AddRow(nullptr, QStringLiteral("Scenes"), "folder", {}, EditorIcon::Folder);
        const auto* active = workspace->ActiveScene();
        for (const auto& scene : workspace->Scenes())
        {
            auto title = QString::fromStdString(scene->SceneId());
            if (!title.isEmpty()) title[0] = title[0].toUpper();
            auto* row = AddRow(scenes, title, "scene", QString::fromStdString(scene->SceneId()), EditorIcon::Part);
            if (scene.get() == active)
            {
                auto font = row->font(0);
                font.setWeight(QFont::DemiBold);
                row->setFont(0, font);
                row->setToolTip(0, QStringLiteral("The open scene"));
            }
        }

        auto* scripts = AddRow(nullptr, QStringLiteral("Scripts"), "folder", {}, EditorIcon::Folder);
        for (const auto& script : workspace->Scripts())
        {
            const auto path = script->Snapshot().canonicalSourcePath;
            auto* row = AddRow(scripts, QString::fromStdString(path.filename().string()), "script",
                               QString::fromStdWString(path.wstring()), EditorIcon::ScriptCSharp);
            row->setToolTip(0, QString::fromStdString(relative(path).generic_string()));
        }

        if (!workspace->InputMaps().empty())
        {
            auto* controls = AddRow(nullptr, QStringLiteral("Controls"), "folder", {}, EditorIcon::Folder);
            for (const auto& input : workspace->InputMaps())
            {
                const auto path = input->Snapshot().canonicalSourcePath;
                AddRow(controls, QString::fromStdString(path.filename().string()), "file",
                       QString::fromStdString(relative(path).generic_string()), EditorIcon::Event);
            }
        }

        // Assets: the project's own Assets folder, as it is on disk.
        if (!root.empty())
        {
            std::error_code error;
            const auto assetsRoot = root / "Assets";
            if (std::filesystem::is_directory(assetsRoot, error))
            {
                auto* assets = AddRow(nullptr, QStringLiteral("Assets"), "folder", {}, EditorIcon::Folder);
                std::map<std::filesystem::path, QTreeWidgetItem*> folders{{assetsRoot, assets}};
                int count = 0;
                std::vector<std::filesystem::path> paths;
                for (auto it = std::filesystem::recursive_directory_iterator(assetsRoot, error);
                     !error && it != std::filesystem::recursive_directory_iterator() && count < kMostAssets;
                     it.increment(error), ++count)
                    paths.push_back(it->path());
                std::sort(paths.begin(), paths.end());
                for (const auto& path : paths)
                {
                    auto* parent = folders.count(path.parent_path()) ? folders[path.parent_path()] : assets;
                    if (std::filesystem::is_directory(path, error))
                        folders[path] = AddRow(parent, QString::fromStdString(path.filename().string()), "folder", {},
                                               EditorIcon::Folder);
                    else
                        AddRow(parent, QString::fromStdString(path.filename().string()), "file",
                               QString::fromStdString(relative(path).generic_string()), EditorIcon::Model);
                }
            }
        }

        AddRow(nullptr, QStringLiteral("Packages"), "packages", {}, EditorIcon::Package)
            ->setToolTip(0, QStringLiteral("Open the project's packages"));
        if (project && !project->manifestPath.empty())
        {
            const std::filesystem::path manifest(project->manifestPath);
            AddRow(nullptr, QString::fromStdString(manifest.filename().string()), "project",
                   QString::fromStdString(manifest.filename().generic_string()), EditorIcon::Model)
                ->setToolTip(0, QStringLiteral("The project file"));
        }
        for (int index = 0; index < tree->topLevelItemCount(); ++index)
        {
            auto* folder = tree->topLevelItem(index);
            folder->setExpanded(!shut.contains(folder->text(0)));
            for (QTreeWidgetItemIterator it(folder); *it; ++it)
                if ((*it)->parent() && (*it)->childCount() > 0) (*it)->setExpanded(!shut.contains((*it)->text(0)));
        }
        populating = false;
        Filter();
    }

    /// Find files: the files whose names hold the words, in their folders.
    void Filter()
    {
        const auto words = search->text().trimmed();
        populating = true;
        std::function<bool(QTreeWidgetItem*)> show = [&](QTreeWidgetItem* item) -> bool
        {
            bool any = false;
            for (int index = 0; index < item->childCount(); ++index) any = show(item->child(index)) || any;
            const bool folder = item->data(0, kKindRole).toString() == QLatin1String("folder");
            const bool match = words.isEmpty() || (!folder && item->text(0).contains(words, Qt::CaseInsensitive));
            const bool shown = words.isEmpty() || match || any;
            item->setHidden(!shown);
            if (!words.isEmpty() && any) item->setExpanded(true);
            else if (words.isEmpty() && item->childCount() > 0) item->setExpanded(!shut.contains(item->text(0)));
            return shown;
        };
        for (int index = 0; index < tree->topLevelItemCount(); ++index) (void)show(tree->topLevelItem(index));
        populating = false;
    }

    void Open(QTreeWidgetItem* item)
    {
        if (!item || !workspace) return;
        const auto kind = item->data(0, kKindRole).toString();
        const auto value = item->data(0, kValueRole).toString();
        if (kind == QLatin1String("scene") && openScene) openScene(value.toStdString());
        else if (kind == QLatin1String("packages") && openPackages) openPackages();
        else if (kind == QLatin1String("script") && openScript)
        {
            const std::filesystem::path path(value.toStdWString());
            for (const auto& script : workspace->Scripts())
                if (script->Snapshot().canonicalSourcePath == path) { openScript(*script); return; }
        }
    }

    void Detach()
    {
        if (workspace && subscription != EditorDocumentWorkspace::InvalidChangeSubscription)
            workspace->UnsubscribeChanges(subscription);
        subscription = EditorDocumentWorkspace::InvalidChangeSubscription;
        workspace = nullptr;
    }
};

// --- AssetBrowserPanel -------------------------------------------------------

AssetBrowserPanel::AssetBrowserPanel()
    : m_impl(std::make_unique<Impl>())
{}

AssetBrowserPanel::~AssetBrowserPanel() { m_impl->Detach(); }

PanelId     AssetBrowserPanel::GetPanelId()      const { return "saga.panel.assetbrowser"; }
std::string AssetBrowserPanel::GetTitle()        const { return "Project"; }
QWidget*    AssetBrowserPanel::Widget() const noexcept { return m_impl->widget; }

void AssetBrowserPanel::OnInit()     { m_impl->Populate(true); }
void AssetBrowserPanel::OnShutdown() { m_impl->Detach(); }

void AssetBrowserPanel::SetWorkspaceRoot(const std::string&)
{
    // The project's own root comes from the workspace.
    m_impl->Populate(true);
}

void AssetBrowserPanel::SetDocumentWorkspace(EditorDocumentWorkspace* workspace)
{
    m_impl->Detach();
    m_impl->workspace = workspace;
    if (workspace)
        m_impl->subscription = workspace->SubscribeChanges(
            [impl = m_impl.get()] { impl->Populate(); });
    m_impl->Populate();
}

void AssetBrowserPanel::SetOpenSceneHandler(std::function<void(const std::string&)> handler)
{
    m_impl->openScene = std::move(handler);
}

void AssetBrowserPanel::SetOpenScriptHandler(std::function<void(CSharpSourceDocument&)> handler)
{
    m_impl->openScript = std::move(handler);
}

void AssetBrowserPanel::SetOpenPackagesHandler(std::function<void()> handler)
{
    m_impl->openPackages = std::move(handler);
}

} // namespace SagaEditor
