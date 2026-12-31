// SPDX-License-Identifier: MPL-2.0
#include "Launcher/SagaMainWindow.h"

#include "App/SagaAppConfig.h"
#include "Launcher/SagaFeedbackDialog.h"
#include "Launcher/SagaLearnGuide.h"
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
#include "SagaEngine/Core/Platform/ProcessPaths.h"
#include "SagaEditor/Shell/EditorWorkspaceSession.h"
#include "SagaEditor/Shell/EditorShell.h"
#include "SagaEditor/Themes/BuiltinThemes.h"
#include "SagaEditor/Themes/ThemeRegistry.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditor/Workspaces/UserWorkspace.h"
#include "SagaEditorQt/AgentLink.h"
#include "SagaEditorQt/CustomizeEditorDialog.h"
#include "SagaEditorQt/ProjectSettingsDialog.h"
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
#include <QPointer>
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
#include <cstdlib>
#include <exception>
#include <thread>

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
        const auto& first = diagnostics.front();
        auto reason = Bounded(QString::fromStdString(first.message), 512);
        if (first.code.starts_with("Product.Toolchain.") ||
            first.code.starts_with("Project.Toolchain.") || first.code == "Project.Template.SeedMissing")
            reason += QStringLiteral("\n\nCheck the path in Show Details. If you downloaded Saga, "
                "extract the entire package into a new folder and launch Saga from there. "
                "For a source build, rebuild the tools and the editor together.");
        message.setTextFormat(Qt::PlainText);
        message.setInformativeText(reason);
        QString details;
        for (const auto& diagnostic : diagnostics)
        {
            details += QString::fromStdString(diagnostic.code + ": " + diagnostic.message);
            if (!diagnostic.path.empty())
                details += "\nPath: " + QString::fromStdString(
                    SagaEngine::Core::PathToUtf8(diagnostic.path));
            details += "\n\n";
        }
        // Exit code 0 beside a failure only confuses: the tool ran, and the
        // problem is in the lines above.
        if (process && process->exitCode > 0)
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

bool HasSample(const std::filesystem::path& seed, const char* manifest)
{
    std::error_code error;
    return !seed.empty() && std::filesystem::is_regular_file(seed / manifest, error);
}

// The sample scenes already have their own player and game rules.
void PrepareNewProject(SagaEditor::EditorDocumentWorkspace& workspace,
                       SagaEditor::ProjectTemplateId templateId)
{
    if (templateId != SagaEditor::ProjectTemplateId::Empty &&
        templateId != SagaEditor::ProjectTemplateId::Empty2D)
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
        box.setInformativeText("Recover opens unsaved edits. Your files stay unchanged until you save. "
            "Not now keeps the copies until you edit those files. Discard removes the listed copies.");
        auto* recover = box.addButton("Recover", QMessageBox::AcceptRole);
        auto* discard = box.addButton("Discard", QMessageBox::DestructiveRole);
        auto* later = box.addButton("Not now", QMessageBox::RejectRole);
        box.setEscapeButton(later);
        box.setDefaultButton(recover);
        box.setDetailedText(detail.trimmed());
        (void)box.exec();
        if (box.clickedButton() == recover)
            return SagaEditor::RecoveryDecision::Recover;
        if (box.clickedButton() == discard)
            return SagaEditor::RecoveryDecision::Discard;
        return SagaEditor::RecoveryDecision::Later;
    };
    prompts.reportRecoveryProblem = [parent](const std::string& message)
    {
        QMessageBox::warning(parent, "Unsaved changes", QString::fromStdString(message));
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
    // The connection works on the editor's documents: it goes first.
    agentLink_.reset();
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
    auto* learnNav = addNav(QStringLiteral("Learn"), SagaEditor::EditorIcon::Learn,
        "SagaHomeNavLearn", BuildLearnPage(pages));
    side->addWidget(learnNav);
    projects_->onLearn = [learnNav] { learnNav->click(); };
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
    projects_->onFirstGame = [this] { StartNewProject(SagaEditor::ProjectTemplateId::StarterArena); };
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

    const auto tools = SagaEditor::ResolveEditorToolchain(executable_);
    const bool firstAvailable = HasSample(tools.starterArenaSeed, "StarterArena.sagaproj");
    const bool raceAvailable = HasSample(tools.coinRushArenaSeed, "CoinRushArena.sagaproj");
    projects_->SetFirstGameAvailable(firstAvailable);
    const auto sample = [this, page, column](const char* title, const char* description,
        const char* buttonText, const char* id, SagaEditor::ProjectTemplateId type, bool available)
    {
        auto* card = new QFrame(page);
        SagaEditor::SetStyleRole(card, "card");
        card->setMaximumWidth(800);
        auto* row = new QHBoxLayout(card);
        row->setContentsMargins(16, 14, 16, 14);
        row->setSpacing(16);
        auto* words = new QVBoxLayout();
        words->addWidget(RoleLabel(QString::fromUtf8(title), "sectionTitle", card));
        auto* body = RoleLabel(available ? QString::fromUtf8(description) :
            QStringLiteral("Sample missing. Reinstall the complete editor package to restore it."),
            "muted", card);
        body->setWordWrap(true);
        words->addWidget(body);
        row->addLayout(words, 1);
        auto* start = new QPushButton(QString::fromUtf8(buttonText), card);
        start->setObjectName(QString::fromLatin1(id));
        start->setEnabled(available);
        if (type == SagaEditor::ProjectTemplateId::StarterArena)
            SagaEditor::SetButtonKind(start, "accent");
        QObject::connect(start, &QPushButton::clicked, this, [this, type] { StartNewProject(type); });
        row->addWidget(start);
        column->addWidget(card);
        column->addSpacing(8);
    };
    sample("Your first game", "Open the door with E, double its speed and build a spinning cube with Blocks.",
           "Start first game", "SagaLearnStartFirstGame", SagaEditor::ProjectTemplateId::StarterArena, firstAvailable);
    sample("Coin Rush Arena", "Race for coins on one computer. Choose Server + 2 Players beside Play, "
           "then press Play. Press Space to start the round.",
           "Create local race", "SagaLearnStartCoinRush", SagaEditor::ProjectTemplateId::CoinRushArena, raceAvailable);
    column->addSpacing(16);
    column->addWidget(SagaEditor::MakeKickerLabel(QStringLiteral("First game / 7 steps"), page));
    column->addSpacing(8);
    int number = 1;
    for (const auto& step : SagaLearnGuide::Steps(SagaLearnGuide::Sample::FirstGame))
    {
        auto* card = new QFrame(page);
        card->setObjectName(QStringLiteral("SagaLearnStep%1").arg(number));
        SagaEditor::SetStyleRole(card, "card");
        card->setMaximumWidth(800);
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
    column->addSpacing(12);

    auto* setup = new QFrame(page);
    SagaEditor::SetStyleRole(setup, "card");
    setup->setMaximumWidth(560);
    auto* setupLayout = new QVBoxLayout(setup);
    setupLayout->setContentsMargins(16, 16, 16, 16);
    setupLayout->setSpacing(4);
    setupLayout->addWidget(SagaEditor::MakeKickerLabel(QStringLiteral("This computer"), setup));
    setupLayout->addWidget(RoleLabel(QStringLiteral("Check that Saga works here"),
        "sectionTitle", setup));
    setupLayout->addWidget(RoleLabel(QStringLiteral(
        "Saga makes a test project in your project folder, opens it, plays it for a "
        "moment and deletes it. Each problem it finds comes with what to do."),
        "muted", setup));
    setupLayout->addSpacing(8);
    auto* setupRow = new QHBoxLayout();
    setupCheckButton_ = new QPushButton(QStringLiteral("Check this computer"), setup);
    setupCheckButton_->setObjectName(QStringLiteral("SagaSettingsSetupCheck"));
    setupRow->addWidget(setupCheckButton_);
    setupCheckStatus_ = RoleLabel(QString(), "muted", setup);
    setupCheckStatus_->setObjectName(QStringLiteral("SagaSettingsSetupCheckStatus"));
    setupCheckStatus_->setWordWrap(true);
    setupRow->addWidget(setupCheckStatus_, 1);
    setupLayout->addLayout(setupRow);
    column->addWidget(setup);
    column->addStretch();
    QObject::connect(setupCheckButton_, &QPushButton::clicked, this,
        [this] { RunSetupCheck(false); });
    RefreshSetupCheckCard();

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
    if (!result.passed)
        ShowProjectCreationFailure(this, result);
    else if (guide_ && editor_ && editor_->GetShell())
        editor_->GetShell()->GetMainWindow().ShowToast(templateId == SagaEditor::ProjectTemplateId::CoinRushArena
            ? "Choose Server + 2 Players beside Play, then press Play. Open Coin Rush guide below for help."
            : "Press F5 to play and E to open the door. Open First game guide below for the next step.");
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

    candidate->GetHost()->GetCommandRegistry().Register({
        "saga.command.file.project_settings", "Project Settings…", "File",
        [this, host = candidate->GetHost()]
        {
            QTimer::singleShot(0, this, [this, host]
            {
                if (!editor_ || editor_->GetHost() != host)
                    return;
                SagaEditor::ProjectSettingsDialog dialog(*host, this);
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
    agentLink_.reset();
    editor_ = std::move(candidate);
    agentLink_ = std::make_unique<SagaEditor::AgentLinkController>(*editor_->GetHost(), this,
        [this](const std::string& line)
        {
            if (editor_ && editor_->GetShell())
                editor_->GetShell()->GetMainWindow().SetStatusMessage(line);
        });
    agentLink_->Start();
    editor_->GetHost()->GetCommandRegistry().Register({
        "saga.command.editor.agent_link", "AI Connection…", "View",
        [this]
        {
            QTimer::singleShot(0, this, [this]
            {
                if (agentLink_)
                    agentLink_->ShowWindow();
            });
        }});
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
    // The template keeps its manifest filename even when the creator names the copy.
    const auto file = std::filesystem::path(info->manifestPath).filename();
    const bool race = file == "CoinRushArena.sagaproj";
    const bool guided = (race || file == "StarterArena.sagaproj") &&
        HasSample(info->rootPath, race ? "Scripts/CoinRushGame.cs" : "Scripts/DoorController.cs");
    const auto sample = race ? SagaLearnGuide::Sample::CoinRush : SagaLearnGuide::Sample::FirstGame;
    if (guide_ && (!guided || guide_->CurrentSample() != sample))
    {
        delete guide_;
        guide_ = nullptr;
    }
    if (guided && !guide_)
    {
        guide_ = new SagaLearnGuide(sample, statusBar());
        statusBar()->addPermanentWidget(guide_);
    }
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
    agentLink_.reset();
    editor_->Unmount();
    editor_.reset();
    delete guide_;
    guide_ = nullptr;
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

namespace
{
constexpr const char* kSetupCheckPassedSettingKey = "saga.setupCheck.passedVersion";

std::filesystem::path Sibling(const std::filesystem::path& executable, const char* name)
{
    auto path = executable.parent_path() / name;
#ifdef _WIN32
    path += ".exe";
#endif
    return path;
}
} // namespace

void SagaMainWindow::StartFirstRunSetupCheck()
{
    if (const char* skip = std::getenv("SAGA_SKIP_SETUP_CHECK"); skip && *skip && *skip != '0')
        return;
    if (settings_->GetString(kSetupCheckPassedSettingKey, {}) == SagaBuildVersionString())
        return;
    // After the window is on screen, so the first look is not slowed down.
    QTimer::singleShot(1500, this, [this] { RunSetupCheck(true); });
}

void SagaMainWindow::RunSetupCheck(bool firstRun)
{
    if (setupCheckRunning_) return;
    setupCheckRunning_ = true;
    setupCheckSummary_ = QStringLiteral("Checking. This takes a minute or two.");
    RefreshSetupCheckCard();
    if (firstRun)
        statusBar()->showMessage(QStringLiteral("Checking that Saga works on this computer..."));

    SagaEditor::SetupCheckRequest request;
    request.productExecutable = executable_;
    request.runtimeExecutable = Sibling(executable_, "SagaRuntime");
    request.projectsFolder = SagaNewProjectDialog::DefaultLocation();
    // The check runs on its own thread and only owns copies. Its result comes
    // back on the window's thread, and only while the window still exists.
    QPointer<SagaMainWindow> self(this);
    std::thread([self, request, firstRun]
    {
        SagaEditor::SetupCheckReport report;
        try
        {
            report = SagaEditor::CheckSetup(request);
        }
        catch (const std::exception& error)
        {
            SagaEditor::SetupCheckStep step;
            step.id = "check";
            step.title = "Setup check";
            SagaEditor::EditorDiagnostic problem;
            problem.severity = SagaEditor::EditorDiagnosticSeverity::Error;
            problem.source = SagaEditor::kSetupCheckDiagnosticSource;
            problem.code = "Setup.Check.Crashed";
            problem.message = error.what();
            step.problems.push_back(std::move(problem));
            step.fix = "Run SagaCheck --setup from the Saga bin folder to see more.";
            report.steps.push_back(std::move(step));
        }
        auto* app = QCoreApplication::instance();
        if (!app) return;
        QMetaObject::invokeMethod(app, [self, report, firstRun]
        {
            if (self) self->ShowSetupCheckResult(report, firstRun);
        }, Qt::QueuedConnection);
    }).detach();
}

void SagaMainWindow::ShowSetupCheckResult(const SagaEditor::SetupCheckReport& report,
                                          bool firstRun)
{
    setupCheckRunning_ = false;
    std::cerr << report.ToText();
    if (report.Clean())
    {
        settings_->SetString(kSetupCheckPassedSettingKey, SagaBuildVersionString());
        settings_->Flush();
        setupCheckSummary_ = QStringLiteral("Saga works here: a new project opens and plays.");
        RefreshSetupCheckCard();
        statusBar()->showMessage(setupCheckSummary_, 8000);
        return;
    }
    const SagaEditor::SetupCheckStep* failed = nullptr;
    for (const auto& step : report.steps)
        if (!step.passed && !step.skipped) { failed = &step; break; }
    setupCheckSummary_ = failed ?
        QStringLiteral("Not ready: %1.").arg(QString::fromStdString(failed->title)) :
        QStringLiteral("Not ready.");
    RefreshSetupCheckCard();
    statusBar()->clearMessage();
    QMessageBox box(QMessageBox::Warning, QStringLiteral("Saga setup check"),
        firstRun ? QStringLiteral("Saga found a problem on this computer before you start.")
                 : QStringLiteral("Saga found a problem on this computer."),
        QMessageBox::Ok, this);
    box.setObjectName(QStringLiteral("SagaSetupCheckResult"));
    if (failed)
    {
        QString text = QString::fromStdString(failed->title);
        if (!failed->problems.empty())
            text += QStringLiteral(": ") + QString::fromStdString(failed->problems.front().message);
        if (!failed->fix.empty())
            text += QStringLiteral("\n\nWhat to do: ") + QString::fromStdString(failed->fix);
        box.setInformativeText(Bounded(text, 1024));
    }
    box.setDetailedText(Bounded(QString::fromStdString(report.ToText()), 8192));
    box.exec();
}

void SagaMainWindow::RefreshSetupCheckCard()
{
    if (setupCheckButton_) setupCheckButton_->setEnabled(!setupCheckRunning_);
    if (setupCheckStatus_) setupCheckStatus_->setText(setupCheckSummary_);
}

void SagaMainWindow::closeEvent(QCloseEvent* event)
{
    if (!editor_ || editor_->CanCloseWorkspace())
        event->accept();
    else
        event->ignore();
}
} // namespace SagaProduct
