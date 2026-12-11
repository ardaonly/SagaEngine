// SPDX-License-Identifier: MPL-2.0
#include "Launcher/SagaMainWindow.h"

#include "App/SagaAppConfig.h"
#include "Launcher/SagaNewProjectDialog.h"
#include "Projects/SagaProjectCatalog.h"
#include "SagaEditor/Authoring/AuthoringMode.h"
#include "SagaEditor/Commands/CommandRegistry.h"
#include "SagaEditor/Host/EditorHost.h"
#include "SagaEditor/Panels/CustomizeWorkspacePanel.h"
#include "SagaEditor/Preferences/EditorPreferences.h"
#include "SagaEditor/Project/ProjectManager.h"
#include "SagaEditor/Project/SagaProjectKitClient.h"
#include "SagaEditor/Shell/EditorWorkspaceSession.h"
#include "SagaEditor/Shell/EditorShell.h"
#include "SagaEditor/Themes/BuiltinThemes.h"
#include "SagaEditor/Themes/ThemeRegistry.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditor/Workspaces/UserWorkspace.h"
#include "SagaEditorQt/CustomizeEditorDialog.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"
#include "SagaEditorQt/QtSettingsStore.h"
#include "SagaEditorQt/QtUIMainWindow.h"
#include "SagaEditorQt/WorkModeWidgets.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCloseEvent>
#include <QDateTime>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <iostream>
#include <iterator>

namespace SagaProduct
{
namespace
{
QString Bounded(QString text, qsizetype limit)
{
    if (text.size() <= limit) return text;
    text.truncate(limit);
    return text + "\n…";
}

void ShowProjectFailure(
    QWidget* parent, const QString& title, const QString& summary,
    const std::vector<SagaEditor::DocumentDiagnostic>& diagnostics,
    const SagaEditor::ToolProcessResult* process = nullptr)
{
    QMessageBox message(QMessageBox::Warning, title, summary, QMessageBox::Ok, parent);
    if (!diagnostics.empty())
    {
        message.setInformativeText(Bounded(
            QString::fromStdString(diagnostics.front().message), 512));
        QString details;
        for (const auto& diagnostic : diagnostics)
        {
            details += QString::fromStdString(diagnostic.code + ": " + diagnostic.message);
            if (!diagnostic.path.empty())
                details += "\nPath: " + QString::fromStdString(diagnostic.path.string());
            details += "\n\n";
        }
        if (process && process->exitCode >= 0)
            details += "Exit code: " + QString::number(process->exitCode) + "\n";
        if (process && !process->diagnosticMessage.empty())
            details += QString::fromStdString(process->diagnosticMessage) + "\n";
        if (process && !process->standardError.empty())
            details += "\n" + QString::fromStdString(process->standardError);
        message.setDetailedText(Bounded(details.trimmed(), 4096));
        std::cerr << "Saga: " << summary.toStdString() << '\n'
                  << details.trimmed().toStdString() << '\n';
    }
    message.exec();
}

void ShowProjectCreationFailure(
    QWidget* parent, const SagaEditor::ProjectToolResult& result)
{
    ShowProjectFailure(parent, "New Project", "Project creation failed.",
                       result.diagnostics, &result.process);
}

std::filesystem::path RecentPath()
{
    const QString root = QStandardPaths::writableLocation(
        QStandardPaths::AppConfigLocation);
    return std::filesystem::path(root.toStdString()) / "recent_projects.json";
}

SagaEditor::ProjectWorkflowPrompts MakeProjectWorkflowPrompts(QMainWindow* parent)
{
    SagaEditor::ProjectWorkflowPrompts prompts;
    prompts.chooseExistingProject = [parent]()
        -> std::optional<std::filesystem::path>
    {
        const QString path = QFileDialog::getOpenFileName(
            parent, "Open Saga Project", {}, "Saga Project (*.sagaproj)");
        if (path.isEmpty())
            return std::nullopt;
        return std::filesystem::path(path.toStdString());
    };
    prompts.requestNewProject = [parent]()
        -> std::optional<SagaEditor::ProjectCreationPrompt>
    {
        return SagaNewProjectDialog::Ask(parent);
    };
    prompts.confirmDirtyDocuments =
        [parent](const std::vector<std::string>& documentIds)
    {
        QString detail;
        for (const auto& id : documentIds)
            detail += QString::fromStdString(id) + QLatin1Char('\n');
        QMessageBox box(
            QMessageBox::Warning,
            "Save changes?",
            "You have unsaved changes. Save them before you go on?",
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
            parent);
        box.setObjectName(QStringLiteral("SagaSaveChangesPrompt"));
        box.setInformativeText("If you don't save, your changes are lost.");
        box.button(QMessageBox::Discard)->setText("Don't save");
        box.setDetailedText(detail.trimmed());
        box.setDefaultButton(QMessageBox::Save);
        const auto decision = box.exec();
        if (decision == QMessageBox::Save)
            return SagaEditor::DirtyDocumentDecision::SaveAll;
        if (decision == QMessageBox::Discard)
            return SagaEditor::DirtyDocumentDecision::Discard;
        return SagaEditor::DirtyDocumentDecision::Cancel;
    };
    prompts.confirmRecovery =
        [parent](const std::vector<std::string>& documentIds)
    {
        QString detail;
        for (const auto& id : documentIds)
            detail += QString::fromStdString(id) + QLatin1Char('\n');
        QMessageBox box(QMessageBox::Question, "Recover unsaved changes?",
            "Saga closed before your last changes were saved.", QMessageBox::NoButton, parent);
        box.setObjectName(QStringLiteral("SagaRecoveryPrompt"));
        box.setInformativeText("Recover them to carry on where you left off, or discard them.");
        auto* recover = box.addButton("Recover", QMessageBox::AcceptRole);
        auto* discard = box.addButton("Discard", QMessageBox::DestructiveRole);
        box.addButton(QMessageBox::Cancel)->hide();
        box.setDefaultButton(recover);
        box.setDetailedText(detail.trimmed());
        (void)box.exec();
        if (box.clickedButton() == recover)
            return SagaEditor::RecoveryDecision::Recover;
        if (box.clickedButton() == discard)
            return SagaEditor::RecoveryDecision::Discard;
        return SagaEditor::RecoveryDecision::Later;
    };
    return prompts;
}
}

SagaMainWindow::SagaMainWindow(std::filesystem::path productExecutable,
                               std::filesystem::path initialProject,
                               std::string initialAuthoringMode,
                               QWidget* parent)
    : QMainWindow(parent), executable_(std::move(productExecutable)),
      initialProject_(std::move(initialProject)),
      authoringMode_(std::move(initialAuthoringMode))
{
    setWindowTitle("Saga");
    resize(1600, 900);
    settings_ = std::make_unique<SagaEditor::QtSettingsStore>();
    authoringModes_ = std::make_unique<SagaEditor::EditorWorkModeService>();
    if (!authoringModes_->Init(*settings_, authoringMode_))
        (void)authoringModes_->Init(*settings_);
    authoringMode_ = authoringModes_->Active().id;
    // Home uses the same theme as the editor, before any project is open.
    themeRegistry_ = std::make_unique<SagaEditor::ThemeRegistry>();
    themeRegistry_->RegisterBuiltinThemes();
    ApplyPersonalPresentation();
    (void)themeRegistry_->Apply(settings_->GetString(
        SagaEditor::EditorWorkModeService::AppearanceSettingKey,
        SagaEditor::kDefaultThemeName));
    stack_ = new QStackedWidget(this);
    setCentralWidget(stack_);
    BuildHome();
    // Open the startup project once the event loop runs, so a failure dialog
    // has a visible parent window instead of appearing before it.
    if (!initialProject_.empty())
        QTimer::singleShot(0, this, [this] { (void)OpenProject(initialProject_); });
}

SagaMainWindow::~SagaMainWindow()
{
    if (editor_)
        editor_->Unmount();
}

SagaMainWindowState SagaMainWindow::State() const noexcept { return state_; }

namespace
{
// A card that behaves like a button: the whole surface is clickable.
class ClickableCard final : public QFrame
{
public:
    explicit ClickableCard(std::function<void()> onClick, QWidget* parent)
        : QFrame(parent), onClick_(std::move(onClick))
    {
        SagaEditor::SetStyleRole(this, onClick_ ? "clickableCard" : "card");
        if (onClick_)
            setCursor(Qt::PointingHandCursor);
    }

protected:
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (onClick_ && event->button() == Qt::LeftButton && rect().contains(event->pos()))
            onClick_();
        QFrame::mouseReleaseEvent(event);
    }

private:
    std::function<void()> onClick_;
};

QLabel* IconLabel(SagaEditor::EditorIcon icon, int size, QWidget* parent,
                  SagaEditor::EditorIconColor color = SagaEditor::EditorIconColor::Category)
{
    auto* label = new QLabel(parent);
    label->setPixmap(SagaEditor::MakeEditorIcon(
        icon, SagaEditor::EditorIconSurface::Theme, color, size).pixmap(size, size));
    label->setFixedSize(size, size);
    return label;
}

QLabel* RoleLabel(const QString& text, const char* role, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    SagaEditor::SetStyleRole(label, role);
    return label;
}

QString RelativeTime(const std::string& utc)
{
    const QDateTime when = QDateTime::fromString(QString::fromStdString(utc), Qt::ISODate);
    if (!when.isValid())
        return {};
    const qint64 days = when.toLocalTime().date().daysTo(QDate::currentDate());
    if (days <= 0) return QStringLiteral("Today");
    if (days == 1) return QStringLiteral("Yesterday");
    if (days < 7) return QStringLiteral("%1 days ago").arg(days);
    return QLocale().toString(when.toLocalTime().date(), QLocale::ShortFormat);
}
} // namespace

void SagaMainWindow::BuildHome()
{
    home_ = new QWidget(stack_);
    home_->setObjectName("SagaHomePage");
    auto* row = new QHBoxLayout(home_);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);

    // ── Dark sidebar ────────────────────────────────────────────────────────
    auto* sidebar = new QWidget(home_);
    sidebar->setObjectName("SagaHomeSidebar");
    sidebar->setAttribute(Qt::WA_StyledBackground);
    SagaEditor::SetStyleRole(sidebar, "sidebar");
    sidebar->setFixedWidth(216);
    auto* side = new QVBoxLayout(sidebar);
    side->setContentsMargins(0, 24, 0, 16);
    side->setSpacing(0);
    auto* brandRow = new QHBoxLayout();
    brandRow->setContentsMargins(16, 0, 16, 0);
    brandRow->setSpacing(8);
    auto* logo = new QLabel(sidebar);
    logo->setObjectName("SagaHomeLogo");
    logo->setPixmap(SagaEditor::MakeSagaLogo(true, 24));
    logo->setFixedSize(24, 24);
    brandRow->addWidget(logo);
    brandRow->addWidget(RoleLabel(QStringLiteral("Saga"), "sidebarBrand", sidebar), 1);
    side->addLayout(brandRow);
    auto* version = RoleLabel(QStringLiteral("Version %1").arg(
        QString::fromLatin1(SagaBuildVersionString())), "sidebarMuted", sidebar);
    version->setContentsMargins(16, 2, 16, 0);
    side->addWidget(version);
    side->addSpacing(24);

    auto* pages = new QStackedWidget(home_);
    pages->setObjectName("SagaHomePages");
    auto* navigation = new QButtonGroup(home_);
    navigation->setExclusive(true);
    const auto addNav = [&](const QString& text, SagaEditor::EditorIcon icon,
                            const char* objectName, QWidget* page)
    {
        auto* button = new QPushButton(text, sidebar);
        button->setObjectName(objectName);
        button->setCheckable(true);
        button->setIcon(SagaEditor::MakeEditorIcon(icon, SagaEditor::EditorIconSurface::Dark,
                                                   SagaEditor::EditorIconColor::Mono));
        button->setIconSize(QSize(16, 16));
        SagaEditor::SetButtonKind(button, "sidebar");
        navigation->addButton(button);
        const int index = pages->addWidget(page);
        QObject::connect(button, &QPushButton::clicked, pages,
            [pages, index] { pages->setCurrentIndex(index); });
        return button;
    };
    auto* projectsNav = addNav(QStringLiteral("Projects"), SagaEditor::EditorIcon::OpenFolder,
        "SagaHomeNavProjects", BuildProjectsPage(pages));
    side->addWidget(projectsNav);
    side->addWidget(addNav(QStringLiteral("Learn"), SagaEditor::EditorIcon::Learn,
        "SagaHomeNavLearn", BuildLearnPage(pages)));
    side->addStretch();
    side->addWidget(addNav(QStringLiteral("Settings"), SagaEditor::EditorIcon::Settings,
        "SagaHomeNavSettings", BuildSettingsPage(pages)));
    projectsNav->setChecked(true);
    pages->setCurrentIndex(0);

    row->addWidget(sidebar);
    row->addWidget(pages, 1);
    stack_->addWidget(home_);
    stack_->setCurrentWidget(home_);
    RefreshRecents();
}

QWidget* SagaMainWindow::BuildProjectsPage(QWidget* parent)
{
    auto* scroll = new QScrollArea(parent);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* page = new QWidget(scroll);
    SagaEditor::SetStyleRole(page, "page");
    page->setAttribute(Qt::WA_StyledBackground);
    scroll->setWidget(page);
    auto* outer = new QHBoxLayout(page);
    outer->setContentsMargins(32, 32, 32, 32);
    auto* column = new QVBoxLayout();
    column->setSpacing(0);
    outer->addLayout(column, 1);
    outer->addStretch(0);
    page->setMaximumWidth(QWIDGETSIZE_MAX);

    column->addWidget(RoleLabel(QStringLiteral("Projects"), "pageTitle", page));
    column->addSpacing(4);
    column->addWidget(RoleLabel(QStringLiteral("Start a new game or continue where you left off."),
        "muted", page));
    column->addSpacing(24);

    // ── Call to action ──────────────────────────────────────────────────────
    auto* callout = new QFrame(page);
    SagaEditor::SetStyleRole(callout, "callout");
    auto* calloutRow = new QHBoxLayout(callout);
    calloutRow->setContentsMargins(20, 16, 16, 16);
    auto* calloutText = new QVBoxLayout();
    calloutText->setSpacing(2);
    calloutText->addWidget(RoleLabel(QStringLiteral("What will you make today?"),
        "sectionTitle", callout));
    calloutText->addWidget(RoleLabel(QStringLiteral(
        "Pick a template, give it a name, and Saga opens it ready to play."),
        "onDarkMuted", callout));
    calloutRow->addLayout(calloutText, 1);
    auto* newProject = new QPushButton(QStringLiteral("New project"), callout);
    newProject->setObjectName("SagaHomeNewProject");
    newProject->setIcon(SagaEditor::MakeEditorIcon(SagaEditor::EditorIcon::Add,
                                                   SagaEditor::EditorIconSurface::Dark));
    SagaEditor::SetButtonKind(newProject, "accent");
    calloutRow->addWidget(newProject, 0, Qt::AlignVCenter);
    column->addWidget(callout);
    column->addSpacing(24);
    QObject::connect(newProject, &QPushButton::clicked, this, [this]
    {
        StartNewProject(SagaEditor::ProjectTemplateId::StarterArena);
    });

    // ── Templates ───────────────────────────────────────────────────────────
    column->addWidget(SagaEditor::MakeKickerLabel(QStringLiteral("New project"), page));
    column->addSpacing(8);
    auto* cards = new QHBoxLayout();
    cards->setSpacing(12);
    const auto addCard = [&](SagaEditor::EditorIcon icon, const QString& title,
                             const QString& body, const QString& footnote,
                             const char* objectName, std::function<void()> onClick)
    {
        auto* card = new ClickableCard(std::move(onClick), page);
        card->setObjectName(objectName);
        card->setMinimumWidth(240);
        auto* layout = new QVBoxLayout(card);
        layout->setContentsMargins(16, 16, 16, 16);
        layout->setSpacing(4);
        const bool enabled = card->property("role").toString() == "clickableCard";
        layout->addWidget(IconLabel(icon, 20, card, enabled
            ? SagaEditor::EditorIconColor::Category : SagaEditor::EditorIconColor::Mono));
        layout->addSpacing(8);
        layout->addWidget(RoleLabel(title, enabled ? "sectionTitle" : "faint", card));
        auto* description = RoleLabel(body, enabled ? "muted" : "faint", card);
        description->setWordWrap(true);
        layout->addWidget(description);
        if (!footnote.isEmpty())
        {
            layout->addSpacing(4);
            layout->addWidget(RoleLabel(footnote, "faint", card));
        }
        layout->addStretch();
        cards->addWidget(card, 1);
    };
    addCard(SagaEditor::EditorIcon::Player, QStringLiteral("First game"),
        QStringLiteral("A small arena with a door that opens when you press E. Play it, then change it."),
        {}, "SagaHomeTemplateFirstGame",
        [this] { StartNewProject(SagaEditor::ProjectTemplateId::StarterArena); });
    addCard(SagaEditor::EditorIcon::Part, QStringLiteral("Empty project"),
        QStringLiteral("A ground, a light, a camera and a player start. Build from there."),
        {}, "SagaHomeTemplateEmpty",
        [this] { StartNewProject(SagaEditor::ProjectTemplateId::Empty); });
    cards->addStretch(1);
    column->addLayout(cards);
    column->addSpacing(24);

    // ── Depth ───────────────────────────────────────────────────────────────
    column->addWidget(SagaEditor::MakeKickerLabel(QStringLiteral("How deep do you want to go?"), page));
    column->addSpacing(4);
    column->addWidget(RoleLabel(QStringLiteral(
        "Start simple and go deeper as you learn. Every mode opens the same project."),
        "muted", page));
    column->addSpacing(12);
    auto* modeCards = new QHBoxLayout();
    modeCards->setSpacing(12);
    modes_ = new QButtonGroup(page);
    modes_->setExclusive(true);
    const auto& workModes = authoringModes_->Modes();
    for (std::size_t index = 0; index < workModes.size(); ++index)
    {
        auto* card = SagaEditor::MakeWorkModeCard(workModes[index], page);
        card->setObjectName(QStringLiteral("SagaHomeMode.%1").arg(
            QString::fromStdString(workModes[index].id)));
        modes_->addButton(card, static_cast<int>(index));
        modeCards->addWidget(card, 1);
    }
    modeCards->addWidget(BuildMyLayoutsCard(page), 1);
    column->addLayout(modeCards);
    column->addSpacing(10);
    modeDescription_ = RoleLabel({}, "muted", page);
    modeDescription_->setObjectName("SagaHomeModeDescription");
    modeDescription_->setWordWrap(true);
    column->addWidget(modeDescription_);
    column->addSpacing(4);
    column->addWidget(RoleLabel(QStringLiteral(
        "You can switch any time from the top of the editor. Customize Editor (Ctrl+,) "
        "changes what each mode shows."), "faint", page));
    QObject::connect(modes_, &QButtonGroup::idClicked, this, [this](int index)
    {
        const auto& modes = authoringModes_->Modes();
        if (index < 0 || static_cast<std::size_t>(index) >= modes.size())
            return;
        authoringMode_ = modes[static_cast<std::size_t>(index)].id;
        (void)authoringModes_->SetActive(authoringMode_);
        // A mode card opens the mode's own layout, not a saved one.
        const auto buttons = myLayouts_ ? myLayouts_->buttons() : QList<QAbstractButton*>{};
        if (std::any_of(buttons.begin(), buttons.end(),
                        [](const QAbstractButton* row) { return row->isChecked(); }))
        {
            settings_->Remove(SagaEditor::UserWorkspaceService::SelectionSettingKey);
            settings_->Flush();
        }
        ShowAuthoringMode(authoringMode_);
    });
    ShowAuthoringMode(authoringMode_);
    column->addSpacing(24);

    // ── Recent projects ─────────────────────────────────────────────────────
    auto* recentHeader = new QHBoxLayout();
    recentHeader->addWidget(SagaEditor::MakeKickerLabel(QStringLiteral("Recent"), page));
    recentHeader->addStretch();
    auto* open = new QPushButton(QStringLiteral("Open project…"), page);
    open->setObjectName("SagaHomeOpenProject");
    open->setIcon(SagaEditor::MakeEditorIcon(SagaEditor::EditorIcon::OpenFolder));
    recentHeader->addWidget(open);
    column->addLayout(recentHeader);
    column->addSpacing(8);
    recents_ = new QListWidget(page);
    recents_->setObjectName("SagaHomeRecentProjects");
    recents_->setMinimumHeight(220);
    recents_->setSpacing(0);
    recents_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    column->addWidget(recents_, 1);
    recentsEmpty_ = RoleLabel(QStringLiteral(
        "No projects yet. Create one above, or open a project folder you already have."),
        "faint", page);
    recentsEmpty_->setObjectName("SagaHomeRecentEmpty");
    column->addWidget(recentsEmpty_);
    column->addStretch();

    QObject::connect(open, &QPushButton::clicked, this, [this]
    {
        const QString path = QFileDialog::getOpenFileName(
            this, "Open Saga Project", {}, "Saga Project (*.sagaproj)");
        if (!path.isEmpty())
            (void)OpenProject(path.toStdString());
    });
    QObject::connect(recents_, &QListWidget::itemActivated, this,
        [this](QListWidgetItem* item)
        {
            if (item && (item->flags() & Qt::ItemIsEnabled))
                (void)OpenProject(item->data(Qt::UserRole).toString().toStdString());
        });
    return scroll;
}

QWidget* SagaMainWindow::BuildLearnPage(QWidget* parent)
{
    auto* page = new QWidget(parent);
    SagaEditor::SetStyleRole(page, "page");
    page->setAttribute(Qt::WA_StyledBackground);
    auto* column = new QVBoxLayout(page);
    column->setContentsMargins(32, 32, 32, 32);
    column->setSpacing(0);
    column->addWidget(RoleLabel(QStringLiteral("Learn"), "pageTitle", page));
    column->addSpacing(32);
    column->addWidget(IconLabel(SagaEditor::EditorIcon::Learn, 24, page));
    column->addSpacing(12);
    column->addWidget(RoleLabel(QStringLiteral("Guides are on the way."), "sectionTitle", page));
    column->addSpacing(4);
    column->addWidget(RoleLabel(QStringLiteral(
        "A step-by-step guide to your first game arrives with Saga 0.1.0."), "muted", page));
    column->addStretch();
    return page;
}

QWidget* SagaMainWindow::BuildSettingsPage(QWidget* parent)
{
    auto* page = new QWidget(parent);
    SagaEditor::SetStyleRole(page, "page");
    page->setAttribute(Qt::WA_StyledBackground);
    auto* column = new QVBoxLayout(page);
    column->setContentsMargins(32, 32, 32, 32);
    column->setSpacing(0);
    column->addWidget(RoleLabel(QStringLiteral("Settings"), "pageTitle", page));
    column->addSpacing(24);

    auto* card = new QFrame(page);
    SagaEditor::SetStyleRole(card, "card");
    card->setMaximumWidth(560);
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(4);
    layout->addWidget(SagaEditor::MakeKickerLabel(QStringLiteral("Appearance"), card));
    layout->addWidget(RoleLabel(QStringLiteral("Theme"), "sectionTitle", card));
    layout->addWidget(RoleLabel(QStringLiteral(
        "System follows the Windows light or dark setting. The 3D view stays neutral gray."),
        "muted", card));
    layout->addSpacing(8);
    auto* chips = new QHBoxLayout();
    chips->setSpacing(8);
    themes_ = new QButtonGroup(page);
    themes_->setExclusive(true);
    const std::string active = themeRegistry_->GetPreferenceName();
    const auto addTheme = [&](const QString& label, const char* name, const char* objectName)
    {
        auto* chip = new QPushButton(label, card);
        chip->setObjectName(objectName);
        chip->setProperty("themeName", QString::fromLatin1(name));
        chip->setCheckable(true);
        chip->setChecked(active == name);
        SagaEditor::SetButtonKind(chip, "chip");
        themes_->addButton(chip);
        chips->addWidget(chip);
    };
    addTheme(QStringLiteral("System"), SagaEditor::kSystemThemeName, "SagaSettingsThemeSystem");
    addTheme(QStringLiteral("Light"), SagaEditor::kSwissLightThemeName, "SagaSettingsThemeLight");
    addTheme(QStringLiteral("Dark"), SagaEditor::kSwissDarkThemeName, "SagaSettingsThemeDark");
    chips->addStretch();
    layout->addLayout(chips);
    column->addWidget(card);
    column->addSpacing(12);

    auto* about = new QFrame(page);
    SagaEditor::SetStyleRole(about, "card");
    about->setMaximumWidth(560);
    auto* aboutLayout = new QVBoxLayout(about);
    aboutLayout->setContentsMargins(16, 16, 16, 16);
    aboutLayout->setSpacing(4);
    aboutLayout->addWidget(SagaEditor::MakeKickerLabel(QStringLiteral("About"), about));
    aboutLayout->addWidget(RoleLabel(QStringLiteral("Saga %1").arg(
        QString::fromLatin1(SagaBuildVersionString())), "sectionTitle", about));
    aboutLayout->addWidget(RoleLabel(QStringLiteral(
        "New projects are created in %1 unless you choose another folder.").arg(
        QString::fromStdWString(SagaNewProjectDialog::DefaultLocation().wstring())),
        "muted", about));
    column->addWidget(about);
    column->addStretch();

    QObject::connect(themes_, &QButtonGroup::buttonClicked, this,
        [this](QAbstractButton* button)
        {
            ApplyTheme(button->property("themeName").toString().toStdString());
        });
    return page;
}

void SagaMainWindow::ApplyTheme(const std::string& name)
{
    if (!themeRegistry_->Apply(name))
        return;
    settings_->SetString(SagaEditor::EditorWorkModeService::AppearanceSettingKey,
                         themeRegistry_->GetPreferenceName());
    settings_->Flush();
    // Icons are drawn in theme colors: rebuild the home page.
    RebuildHome();
}

void SagaMainWindow::RebuildHome()
{
    const int page = home_->findChild<QStackedWidget*>("SagaHomePages")->currentIndex();
    auto* old = home_;
    BuildHome();
    stack_->removeWidget(old);
    old->deleteLater();
    auto* pages = home_->findChild<QStackedWidget*>("SagaHomePages");
    pages->setCurrentIndex(page);
    const char* navigation[] = {"SagaHomeNavProjects", "SagaHomeNavLearn", "SagaHomeNavSettings"};
    if (auto* button = home_->findChild<QPushButton*>(navigation[page]))
        button->setChecked(true);
}

void SagaMainWindow::ShowAuthoringMode(const std::string& modeId)
{
    const auto& modes = authoringModes_->Modes();
    for (std::size_t index = 0; index < modes.size(); ++index)
    {
        if (modeId != modes[index].id)
            continue;
        if (auto* card = modes_->button(static_cast<int>(index)))
            card->setChecked(true);
        modeDescription_->setText(QString::fromStdString(modes[index].tagline));
    }
    if (!myLayouts_)
        return;
    // A saved layout stays chosen only while its own mode is.
    const std::string selected = settings_->GetString(
        SagaEditor::UserWorkspaceService::SelectionSettingKey, {});
    for (QAbstractButton* row : myLayouts_->buttons())
    {
        const bool chosen = row->property("workspaceId").toString().toStdString() == selected &&
            row->property("modeId").toString().toStdString() == modeId;
        row->setChecked(chosen);
    }
}

QWidget* SagaMainWindow::BuildMyLayoutsCard(QWidget* parent)
{
    auto* card = new QFrame(parent);
    myLayoutsCard_ = card;
    card->setObjectName(QStringLiteral("SagaHomeMyLayouts"));
    card->setMinimumWidth(200);
    SagaEditor::SetStyleRole(card, "layoutCard");
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(6);
    auto* name = new QLabel(QStringLiteral("My layouts"), card);
    SagaEditor::SetStyleRole(name, "modeName");
    layout->addWidget(name);

    myLayouts_ = new QButtonGroup(card);
    myLayouts_->setExclusive(false);
    std::vector<SagaEditor::WorkspaceDefinition> saved;
    {
        // The same file and checks the editor uses when a project opens.
        SagaEditor::UserWorkspaceService workspaces;
        if (workspaces.Init(*settings_, settings_->ConfigurationRoot(),
                            authoringModes_->Modes()))
            saved = workspaces.State().namedWorkspaces;
    }
    constexpr std::size_t kShownLayouts = 4;
    for (std::size_t index = 0; index < saved.size() && index < kShownLayouts; ++index)
    {
        const auto& workspace = saved[index];
        const SagaEditor::EditorWorkMode* mode = nullptr;
        for (const auto& candidate : authoringModes_->Modes())
            if (candidate.id == workspace.modeId)
                mode = &candidate;
        if (!mode)
            continue;
        auto* row = new QPushButton(card);
        row->setObjectName(QStringLiteral("SagaHomeMyLayout.%1")
                               .arg(QString::fromStdString(workspace.id)));
        row->setProperty("workspaceId", QString::fromStdString(workspace.id));
        row->setProperty("modeId", QString::fromStdString(workspace.modeId));
        row->setCheckable(true);
        row->setText(QString::fromStdString(workspace.displayName));
        row->setToolTip(QStringLiteral("Based on %1").arg(QString::fromStdString(
            mode->shortName.empty() ? mode->displayName : mode->shortName)));
        row->setIcon(SagaEditor::MakeEditorIcon(SagaEditor::WorkModeIcon(mode->iconRole)));
        SagaEditor::SetButtonKind(row, "layoutRow");
        myLayouts_->addButton(row);
        layout->addWidget(row);
        auto* badge = RoleLabel(QStringLiteral("Based on %1").arg(QString::fromStdString(
            mode->shortName.empty() ? mode->displayName : mode->shortName)), "badge", card);
        layout->addWidget(badge, 0, Qt::AlignLeft);
    }
    if (myLayouts_->buttons().isEmpty())
    {
        auto* empty = RoleLabel(QStringLiteral(
            "Your own panel layouts show up here. Save one in the editor from "
            "Customize Editor, under My layouts."), "muted", card);
        empty->setWordWrap(true);
        layout->addWidget(empty);
    }
    else if (saved.size() > kShownLayouts)
    {
        layout->addWidget(RoleLabel(QStringLiteral("%1 more in Customize Editor.")
            .arg(saved.size() - kShownLayouts), "faint", card));
    }
    layout->addStretch(1);

    QObject::connect(myLayouts_, &QButtonGroup::buttonClicked, this,
        [this](QAbstractButton* row)
        {
            const std::string workspaceId = row->property("workspaceId").toString().toStdString();
            const std::string modeId = row->property("modeId").toString().toStdString();
            if (!row->isChecked())
            {
                // Clicking the chosen layout again goes back to the mode's own.
                settings_->Remove(SagaEditor::UserWorkspaceService::SelectionSettingKey);
                settings_->Flush();
                ShowAuthoringMode(authoringMode_);
                return;
            }
            settings_->SetString(SagaEditor::UserWorkspaceService::SelectionSettingKey,
                                 workspaceId);
            settings_->Flush();
            authoringMode_ = modeId;
            (void)authoringModes_->SetActive(authoringMode_);
            ShowAuthoringMode(authoringMode_);
        });
    return card;
}

void SagaMainWindow::RefreshMyLayouts()
{
    QWidget* old = myLayoutsCard_;
    if (!old || !old->parentWidget() || !old->parentWidget()->layout())
        return;
    QWidget* fresh = BuildMyLayoutsCard(old->parentWidget());
    delete old->parentWidget()->layout()->replaceWidget(old, fresh);
    delete old;
    ShowAuthoringMode(authoringMode_);
}

void SagaMainWindow::ApplyPersonalPresentation()
{
    SagaEditor::EditorPreferencesService preferences;
    preferences.Init(*settings_);
    themeRegistry_->SetPresentation(preferences.TextScale(), settings_->GetString(
        SagaEditor::UserWorkspaceService::AppearanceDensitySettingKey, "system"));
}

void SagaMainWindow::StartNewProject(SagaEditor::ProjectTemplateId templateId)
{
    const auto prompt = SagaNewProjectDialog::Ask(this, templateId);
    if (!prompt)
        return;
    const auto result = CreateProject(prompt->destination, prompt->displayName,
                                      prompt->templateId);
    if (!result.passed) ShowProjectCreationFailure(this, result);
}

SagaEditor::ProjectToolResult SagaMainWindow::CreateProject(
    const std::filesystem::path& destination,
    const std::string& displayName,
    SagaEditor::ProjectTemplateId templateId)
{
    const auto toolchain = SagaEditor::ResolveEditorToolchain(executable_);
    auto client = std::make_shared<SagaEditor::SagaProjectKitClient>(
        toolchain.managedRuntime);
    SagaEditor::EditorDocumentWorkspace workspace(std::move(client));
    auto result = workspace.CreateProject(
        SagaEditor::MakeProjectTemplateRequest(
            templateId, destination, displayName, executable_));
    if (!result.passed) return result;
    const auto manifest = result.project.manifestPath;
    workspace.Close();
    if (!OpenProject(manifest))
    {
        result.passed = false;
        result.diagnostics.push_back({
            "Project.Home.EditorTransitionFailed",
            "The project was created, but Saga could not open its Editor workspace.",
            manifest});
    }
    return result;
}

void SagaMainWindow::RefreshRecents()
{
    recents_->clear();
    SagaRecentProjectsStore store(RecentPath());
    for (const auto& recent : store.Load())
    {
        const QString manifest = QString::fromStdString(recent.canonicalManifestPath.string());
        auto* item = new QListWidgetItem(recents_);
        item->setData(Qt::UserRole, manifest);
        item->setToolTip(manifest);
        // The row widget draws the text; the item keeps only the accessible
        // name, so a disabled (missing) item has nothing to paint under it.
        item->setData(Qt::AccessibleTextRole, QString::fromStdString(recent.displayName));

        auto* row = new QWidget(recents_);
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(12, 10, 12, 10);
        layout->setSpacing(12);
        layout->addWidget(IconLabel(SagaEditor::EditorIcon::Folder, 16, row, recent.exists
            ? SagaEditor::EditorIconColor::Category : SagaEditor::EditorIconColor::Mono));
        auto* text = new QVBoxLayout();
        text->setSpacing(2);
        auto* name = new QLabel(QString::fromStdString(recent.displayName), row);
        QFont nameFont = name->font();
        nameFont.setWeight(QFont::Medium);
        name->setFont(nameFont);
        text->addWidget(name);
        text->addWidget(RoleLabel(recent.exists ? manifest :
            QStringLiteral("Missing: %1").arg(manifest), "faint", row));
        layout->addLayout(text, 1);
        layout->addWidget(RoleLabel(RelativeTime(recent.lastOpenedUtc), "faint", row));
        item->setSizeHint(QSize(0, row->sizeHint().height()));
        recents_->setItemWidget(item, row);
        if (!recent.exists)
            item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
    }
    const bool empty = recents_->count() == 0;
    recents_->setVisible(!empty);
    recentsEmpty_->setVisible(empty);
}

bool SagaMainWindow::OpenProject(const std::filesystem::path& project)
{
    if (state_ == SagaMainWindowState::OpeningProject)
        return false;
    state_ = SagaMainWindowState::OpeningProject;
    auto candidate = std::make_unique<SagaEditor::EditorWorkspaceSession>();
    SagaEditor::EditorWorkspaceSessionConfig config;
    config.windowTitle = "Saga";
    config.projectPath = project.string();
    std::error_code pathError;
    config.workspacePath =
        (std::filesystem::is_directory(project, pathError)
             ? project
             : project.parent_path()).string();
    config.authoringModeId = authoringMode_;
    config.runtimeExecutable = executable_.parent_path() / "SagaRuntime";
    config.showOnMount = false;
    config.returnHome = [this] { ReturnHome(); };
    config.workspaceChanged = [this]
    {
        RefreshEditorProjectPresentation();
    };
    config.dirtyChanged = [this](bool dirty)
    {
        editorDirty_ = dirty;
        RefreshWindowTitle();
    };
    config.projectWorkflowPrompts = MakeProjectWorkflowPrompts(this);
    editorDirty_ = false;
    auto window = std::make_unique<SagaEditor::QtUIMainWindow>(*this, *stack_);
    if (!candidate->Mount(std::move(window),
                          std::make_unique<SagaEditor::QtSettingsStore>(), config))
    {
        state_ = SagaMainWindowState::Home;
        stack_->setCurrentWidget(home_);
        statusBar()->showMessage("Project could not be opened.");
        ShowProjectFailure(this, "Open Project",
            "Saga could not open this project.", candidate->LastMountDiagnostics());
        return false;
    }

    candidate->GetShell()->RegisterPanel(
        std::make_unique<SagaEditor::CustomizeWorkspacePanel>(
            *candidate->GetHost()),
        SagaEditor::UIDockArea::Right);
    candidate->GetHost()->GetCommandRegistry().Register({
        "saga.command.editor.customize", "Customize Editor…", "View",
        [this, host = candidate->GetHost()]
        {
            // Opened once the click that asked for it has finished, because
            // a toolbar change in the window rebuilds that toolbar.
            QTimer::singleShot(0, this, [this, host]
            {
                if (!editor_ || editor_->GetHost() != host)
                    return;
                SagaEditor::CustomizeEditorDialog dialog(*host, this);
                dialog.exec();
            });
        }});

    const auto* info = candidate->GetHost()->GetDocumentWorkspace().Project();
    if (!info)
    {
        candidate->Unmount();
        state_ = SagaMainWindowState::Home;
        return false;
    }
    editor_ = std::move(candidate);
    RefreshEditorProjectPresentation();
    state_ = SagaMainWindowState::Editor;
    // Ask about edits a crash left behind once the editor is on screen.
    QTimer::singleShot(0, this, [this]
    {
        if (editor_ && editor_->GetShell())
            editor_->GetShell()->OfferRecovery();
    });
    return true;
}

void SagaMainWindow::RefreshEditorProjectPresentation()
{
    if (!editor_ || !editor_->GetHost())
        return;
    const auto* info = editor_->GetHost()->GetDocumentWorkspace().Project();
    if (!info)
        return;
    RefreshWindowTitle();
    SagaLauncherProjectSummary summary;
    summary.projectId = info->projectId;
    summary.displayName = info->name;
    summary.canonicalRoot = info->rootPath;
    summary.canonicalManifestPath = info->manifestPath;
    summary.schemaVersion = static_cast<int>(info->schemaVersion);
    summary.valid = true;
    SagaRecentProjectsStore store(RecentPath());
    std::string error;
    (void)store.Remember(summary, error);
    RefreshRecents();
}

void SagaMainWindow::RefreshWindowTitle()
{
    const auto* info = editor_ && editor_->GetHost() ?
        editor_->GetHost()->GetDocumentWorkspace().Project() : nullptr;
    if (!info)
    {
        setWindowTitle(QStringLiteral("Saga"));
        return;
    }
    // A dot after the name marks unsaved changes.
    QString title = QStringLiteral("Saga — ") + QString::fromStdString(info->name);
    if (editorDirty_)
        title += QStringLiteral(" •");
    setWindowTitle(title);
}

void SagaMainWindow::ReturnHome()
{
    if (!editor_)
        return;
    state_ = SagaMainWindowState::ReturningHome;
    editor_->Unmount();
    editor_.reset();
    editorDirty_ = false;
    menuBar()->clear();
    setWindowTitle("Saga");
    (void)authoringModes_->Init(*settings_);
    authoringMode_ = authoringModes_->Active().id;
    ShowAuthoringMode(authoringMode_);
    // The editor may have switched the theme; the home icons follow it.
    const std::string storedTheme = SagaEditor::CanonicalThemeName(settings_->GetString(
        SagaEditor::EditorWorkModeService::AppearanceSettingKey, SagaEditor::kDefaultThemeName));
    ApplyPersonalPresentation();
    // Layouts saved in the editor show on the home page right away.
    if (storedTheme != themeRegistry_->GetPreferenceName())
        ApplyTheme(storedTheme);
    else
        RefreshMyLayouts();
    stack_->setCurrentWidget(home_);
    RefreshRecents();
    statusBar()->showMessage("Home");
    state_ = SagaMainWindowState::Home;
}

void SagaMainWindow::closeEvent(QCloseEvent* event)
{
    if (!editor_ || editor_->CanCloseWorkspace())
        event->accept();
    else
        event->ignore();
}
} // namespace SagaProduct
