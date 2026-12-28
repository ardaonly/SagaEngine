// SPDX-License-Identifier: MPL-2.0
#include "Launcher/SagaMainWindow.h"

#include "App/SagaAppConfig.h"
#include "Launcher/SagaFeedbackDialog.h"
#include "Launcher/SagaNewProjectDialog.h"
#include "Launcher/SagaProjectsPage.h"
#include "Launcher/SagaReleaseNotice.h"
#include "Projects/SagaProjectCatalog.h"
#include "SagaEditor/Shell/StudioLayout.h"
#include "SagaEditor/Commands/CommandRegistry.h"
#include "SagaEditor/Host/EditorHost.h"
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
#include "SagaEditorQt/StarterCharacter.h"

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

/// A new 3D or 2D game opens with Sagox in its first scene. The tutorial's
/// First game is made as the tutorial describes it. A project Sagox could
/// not join still opens.
void PrepareNewProject(SagaEditor::EditorDocumentWorkspace& workspace,
                       SagaEditor::ProjectTemplateId templateId)
{
    if (templateId == SagaEditor::ProjectTemplateId::StarterArena)
        return;
    if (const auto problem = SagaEditor::AddStarterCharacterToNewProject(workspace);
        !problem.empty())
        qWarning("Sagox was not added to the new project: %s", problem.c_str());
}

SagaEditor::ProjectWorkflowPrompts MakeProjectWorkflowPrompts(QMainWindow* parent)
{
    SagaEditor::ProjectWorkflowPrompts prompts;
    prompts.prepareNewProject = PrepareNewProject;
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
                               QWidget* parent)
    : QMainWindow(parent), executable_(std::move(productExecutable)),
      initialProject_(std::move(initialProject))
{
    setWindowTitle("Saga");
    resize(1600, 900);
    settings_ = std::make_unique<SagaEditor::QtSettingsStore>();
    SagaEditor::MigrateLegacyEditorPreferences(*settings_);
    // Home uses the same theme as the editor, before any project is open.
    themeRegistry_ = std::make_unique<SagaEditor::ThemeRegistry>();
    themeRegistry_->RegisterBuiltinThemes();
    ApplyPersonalPresentation();
    (void)themeRegistry_->Apply(settings_->GetString(
        SagaEditor::AppearanceSettingKey, SagaEditor::kDefaultThemeName));
    stack_ = new QStackedWidget(this);
    setCentralWidget(stack_);
    BuildHome();
}

bool SagaMainWindow::StartInteractiveSession()
{
    // A modal dialog runs its own event loop. Queue the project only after
    // the user has finished reading startup reports and the preview notice.
    if (!SagaEditorRelease::Current().Confirm(*this, *settings_))
        return false;
    if (!initialProject_.empty())
        QTimer::singleShot(0, this, [this] { (void)OpenProject(initialProject_); });
    return true;
}

SagaMainWindow::~SagaMainWindow()
{
    if (editor_)
        editor_->Unmount();
}

SagaMainWindowState SagaMainWindow::State() const noexcept { return state_; }

namespace
{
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
    const auto preview = SagaEditorRelease::Current().preview;
    if (!preview.isEmpty())
    {
        auto* badge = RoleLabel(preview.toUpper(), "sidebarMuted", sidebar);
        badge->setObjectName(QStringLiteral("SagaHomePreview"));
        badge->setContentsMargins(16, 4, 16, 0);
        side->addWidget(badge);
    }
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
    auto* feedback = new QPushButton(QStringLiteral("Feedback"), sidebar);
    feedback->setObjectName(QStringLiteral("SagaHomeFeedback"));
    feedback->setIcon(SagaEditor::MakeEditorIcon(SagaEditor::EditorIcon::Info,
        SagaEditor::EditorIconSurface::Dark, SagaEditor::EditorIconColor::Mono));
    SagaEditor::SetButtonKind(feedback, "sidebar");
    QObject::connect(feedback, &QPushButton::clicked, this, [this]
    {
        SagaFeedbackDialog(this).exec();
    });
    side->addWidget(feedback);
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
    projects_ = new SagaProjectsPage(scroll);
    scroll->setWidget(projects_);
    projects_->onOpenFile = [this]
    {
        const QString path = QFileDialog::getOpenFileName(
            this, "Open Saga Project", {}, "Saga Project (*.sagaproj)");
        if (!path.isEmpty())
            (void)OpenProject(path.toStdWString());
    };
    projects_->onOpen = [this](const std::filesystem::path& manifest) { (void)OpenProject(manifest); };
    // A moved project is found again where it is now; opening it takes the
    // place of its old entry in Recent.
    projects_->onLocate = [this](const std::filesystem::path& manifest)
    {
        const QString path = QFileDialog::getOpenFileName(
            this, "Where is this project now?", QString::fromStdWString(manifest.parent_path().parent_path().wstring()),
            "Saga Project (*.sagaproj)");
        if (!path.isEmpty())
            (void)OpenProject(path.toStdWString());
    };
    projects_->onCreate = [this](const SagaEditor::ProjectCreationPrompt& prompt)
    {
        const auto result = CreateProject(prompt.destination, prompt.displayName, prompt.templateId);
        if (!result.passed) ShowProjectCreationFailure(this, result);
    };
    return scroll;
}

QWidget* SagaMainWindow::BuildLearnPage(QWidget* parent)
{
    auto* scroll = new QScrollArea(parent);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* page = new QWidget(scroll);
    page->setObjectName("SagaLearnPage");
    SagaEditor::SetStyleRole(page, "page");
    page->setAttribute(Qt::WA_StyledBackground);
    scroll->setWidget(page);
    auto* column = new QVBoxLayout(page);
    column->setContentsMargins(32, 32, 32, 32);
    column->setSpacing(0);
    column->addWidget(RoleLabel(QStringLiteral("Learn"), "pageTitle", page));
    column->addSpacing(24);

    column->addWidget(SagaEditor::MakeKickerLabel(QStringLiteral("Guide"), page));
    column->addSpacing(4);
    column->addWidget(RoleLabel(QStringLiteral("Your first game"), "sectionTitle", page));
    column->addSpacing(4);
    auto* intro = RoleLabel(QStringLiteral(
        "Seven short steps, about 15 minutes. You play a small arena, change it, "
        "give an object its own behavior and share the game as a folder."), "muted", page);
    intro->setWordWrap(true);
    column->addWidget(intro);
    column->addSpacing(12);
    auto* start = new QPushButton(QStringLiteral("Start: create the First game project"), page);
    start->setObjectName("SagaLearnStartFirstGame");
    SagaEditor::SetButtonKind(start, "accent");
    QObject::connect(start, &QPushButton::clicked, this, [this]
    {
        StartNewProject(SagaEditor::ProjectTemplateId::StarterArena);
    });
    auto* startRow = new QHBoxLayout();
    startRow->addWidget(start);
    startRow->addStretch();
    column->addLayout(startRow);
    column->addSpacing(24);

    struct Step { const char* title; const char* body; };
    static constexpr Step kSteps[] = {
        {"Create the project",
         "Press the button above, or New project on the Projects page and pick First game. "
         "Give it a name; Saga opens it in the editor."},
        {"Play it",
         "Press Play at the top. Walk with W A S D and press E near the door to open it. "
         "Press Stop (the same button) to come back to the editor."},
        {"Change the scene",
         "Click the door in Hierarchy. In Inspector, change its Position or Scale. "
         "Right-click in Hierarchy and choose Add > Cube, then move it with the gizmo "
         "(W moves, E turns, R scales)."},
        {"Give an object a behavior",
         "Select your cube. In Inspector choose Add Component, then New Behavior... "
         "Saga writes a C# file for it and opens it in the Code box."},
        {"Build it with blocks",
         "Open the Blocks tab in the Code box. Drag \"turn ... degrees each second\" into "
         "Forever. The C# under the blocks changes with them; you can edit either one."},
        {"Play again",
         "Press Play. Saga saves for you and runs the game. If something is wrong, it opens "
         "the line or block to fix, and Problems lists every message."},
        {"Share your game",
         "Choose File > Export Game... Saga builds the game into Saga Exports in your home "
         "folder and opens it. Zip that folder and send it; the player double-clicks Play.cmd."},
    };
    int number = 1;
    for (const Step& step : kSteps)
    {
        auto* card = new QFrame(page);
        card->setObjectName(QStringLiteral("SagaLearnStep%1").arg(number));
        SagaEditor::SetStyleRole(card, "card");
        card->setMaximumWidth(720);
        auto* row = new QHBoxLayout(card);
        row->setContentsMargins(16, 12, 16, 12);
        row->setSpacing(16);
        auto* index = RoleLabel(QString::number(number), "sectionTitle", card);
        index->setMinimumWidth(20);
        row->addWidget(index, 0, Qt::AlignTop);
        auto* text = new QVBoxLayout();
        text->setSpacing(2);
        text->addWidget(RoleLabel(QString::fromUtf8(step.title), "sectionTitle", card));
        auto* body = RoleLabel(QString::fromUtf8(step.body), "muted", card);
        body->setWordWrap(true);
        text->addWidget(body);
        row->addLayout(text, 1);
        column->addWidget(card);
        column->addSpacing(8);
        ++number;
    }
    column->addSpacing(16);
    auto* next = RoleLabel(QStringLiteral(
        "Next: choose C# under How deep in Properties to write the behavior directly, or "
        "turn on technical details in Customize Editor to see every setting. Blocks and C# "
        "are the same behavior, so you can go back and forth."),
        "faint", page);
    next->setWordWrap(true);
    next->setMaximumWidth(720);
    column->addWidget(next);
    column->addStretch();
    return scroll;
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
    settings_->SetString(SagaEditor::AppearanceSettingKey,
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
    PrepareNewProject(workspace, templateId);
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
    if (!projects_) return;
    std::vector<SagaProjectsPageRecent> rows;
    SagaRecentProjectsStore store(RecentPath());
    for (const auto& recent : store.Load())
        rows.push_back({QString::fromStdString(recent.displayName), recent.canonicalManifestPath,
                        recent.exists, RelativeTime(recent.lastOpenedUtc)});
    projects_->SetRecents(rows);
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
    window->SetOnFeedback([this] { SagaFeedbackDialog(this).exec(); });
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
    const auto preview = SagaEditorRelease::Current().preview;
    if (!preview.isEmpty() && !editorPreview_)
    {
        editorPreview_ = RoleLabel(preview.toUpper(), "statusMessage", statusBar());
        editorPreview_->setObjectName(QStringLiteral("SagaEditorPreview"));
        statusBar()->addPermanentWidget(editorPreview_);
    }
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
    delete editorPreview_;
    editorPreview_ = nullptr;
    editorDirty_ = false;
    menuBar()->clear();
    setWindowTitle("Saga");
    // The editor may have switched the theme; the home icons follow it.
    const std::string storedTheme = SagaEditor::CanonicalThemeName(settings_->GetString(
        SagaEditor::AppearanceSettingKey, SagaEditor::kDefaultThemeName));
    ApplyPersonalPresentation();
    if (storedTheme != themeRegistry_->GetPreferenceName())
        ApplyTheme(storedTheme);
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
