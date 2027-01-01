// SPDX-License-Identifier: MPL-2.0
/// @file SagaLauncherLifecycleTests.cpp
/// @brief Saga Home and attached-editor lifecycle contracts.

#include "SagaLauncherUiTestSupport.h"

#include "Launcher/SagaFeedbackDialog.h"
#include "Launcher/SagaLearnGuide.h"
#include "Launcher/SagaNewProjectDialog.h"
#include "Launcher/SagaProjectsPage.h"
#include "Launcher/SagaReleaseNotice.h"
#include "SagaEditor/Settings/MemoryEditorSettingsStore.h"

#include "SagaEditor/Shell/ShellLayout.h"
#include "SagaEditor/Workspace/ProjectViewState.h"
#include "SagaEditorQt/EditorStyle.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QEvent>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QTreeWidget>
#include <QUrlQuery>

#include <memory>

namespace
{
constexpr const char* kDockChromeTimerObjectName = "SagaEditorDockChromeTimer";

// The scene can change before the next command-state refresh. Reacquire
// the action after processing events in case the menu has been rebuilt.
QAction* WaitForEnabledCommand(QWidget& window, const QString& id)
{
    QAction* action = nullptr;
    const bool ready = WaitUntil([&]
    {
        action = FindCommand(&window, id);
        return action && action->isEnabled();
    }, 5000);
    return ready ? action : nullptr;
}

/// A failed open shows a modal error box. Closes the next modal dialog that
/// appears, so the test does not wait for a person to press OK. Returns a
/// flag that turns true once a dialog was closed.
std::shared_ptr<bool> DismissNextModalDialog()
{
    auto dismissed = std::make_shared<bool>(false);
    auto* timer = new QTimer(qApp);
    timer->setInterval(10);
    auto attempts = std::make_shared<int>(0);
    QObject::connect(timer, &QTimer::timeout, timer, [timer, dismissed, attempts]
    {
        if (auto* modal = QApplication::activeModalWidget())
        {
            modal->close();
            *dismissed = true;
        }
        if (*dismissed || ++*attempts > 500)
            timer->deleteLater();
    });
    timer->start();
    return dismissed;
}

/// Waits for the message box named `objectName` and presses the button
/// labeled `buttonText`. The flag turns true once it was pressed.
std::shared_ptr<bool> AnswerNextMessageBox(const QString& objectName, const QString& buttonText)
{
    auto answered = std::make_shared<bool>(false);
    auto* timer = new QTimer(qApp);
    timer->setInterval(10);
    auto attempts = std::make_shared<int>(0);
    QObject::connect(timer, &QTimer::timeout, timer,
        [timer, answered, attempts, objectName, buttonText]
    {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (box && box->objectName() == objectName)
            for (auto* button : box->buttons())
                if (button->text() == buttonText)
                {
                    button->click();
                    *answered = true;
                    break;
                }
        if (*answered || ++*attempts > 1000)
            timer->deleteLater();
    });
    timer->start();
    return answered;
}

QTreeWidget* HierarchyTree(QWidget& window)
{
    auto* dock = window.findChild<QDockWidget*>("saga.panel.hierarchy");
    return dock ? dock->findChild<QTreeWidget*>() : nullptr;
}

bool HierarchyHas(QWidget& window, const QString& name)
{
    auto* tree = HierarchyTree(window);
    return tree && !tree->findItems(name, Qt::MatchExactly | Qt::MatchRecursive).empty();
}

/// What the editor's status bar last said, such as why a save failed.
std::string StatusText(QWidget& window)
{
    auto* label = window.findChild<QLabel*>("SagaStatusMessage");
    return label ? label->text().toStdString() : std::string("(no status)");
}

/// Selects `from` in the hierarchy and renames it in the inspector.
testing::AssertionResult RenameInEditor(QWidget& window, const QString& from, const QString& to)
{
    if (!WaitUntil([&] { return HierarchyHas(window, from); }, 10000))
        return testing::AssertionFailure() << "hierarchy has no " << from.toStdString();
    auto* tree = HierarchyTree(window);
    tree->setCurrentItem(tree->findItems(from, Qt::MatchExactly | Qt::MatchRecursive).front());
    QLineEdit* name = nullptr;
    if (!WaitUntil([&]
        {
            // The Inspector names the object in its header.
            name = window.findChild<QLineEdit*>("SagaInspectorHeaderName");
            return name && name->text() == from;
        }, 10000))
        return testing::AssertionFailure() << "inspector did not show " << from.toStdString();
    name->setText(to);
    Q_EMIT name->editingFinished();
    if (!WaitUntil([&] { return HierarchyHas(window, to); }, 10000))
        return testing::AssertionFailure() << "rename to " << to.toStdString() << " did not land";
    return testing::AssertionSuccess();
}

SagaEditor::ProjectToolResult CreateEmptyProject(SagaProduct::SagaMainWindow& window,
                                                 const std::filesystem::path& root)
{
    return window.CreateProject(root, "Roundtrip", SagaEditor::ProjectTemplateId::Empty);
}

TEST(SagaHomeUiTest, PreviewNoticeRequiresContinueOncePerVersionAndChannel)
{
    SagaEditor::MemoryEditorSettingsStore settings;
    QWidget parent;
    const auto check = [&](const SagaProduct::SagaEditorRelease& release, bool accept, bool expectDialog)
    {
        bool shown = false;
        QTimer responder;
        responder.setSingleShot(true);
        QObject::connect(&responder, &QTimer::timeout, &parent, [&]
        {
            auto* dialog = parent.findChild<QDialog*>("SagaReleaseNotice");
            if (!dialog)
                return;
            shown = true;
            auto* button = dialog->findChild<QPushButton*>("SagaReleaseContinue");
            EXPECT_NE(button, nullptr);
            if (accept && button)
                button->click();
            else
                dialog->reject();
        });
        responder.start(0);
        EXPECT_EQ(release.Confirm(parent, settings), !expectDialog || accept);
        EXPECT_EQ(shown, expectDialog);
    };
    const SagaProduct::SagaEditorRelease first{"1.2.3", "Pre-Alpha 1"};
    check({"1.2.3", {}}, false, false);
    check(first, false, true);
    check(first, true, true);
    check(first, false, false);
    check({"1.2.3", "Pre-Alpha 2"}, true, true);
    check({"1.2.4", "Pre-Alpha 1"}, true, true);
    check(first, false, false);
}

TEST(SagaHomeUiTest, FeedbackDraftsNeverAttachDiagnostics)
{
    QList<QUrl> opened;
    SagaProduct::SagaFeedbackDialog dialog(nullptr, [&](const QUrl& url)
    {
        opened.append(url);
        return opened.size() != 1;
    });
    EXPECT_TRUE(opened.empty());
    auto* report = dialog.findChild<QPushButton*>("SagaReportBug");
    auto* suggest = dialog.findChild<QPushButton*>("SagaSuggestFeature");
    auto* issues = dialog.findChild<QPushButton*>("SagaKnownIssues");
    auto* fallback = dialog.findChild<QLineEdit*>("SagaFeedbackLink");
    auto* summary = dialog.findChild<QLabel*>("SagaDiagnostics");
    auto* copy = dialog.findChild<QPushButton*>("SagaCopyDiagnostics");
    ASSERT_TRUE(report && suggest && issues && fallback && summary && copy);
    EXPECT_TRUE(summary->text().contains(SagaProduct::SagaEditorRelease::Current().version));
    EXPECT_TRUE(summary->text().contains(QStringLiteral("Qt ")));
    if (QGuiApplication::platformName() == QStringLiteral("offscreen"))
    {
        copy->click();
        EXPECT_EQ(QGuiApplication::clipboard()->text(), summary->text());
    }
    EXPECT_TRUE(opened.empty());
    report->click();
    ASSERT_EQ(opened.size(), 1);
    EXPECT_FALSE(fallback->isHidden());
    EXPECT_EQ(QUrl(fallback->text()), opened.first());
    EXPECT_TRUE(fallback->text().contains(QStringLiteral("%0A")));
    EXPECT_TRUE(fallback->text().contains(QStringLiteral("%23%23")));
    suggest->click();
    EXPECT_TRUE(fallback->isHidden());
    issues->click();
    ASSERT_EQ(opened.size(), 3);
    EXPECT_EQ(opened.last(), QUrl("https://github.com/ardaonly/SagaEngine/issues"));
    for (int index = 0; index < 2; ++index)
    {
        const auto& url = opened.at(index);
        EXPECT_EQ(url.adjusted(QUrl::RemoveQuery), QUrl("https://github.com/ardaonly/SagaEngine/issues/new"));
        const QUrlQuery query(url);
        ASSERT_EQ(query.queryItems().size(), 2);
        EXPECT_TRUE(query.queryItemValue("title").startsWith(index == 0 ? "[Bug]" : "[Feature]"));
        const auto body = query.queryItemValue("body", QUrl::FullyDecoded);
        EXPECT_TRUE(body.contains(index == 0 ? "Steps to reproduce" : "Suggested change"));
        EXPECT_FALSE(body.contains(SagaProduct::SagaEditorRelease::Current().version));
        EXPECT_FALSE(body.contains(QStringLiteral("Qt ")));
    }
}

TEST(SagaHomeUiTest, PermanentHomeActionsExist)
{
    SagaProduct::SagaMainWindow window(QApplication::applicationFilePath().toStdString());
    QApplication::processEvents();

    EXPECT_EQ(window.State(), SagaProduct::SagaMainWindowState::Home);
    EXPECT_NE(window.findChild<QWidget*>("SagaHomePage"), nullptr);
    EXPECT_NE(window.findChild<QPushButton*>("SagaHomeFeedback"), nullptr);
    const auto preview = SagaProduct::SagaEditorRelease::Current().preview;
    auto* badge = window.findChild<QLabel*>("SagaHomePreview");
    EXPECT_EQ(badge != nullptr, !preview.isEmpty());
    if (badge)
        EXPECT_EQ(badge->text(), preview.toUpper());
    EXPECT_NE(window.findChild<QPushButton*>("SagaHomeNewProject"), nullptr);
    EXPECT_NE(window.findChild<QPushButton*>("SagaHomeOpenProject"), nullptr);
    EXPECT_NE(window.findChild<QListWidget*>("SagaHomeRecentProjects"), nullptr);
    // Every project opens in Saga Studio, so Home asks for no mode.
    EXPECT_EQ(window.findChild<QWidget*>("SagaHomeOpenIn"), nullptr);
    EXPECT_EQ(window.findChild<QWidget*>("SagaHomeModeDescription"), nullptr);
    EXPECT_EQ(window.findChild<QFrame*>(QStringLiteral("SagaHomeMyLayouts")), nullptr)
        << "Home offers no saved layouts either";
}

TEST(SagaHomeUiTest, HomeOffersTemplatesAndANameForANewProject)
{
    SagaProduct::SagaMainWindow window(QApplication::applicationFilePath().toStdString());
    QApplication::processEvents();
    auto* threeD = window.findChild<QPushButton*>("SagaHomeTemplate3D");
    auto* twoD = window.findChild<QPushButton*>("SagaHomeTemplate2D");
    auto* name = window.findChild<QLineEdit*>("SagaHomeProjectName");
    auto* create = window.findChild<QPushButton*>("SagaHomeNewProject");
    ASSERT_TRUE(threeD && twoD && name && create);
    EXPECT_TRUE(threeD->isChecked()) << "a 3D game comes picked";
    EXPECT_EQ(window.findChild<QPushButton*>("SagaHomeTemplateFirstGame"), nullptr)
        << "a new game is 3D or 2D, not the tutorial's arena";
    EXPECT_FALSE(name->text().isEmpty());
    EXPECT_TRUE(create->isEnabled()) << "the name Saga suggests is free";
    name->setText("Bad:Name");
    EXPECT_FALSE(create->isEnabled());
    name->setText("");
    EXPECT_FALSE(create->isEnabled());
}

TEST(SagaHomeUiTest, FirstLaunchOffersAGuideWithoutChangingTheNewProjectTemplate)
{
    SagaProduct::SagaProjectsPage page;
    auto* start = page.findChild<QPushButton*>("SagaHomeStartFirstGame");
    auto* learn = page.findChild<QPushButton*>("SagaHomeViewGuide");
    auto* blank = page.findChild<QPushButton*>("SagaHomeTemplate2D");
    auto* welcome = page.findChild<QWidget*>("SagaHomeRecentEmpty");
    ASSERT_TRUE(start && learn && blank && welcome);
    int starts = 0;
    int guides = 0;
    page.onFirstGame = [&] { ++starts; };
    page.onLearn = [&] { ++guides; };
    blank->click();
    EXPECT_EQ(page.Prompt().templateId, SagaEditor::ProjectTemplateId::Empty2D);
    page.SetFirstGameAvailable(false);
    start->click();
    EXPECT_EQ(starts, 0);
    learn->click();
    EXPECT_EQ(guides, 1);
    page.SetFirstGameAvailable(true);
    start->click();
    EXPECT_EQ(starts, 1);
    page.SetRecents({{"Existing", "Example.sagaproj", true, "Today"}});
    EXPECT_TRUE(welcome->isHidden());
    page.SetRecents({});
    EXPECT_FALSE(welcome->isHidden());
    EXPECT_EQ(page.Prompt().templateId, SagaEditor::ProjectTemplateId::Empty2D);
}

TEST(SagaHomeUiTest, LocalRaceUsesItsOwnSeedAndSuggestsAnUnusedName)
{
    using Template = SagaEditor::ProjectTemplateId;
    QTemporaryDir parent;
    ASSERT_TRUE(parent.isValid());
    const std::filesystem::path root(parent.path().toStdWString());
    std::filesystem::create_directory(root / "Coin Rush Arena");
    EXPECT_EQ(SagaProduct::SagaNewProjectDialog::SuggestedName("Coin Rush Arena", root),
              QStringLiteral("Coin Rush Arena 2"));
    SagaProduct::SagaNewProjectDialog race(Template::CoinRushArena);
    EXPECT_EQ(race.Prompt().templateId, Template::CoinRushArena);
    EXPECT_NE(race.findChild<QPushButton*>("SagaNewProjectTemplate.coin-rush-arena"), nullptr);
    EXPECT_EQ(race.findChild<QPushButton*>("SagaNewProjectTemplate.starter-arena"), nullptr);
}

TEST(SagaHomeUiTest, SampleGuidesCanBeReopenedWithoutBlockingTheEditor)
{
    using Guide = SagaProduct::SagaLearnGuide;
    QWidget parent;
    for (auto sample : {Guide::Sample::FirstGame, Guide::Sample::CoinRush})
    {
        Guide action(sample, &parent);
        action.click();
        auto* dialog = action.findChild<QDialog*>("SagaQuickGuide");
        auto* pages = action.findChild<QStackedWidget*>("SagaGuidePages");
        auto* next = action.findChild<QPushButton*>("SagaGuideNext");
        ASSERT_TRUE(dialog && pages && next);
        EXPECT_FALSE(dialog->isModal());
        EXPECT_TRUE(dialog->isVisible());
        EXPECT_EQ(pages->count(), sample == Guide::Sample::FirstGame ? 6 : 3);
        next->click();
        dialog->close();
        action.click();
        EXPECT_EQ(pages->currentIndex(), 1);
        for (int step = 1; step < pages->count(); ++step)
            next->click();
        EXPECT_FALSE(dialog->isVisible());
    }
}

TEST(SagaHomeUiTest, NewProjectDialogValidatesNameAndDestination)
{
    QTemporaryDir parent;
    ASSERT_TRUE(parent.isValid());
    std::filesystem::create_directories(
        std::filesystem::path(parent.path().toStdWString()) / "Taken");
    SagaProduct::SagaNewProjectDialog dialog(SagaEditor::ProjectTemplateId::StarterArena);
    auto* name = dialog.findChild<QLineEdit*>("SagaNewProjectName");
    auto* location = dialog.findChild<QLineEdit*>("SagaNewProjectLocation");
    auto* create = dialog.findChild<QPushButton*>("SagaNewProjectCreate");
    ASSERT_NE(name, nullptr);
    ASSERT_NE(location, nullptr);
    ASSERT_NE(create, nullptr);

    location->setText(parent.path());
    name->setText("Taken");
    EXPECT_FALSE(create->isEnabled());
    name->setText("Bad:Name");
    EXPECT_FALSE(create->isEnabled());
    name->setText("");
    EXPECT_FALSE(create->isEnabled());
    name->setText("Fresh Game");
    EXPECT_TRUE(create->isEnabled());

    const auto prompt = dialog.Prompt();
    EXPECT_EQ(prompt.displayName, "Fresh Game");
    EXPECT_EQ(prompt.destination,
        std::filesystem::path(parent.path().toStdWString()) / "Fresh Game");
    EXPECT_EQ(prompt.templateId, SagaEditor::ProjectTemplateId::StarterArena);
}

TEST(SagaHomeUiTest, RoleRouterAndReportControlsAreAbsent)
{
    SagaProduct::SagaMainWindow window(QApplication::applicationFilePath().toStdString());
    QApplication::processEvents();

    QStringList labels;
    for (const auto* button : window.findChildren<QPushButton*>())
        labels.push_back(button->text());
    const QString joined = labels.join('|');
    EXPECT_FALSE(joined.contains("Open Editor"));
    EXPECT_FALSE(joined.contains("Validate Project"));
    EXPECT_FALSE(joined.contains("Target"));
    EXPECT_FALSE(joined.contains("Report"));
    EXPECT_FALSE(joined.contains("EditorLab"));
}

TEST(SagaHomeUiTest, FailedOpenStaysHomeAndEditorCanUnmountAndRemount)
{
    SagaProduct::SagaMainWindow window(QApplication::applicationFilePath().toStdString());
    ASSERT_EQ(window.State(), SagaProduct::SagaMainWindowState::Home);
    const auto dismissed = DismissNextModalDialog();
    EXPECT_FALSE(window.OpenProject("missing-project.sagaproj"));
    EXPECT_TRUE(*dismissed) << "a failed open explains itself in an error box";
    EXPECT_EQ(window.State(), SagaProduct::SagaMainWindowState::Home);
    EXPECT_TRUE(window.findChildren<QTimer*>(kDockChromeTimerObjectName).empty());

    const auto project = TestSourceRoot() /
        "Samples/StarterArena/StarterArena.sagaproj";
    ASSERT_TRUE(window.OpenProject(project));
    EXPECT_EQ(window.findChildren<QTimer*>(kDockChromeTimerObjectName).size(), 1);
    EXPECT_EQ(window.State(), SagaProduct::SagaMainWindowState::Editor);
    EXPECT_EQ(window.windowTitle(), "Saga — StarterArena");
    EXPECT_NE(window.findChild<QWidget*>("SagaOpenGuide"), nullptr);
    const int badges = SagaProduct::SagaEditorRelease::Current().preview.isEmpty() ? 0 : 1;
    EXPECT_EQ(window.findChildren<QLabel*>("SagaEditorPreview").size(), badges);
    EXPECT_NE(window.findChild<QDockWidget*>("saga.panel.hierarchy"), nullptr);
    EXPECT_NE(window.findChild<QDockWidget*>("saga.panel.inspector"), nullptr);

    window.ReturnHome();
    EXPECT_TRUE(window.findChildren<QTimer*>(kDockChromeTimerObjectName).empty());
    QApplication::processEvents();
    EXPECT_EQ(window.State(), SagaProduct::SagaMainWindowState::Home);
    EXPECT_EQ(window.windowTitle(), "Saga");
    EXPECT_EQ(window.findChild<QLabel*>("SagaEditorPreview"), nullptr);
    EXPECT_EQ(window.findChild<QWidget*>("SagaOpenGuide"), nullptr);
    EXPECT_TRUE(window.findChildren<QDockWidget*>().empty());

    ASSERT_TRUE(window.OpenProject(project));
    EXPECT_EQ(window.findChildren<QLabel*>("SagaEditorPreview").size(), badges);
    EXPECT_EQ(window.findChildren<QTimer*>(kDockChromeTimerObjectName).size(), 1);
    EXPECT_EQ(window.State(), SagaProduct::SagaMainWindowState::Editor);
    window.ReturnHome();
    EXPECT_TRUE(window.findChildren<QTimer*>(kDockChromeTimerObjectName).empty());
    QApplication::processEvents();
    EXPECT_EQ(window.State(), SagaProduct::SagaMainWindowState::Home);
}

TEST(SagaHomeUiTest, NewProjectUsesCanonicalWorkflowAndOpensEditor)
{
    QTemporaryDir parent;
    ASSERT_TRUE(parent.isValid());
    const auto destination =
        std::filesystem::path(parent.path().toStdString()) / "CreatedFromHome";
    ASSERT_FALSE(std::filesystem::exists(destination));
    SagaProduct::SagaMainWindow window(
        QApplication::applicationFilePath().toStdString());

    const auto result =
        window.CreateProject(destination, "Created From Home");

    ASSERT_TRUE(result.passed) <<
        (result.diagnostics.empty() ? std::string{} :
         result.diagnostics.front().code + ": " +
         result.diagnostics.front().message);
    EXPECT_EQ(window.State(), SagaProduct::SagaMainWindowState::Editor);
    EXPECT_TRUE(std::filesystem::is_regular_file(
        result.project.manifestPath));
    EXPECT_EQ(result.project.manifestPath.parent_path(), destination);
    EXPECT_NE(window.findChild<QDockWidget*>("saga.panel.hierarchy"), nullptr);
    EXPECT_NE(window.findChild<QDockWidget*>("saga.panel.inspector"), nullptr);

    window.ReturnHome();
    QApplication::processEvents();
    ASSERT_EQ(window.State(), SagaProduct::SagaMainWindowState::Home);
    auto* recents = window.findChild<QListWidget*>("SagaHomeRecentProjects");
    ASSERT_NE(recents, nullptr);
    // Recents store the canonical path; on Windows that differs in
    // separators (and possibly case) from the QTemporaryDir spelling.
    const auto expected = std::filesystem::weakly_canonical(result.project.manifestPath);
    bool found = false;
    for (int index = 0; index < recents->count(); ++index)
    {
        const std::filesystem::path stored =
            recents->item(index)->data(Qt::UserRole).toString().toStdWString();
        std::error_code error;
        found = found || std::filesystem::equivalent(stored, expected, error);
    }
    EXPECT_TRUE(found);
}

namespace
{
/// Saga Assets as an installed editor finds them next to itself, for the
/// tests that make a new project with Sagox in it.
struct EditorContentFromSource
{
    EditorContentFromSource()
    { SagaEditor::SetEditorContentRoot(std::filesystem::path(SAGA_SOURCE_ROOT) / "Engine/Content/Editor"); }
    ~EditorContentFromSource() { SagaEditor::SetEditorContentRoot({}); }
};
} // namespace

TEST(SagaHomeUiTest, EmptyTemplateCreatesGroundLightCameraAndPlayerStart)
{
    const EditorContentFromSource content;
    QTemporaryDir parent;
    ASSERT_TRUE(parent.isValid());
    const auto destination =
        std::filesystem::path(parent.path().toStdString()) / "Blank";
    SagaProduct::SagaMainWindow window(
        QApplication::applicationFilePath().toStdString());

    const auto result = window.CreateProject(destination, "Blank",
        SagaEditor::ProjectTemplateId::Empty);

    ASSERT_TRUE(result.passed) <<
        (result.diagnostics.empty() ? std::string{} :
         result.diagnostics.front().code + ": " +
         result.diagnostics.front().message);
    EXPECT_EQ(window.State(), SagaProduct::SagaMainWindowState::Editor);
    EXPECT_EQ(window.windowTitle(), "Saga — Blank");
    // Scripts exists (with a README) so Add Behavior has a home, but holds no C#.
    ASSERT_TRUE(std::filesystem::is_directory(destination / "Scripts"));
    for (const auto& entry : std::filesystem::directory_iterator(destination / "Scripts"))
        EXPECT_NE(entry.path().extension(), ".cs") << entry.path().string();
    std::ifstream scene(destination / "Scenes/Main.sagascene");
    const std::string text((std::istreambuf_iterator<char>(scene)),
                           std::istreambuf_iterator<char>());
    for (const char* name : {"\"Ground\"", "\"Sun\"", "\"MainCamera\"", "\"PlayerStart\"", "\"Sagox\""})
        EXPECT_NE(text.find(name), std::string::npos) << name;
    EXPECT_NE(text.find("saga.sagox.mesh"), std::string::npos) << "Sagox is the 3D model";
    EXPECT_TRUE(std::filesystem::is_regular_file(destination / "Content/Models/saga.sagox/model.asset.json"));
    window.ReturnHome();
    QApplication::processEvents();
}

TEST(SagaHomeUiTest, TwoDimensionalTemplateCreatesAFlatSceneWithTheSagoxPicture)
{
    const EditorContentFromSource content;
    QTemporaryDir parent;
    ASSERT_TRUE(parent.isValid());
    const auto destination =
        std::filesystem::path(parent.path().toStdString()) / "Flat";
    SagaProduct::SagaMainWindow window(
        QApplication::applicationFilePath().toStdString());

    const auto result = window.CreateProject(destination, "Flat",
        SagaEditor::ProjectTemplateId::Empty2D);

    ASSERT_TRUE(result.passed) <<
        (result.diagnostics.empty() ? std::string{} :
         result.diagnostics.front().code + ": " +
         result.diagnostics.front().message);
    EXPECT_EQ(window.State(), SagaProduct::SagaMainWindowState::Editor);
    std::ifstream scene(destination / "Scenes/Main.sagascene");
    const std::string text((std::istreambuf_iterator<char>(scene)),
                           std::istreambuf_iterator<char>());
    EXPECT_NE(text.find("\"2D\""), std::string::npos) << "the scene is 2D from the start";
    EXPECT_NE(text.find("\"Orthographic\""), std::string::npos);
    EXPECT_NE(text.find("\"Sagox\""), std::string::npos);
    EXPECT_NE(text.find("saga.sagox.sprite"), std::string::npos) << "Sagox is its picture";
    EXPECT_EQ(text.find("saga.sagox.mesh"), std::string::npos);
    EXPECT_TRUE(std::filesystem::is_regular_file(
        destination / "Content/Models/saga.sagox.sprite/model.asset.json"));
    window.ReturnHome();
    QApplication::processEvents();
}

TEST(SagaHomeUiTest, CreateEditSaveCloseReopenKeepsTheSameState)
{
    QTemporaryDir parent;
    ASSERT_TRUE(parent.isValid());
    const auto root = std::filesystem::path(parent.path().toStdString()) / "Roundtrip";
    std::filesystem::path manifest;
    {
        SagaProduct::SagaMainWindow window(QApplication::applicationFilePath().toStdString());
        const auto created = CreateEmptyProject(window, root);
        ASSERT_TRUE(created.passed);
        manifest = created.project.manifestPath;
        EXPECT_EQ(window.windowTitle(), "Saga — Roundtrip");

        ASSERT_TRUE(RenameInEditor(window, "Ground", "Floor"));
        ASSERT_TRUE(WaitUntil([&] { return window.windowTitle() == "Saga — Roundtrip •"; }, 5000))
            << "unsaved changes put a dot in the title: " << window.windowTitle().toStdString();

        auto* save = FindCommand(&window, "saga.command.file.save");
        ASSERT_NE(save, nullptr);
        EXPECT_EQ(save->shortcut(), QKeySequence(QStringLiteral("Ctrl+S")));
        save->trigger();
        ASSERT_TRUE(WaitUntil([&] { return window.windowTitle() == "Saga — Roundtrip"; }, 5000))
            << "save left the title " << window.windowTitle().toStdString() << ": " << StatusText(window);
        EXPECT_NE(ReadTextFile(root / "Scenes/Main.sagascene").find("\"Floor\""), std::string::npos);

        window.ReturnHome();
        QApplication::processEvents();
    }

    // Closing saved the camera. Move it, so reopening has a pose to restore.
    ASSERT_TRUE(std::filesystem::is_regular_file(SagaEditor::ProjectViewStatePath(root)));
    SagaEditor::ProjectViewState moved;
    moved.camera = SagaEditor::ViewportCameraPose{{3.0f, 0.0f, -2.0f}, 6.5f, 0.75, -0.5};
    ASSERT_TRUE(SagaEditor::SaveProjectViewState(root, moved));
    {
        SagaProduct::SagaMainWindow window(QApplication::applicationFilePath().toStdString());
        ASSERT_TRUE(window.OpenProject(manifest));
        EXPECT_EQ(window.windowTitle(), "Saga — Roundtrip");
        EXPECT_TRUE(WaitUntil([&] { return HierarchyHas(window, "Floor"); }, 10000));
        EXPECT_FALSE(HierarchyHas(window, "Ground"));
        QApplication::processEvents();
        EXPECT_EQ(QApplication::activeModalWidget(), nullptr)
            << "a clean close leaves nothing to recover";
        window.ReturnHome();
        QApplication::processEvents();
    }
    const auto remembered = SagaEditor::LoadProjectViewState(root);
    ASSERT_TRUE(remembered.camera.has_value());
    EXPECT_EQ(*remembered.camera, *moved.camera)
        << "the reopened editor started from the remembered camera";
}

TEST(SagaHomeUiTest, UnsavedEditsAreOfferedBackAfterACrash)
{
    QTemporaryDir parent;
    ASSERT_TRUE(parent.isValid());
    const auto root = std::filesystem::path(parent.path().toStdString()) / "Roundtrip";
    std::filesystem::path manifest;
    {
        // Destroying the window without closing it stands in for a crash:
        // nothing asks to save and nothing is saved.
        SagaProduct::SagaMainWindow window(QApplication::applicationFilePath().toStdString());
        const auto created = CreateEmptyProject(window, root);
        ASSERT_TRUE(created.passed);
        manifest = created.project.manifestPath;
        ASSERT_TRUE(RenameInEditor(window, "Ground", "Floor"));
    }
    EXPECT_EQ(ReadTextFile(root / "Scenes/Main.sagascene").find("\"Floor\""), std::string::npos);

    SagaProduct::SagaMainWindow window(QApplication::applicationFilePath().toStdString());
    const auto answered = AnswerNextMessageBox("SagaRecoveryPrompt", "Recover");
    ASSERT_TRUE(window.OpenProject(manifest));
    ASSERT_TRUE(WaitUntil([&] { return *answered; }, 10000)) << "Saga offers to recover";
    EXPECT_TRUE(WaitUntil([&] { return HierarchyHas(window, "Floor"); }, 10000));
    EXPECT_TRUE(WaitUntil([&] { return window.windowTitle() == "Saga — Roundtrip •"; }, 5000))
        << "recovered edits stay unsaved until saved: " << window.windowTitle().toStdString();
    window.ReturnHome();
}

TEST(SagaHomeUiTest, DontSaveOnCloseDropsTheEditsForGood)
{
    QTemporaryDir parent;
    ASSERT_TRUE(parent.isValid());
    const auto root = std::filesystem::path(parent.path().toStdString()) / "Roundtrip";
    std::filesystem::path manifest;
    {
        SagaProduct::SagaMainWindow window(QApplication::applicationFilePath().toStdString());
        const auto created = CreateEmptyProject(window, root);
        ASSERT_TRUE(created.passed);
        manifest = created.project.manifestPath;
        ASSERT_TRUE(RenameInEditor(window, "Ground", "Floor"));
        ASSERT_TRUE(WaitUntil(
            [&] { return window.windowTitle().endsWith(QStringLiteral(" •")); }, 5000));
        const auto answered = AnswerNextMessageBox("SagaSaveChangesPrompt", "Don't save");
        EXPECT_TRUE(window.close());
        EXPECT_TRUE(*answered) << "closing with unsaved changes asks first";
    }

    SagaProduct::SagaMainWindow window(QApplication::applicationFilePath().toStdString());
    ASSERT_TRUE(window.OpenProject(manifest));
    EXPECT_TRUE(WaitUntil([&] { return HierarchyHas(window, "Ground"); }, 10000));
    QApplication::processEvents();
    EXPECT_EQ(QApplication::activeModalWidget(), nullptr)
        << "discarded edits are not offered again";
    window.ReturnHome();
}

TEST(SagaHomeUiTest, ExistingDestinationIsRejectedWithoutOverwrite)
{
    QTemporaryDir parent;
    ASSERT_TRUE(parent.isValid());
    const auto destination =
        std::filesystem::path(parent.path().toStdString()) / "Existing";
    std::filesystem::create_directories(destination);
    const auto sentinel = destination / "keep.txt";
    std::ofstream(sentinel) << "do not overwrite\n";
    SagaProduct::SagaMainWindow window(
        QApplication::applicationFilePath().toStdString());

    const auto result = window.CreateProject(destination, "Existing");

    ASSERT_FALSE(result.passed);
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(result.diagnostics.front().code, "Project.Template.CreateFailed");
    EXPECT_FALSE(result.diagnostics.front().message.empty());
    EXPECT_EQ(window.State(), SagaProduct::SagaMainWindowState::Home);
    std::ifstream input(sentinel);
    std::string contents;
    std::getline(input, contents);
    EXPECT_EQ(contents, "do not overwrite");
}

TEST(SagaHomeUiTest, AttachedEditorWindowNeverOwnsProductWindow)
{
    auto owner = std::make_unique<QMainWindow>();
    QPointer<QMainWindow> observed(owner.get());
    auto* stack = new QStackedWidget(owner.get());
    owner->setCentralWidget(stack);
    {
        SagaEditor::QtUIMainWindow editorWindow(*owner, *stack);
        editorWindow.DockPanel(new QWidget(), "saga.panel.viewport",
                               "World Viewport", SagaEditor::UIDockArea::Center);
        editorWindow.DockPanel(new QWidget(), "saga.panel.hierarchy",
                               "Hierarchy", SagaEditor::UIDockArea::Left);
        EXPECT_EQ(stack->count(), 1);
        EXPECT_NE(owner->findChild<QDockWidget*>("saga.panel.hierarchy"), nullptr);
    }
    EXPECT_FALSE(observed.isNull());
    EXPECT_EQ(stack->count(), 0);
    EXPECT_TRUE(owner->findChildren<QDockWidget*>().empty());
}

TEST(SagaHomeUiTest, AttachedWorkflowTimerDoesNotOutliveEditorAdapter)
{
    QMainWindow owner;
    auto* stack = new QStackedWidget(&owner);
    owner.setCentralWidget(stack);
    const auto timerCount = [&owner]
    {
        return owner.findChildren<QTimer*>(kWorkflowStateTimerObjectName).size();
    };
    const qsizetype baseline = timerCount();

    for (int cycle = 0; cycle < 3; ++cycle)
    {
        int callbackCount = 0;
        {
            SagaEditor::QtUIMainWindow editorWindow(owner, *stack);
            editorWindow.SetOnWorkflowStatePoll(
                [&callbackCount] { ++callbackCount; });
            const auto timers =
                owner.findChildren<QTimer*>(kWorkflowStateTimerObjectName);
            ASSERT_EQ(timers.size(), baseline + 1);
            ASSERT_TRUE(QMetaObject::invokeMethod(
                timers.back(), "timeout", Qt::QueuedConnection));
        }

        QApplication::processEvents();
        EXPECT_EQ(callbackCount, 0);
        EXPECT_EQ(timerCount(), baseline);
    }
}

TEST(SagaHomeUiTest, DockRefreshStopsWhenTheEditorDetaches)
{
    QMainWindow owner;
    auto* stack = new QStackedWidget(&owner);
    owner.setCentralWidget(stack);
    for (int cycle = 0; cycle < 3; ++cycle)
    {
        QPointer<QTimer> refresh;
        QPointer<QDockWidget> retired;
        {
            SagaEditor::QtUIMainWindow editorWindow(owner, *stack);
            editorWindow.DockPanel(new QWidget(), "saga.panel.hierarchy",
                                   "Hierarchy", SagaEditor::UIDockArea::Left);
            retired = owner.findChild<QDockWidget*>("saga.panel.hierarchy");
            ASSERT_FALSE(retired.isNull());
            const auto timers = owner.findChildren<QTimer*>(kDockChromeTimerObjectName);
            ASSERT_EQ(timers.size(), 1);
            refresh = timers.front();
            refresh->stop();
            Q_EMIT owner.tabifiedDockWidgetActivated(retired.data());
            ASSERT_TRUE(refresh->isActive());
            ASSERT_TRUE(QMetaObject::invokeMethod(
                refresh.data(), "timeout", Qt::QueuedConnection));
            editorWindow.UndockPanel("saga.panel.hierarchy");
        }

        ASSERT_TRUE(refresh.isNull());
        if (retired)
            QCoreApplication::sendPostedEvents(retired.data(), QEvent::DeferredDelete);
        EXPECT_TRUE(retired.isNull());
        QApplication::processEvents();
        EXPECT_TRUE(owner.findChildren<QTimer*>(kDockChromeTimerObjectName).empty());
    }
}

TEST(SagaHomeUiTest, ReplacedShellActionsStopDispatchingBeforeDeferredDeletion)
{
    QMainWindow owner;
    auto* stack = new QStackedWidget(&owner);
    owner.setCentralWidget(stack);
    int calls = 0;
    SagaEditor::QtUIMainWindow editorWindow(owner, *stack);
    editorWindow.SetOnCommand([&calls](const std::string&) { ++calls; });
    SagaEditor::ShellLayout layout;
    layout.menus.push_back({"File", {{"Save", "saga.test.save", {}, false}}});
    layout.mainToolbarItems.push_back({"Play", "saga.command.world.play", {}, false});
    editorWindow.ApplyShellLayout(layout);
    QPointer<QAction> save = FindCommand(&owner, "saga.test.save");
    QPointer<QAction> play = FindCommand(&owner, "saga.command.world.play");
    ASSERT_FALSE(save.isNull());
    ASSERT_FALSE(play.isNull());
    save->trigger();
    play->trigger();
    ASSERT_EQ(calls, 2);

    editorWindow.ApplyShellLayout(layout);
    if (save)
        save->trigger();
    if (play)
        play->trigger();
    EXPECT_EQ(calls, 2);

    auto* current = FindCommand(&owner, "saga.test.save");
    ASSERT_NE(current, nullptr);
    EXPECT_NE(current, save.data());
    current->trigger();
    EXPECT_EQ(calls, 3);
    editorWindow.ApplyShellLayout(SagaEditor::ShellLayout{});
    EXPECT_EQ(FindCommand(&owner, "saga.test.save"), nullptr);
    EXPECT_EQ(FindCommand(&owner, "saga.command.world.play"), nullptr);
}

TEST(SagaHomeUiTest, QueuedMenuCommandCannotReachNextEditor)
{
    QMainWindow owner;
    auto* stack = new QStackedWidget(&owner);
    owner.setCentralWidget(stack);
    int oldCalls = 0;
    int newCalls = 0;
    QPointer<QAction> pending;
    QPointer<QMenu> menu;
    SagaEditor::ShellLayout layout;
    layout.menus.push_back({"File", {{"Save", "saga.test.save", {}, false}}});
    {
        SagaEditor::QtUIMainWindow first(owner, *stack);
        first.SetOnCommand([&oldCalls](const std::string&) { ++oldCalls; });
        first.ApplyShellLayout(layout);
        pending = FindCommand(&owner, "saga.test.save");
        ASSERT_FALSE(pending.isNull());
        menu = qobject_cast<QMenu*>(pending->parent());
        ASSERT_FALSE(menu.isNull());
        ASSERT_TRUE(QMetaObject::invokeMethod(
            pending.data(), "trigger", Qt::QueuedConnection));
    }

    SagaEditor::QtUIMainWindow second(owner, *stack);
    second.SetOnCommand([&newCalls](const std::string&) { ++newCalls; });
    second.ApplyShellLayout(layout);
    if (pending)
        QCoreApplication::sendPostedEvents(pending.data(), QEvent::MetaCall);
    EXPECT_EQ(oldCalls, 0);
    EXPECT_EQ(newCalls, 0);
    if (menu)
        QCoreApplication::sendPostedEvents(menu.data(), QEvent::DeferredDelete);
    EXPECT_TRUE(menu.isNull());
    EXPECT_TRUE(pending.isNull());

    auto* current = FindCommand(&owner, "saga.test.save");
    ASSERT_NE(current, nullptr);
    current->trigger();
    EXPECT_EQ(newCalls, 1);
}

TEST(SagaHomeUiTest, FeedbackActionOnlyRunsOnTheCurrentToolbar)
{
    QMainWindow owner;
    auto* stack = new QStackedWidget(&owner);
    owner.setCentralWidget(stack);
    int clicks = 0;
    SagaEditor::QtUIMainWindow editorWindow(owner, *stack);
    SagaEditor::ShellLayout header;
    header.mainToolbarItems.push_back({"Play", "saga.command.world.play", {}, false});
    editorWindow.ApplyShellLayout(header);
    EXPECT_EQ(owner.findChild<QAction*>("SagaEditorFeedback"), nullptr);
    editorWindow.SetOnFeedback([&] { ++clicks; });
    editorWindow.ApplyShellLayout(header);
    QPointer<QAction> first = owner.findChild<QAction*>("SagaEditorFeedback");
    ASSERT_TRUE(first);
    first->trigger();
    EXPECT_EQ(clicks, 1);
    editorWindow.ApplyShellLayout(header);
    if (first)
        first->trigger();
    EXPECT_EQ(clicks, 1);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    const auto actions = owner.findChildren<QAction*>("SagaEditorFeedback");
    ASSERT_EQ(actions.size(), 1);
    actions.first()->trigger();
    EXPECT_EQ(clicks, 2);
}

TEST(SagaHomeUiTest, DetachingHeaderRestoresTheBorrowedMenuBar)
{
    QMainWindow owner;
    auto* stack = new QStackedWidget(&owner);
    owner.setCentralWidget(stack);
    QPointer<QMenuBar> original = owner.menuBar();
    original->setVisible(true);
    ASSERT_FALSE(original->isHidden());
    {
        SagaEditor::QtUIMainWindow editorWindow(owner, *stack);
        SagaEditor::ShellLayout header;
        header.mainToolbarItems.push_back({"Play", "saga.command.world.play", {}, false});
        editorWindow.ApplyShellLayout(header);
        ASSERT_FALSE(original.isNull());
        EXPECT_TRUE(original->isHidden());
        // The previous toolbar is still waiting for deferred deletion.
        editorWindow.ApplyShellLayout(header);
    }

    ASSERT_FALSE(original.isNull());
    EXPECT_EQ(owner.menuWidget(), original.data());
    EXPECT_FALSE(original->isHidden());
    owner.setWindowTitle(QStringLiteral("Home"));
}

TEST(SagaHomeUiTest, AttachedEditorLeavesClosePolicyWithProductWindow)
{
    CloseOwningMainWindow owner;
    auto* stack = new QStackedWidget(&owner);
    owner.setCentralWidget(stack);
    int editorCloseCallbackCount = 0;
    SagaEditor::QtUIMainWindow editorWindow(owner, *stack);
    editorWindow.SetOnClose([&editorCloseCallbackCount]
    {
        ++editorCloseCallbackCount;
        return true;
    });

    owner.close();

    EXPECT_EQ(owner.closeEventCount, 1);
    EXPECT_EQ(editorCloseCallbackCount, 0);
}
} // namespace

TEST(SagaHomeUiTest, LearnPageGuidesTheFirstGameInSevenSteps)
{
    SagaProduct::SagaMainWindow window(QApplication::applicationFilePath().toStdString());
    QApplication::processEvents();

    EXPECT_NE(window.findChild<QWidget*>("SagaLearnPage"), nullptr);
    EXPECT_NE(window.findChild<QPushButton*>("SagaLearnStartFirstGame"), nullptr);
    EXPECT_NE(window.findChild<QPushButton*>("SagaLearnStartCoinRush"), nullptr);
    const auto request = SagaEditor::MakeProjectTemplateRequest(
        SagaEditor::ProjectTemplateId::CoinRushArena, {}, "My race", QApplication::applicationFilePath().toStdString());
    EXPECT_EQ(request.seed.filename(), "CoinRushArena");
    for (int step = 1; step <= 7; ++step)
        EXPECT_NE(window.findChild<QFrame*>(QStringLiteral("SagaLearnStep%1").arg(step)), nullptr) << step;
    EXPECT_EQ(window.findChild<QFrame*>("SagaLearnStep8"), nullptr);
}

TEST(SagaHomeUiTest, AddMenuObjectsUndoRedoAndSave)
{
    // The first minutes in the editor, clicked through the real window: add
    // objects from the hierarchy's Add menu, change your mind with Undo and
    // Redo, and save what is on screen.
    QTemporaryDir parent;
    ASSERT_TRUE(parent.isValid());
    const auto root = std::filesystem::path(parent.path().toStdString()) / "Roundtrip";
    SagaProduct::SagaMainWindow window(QApplication::applicationFilePath().toStdString());
    ASSERT_TRUE(CreateEmptyProject(window, root).passed);
    ASSERT_TRUE(WaitUntil([&] { return HierarchyHas(window, "Ground"); }, 10000));

    auto* addCube = window.findChild<QAction*>("saga.hierarchy.create.cube");
    ASSERT_NE(addCube, nullptr) << "the Add menu offers a cube";

    addCube->trigger();
    ASSERT_TRUE(WaitUntil([&] { return HierarchyHas(window, "Cube"); }, 10000));
    auto* addLight = window.findChild<QAction*>("saga.hierarchy.create.light");
    ASSERT_NE(addLight, nullptr) << "the Add menu offers a light";
    addLight->trigger();
    ASSERT_TRUE(WaitUntil([&] { return HierarchyHas(window, "Light"); }, 10000));
    EXPECT_TRUE(WaitUntil([&] { return window.windowTitle() == "Saga — Roundtrip •"; }, 5000));

    auto* undo = WaitForEnabledCommand(window, "saga.command.edit.undo");
    ASSERT_NE(undo, nullptr) << StatusText(window);
    undo->trigger();
    ASSERT_TRUE(WaitUntil([&] { return !HierarchyHas(window, "Light"); }, 5000)) << "Undo removes the light: " << StatusText(window);
    EXPECT_TRUE(HierarchyHas(window, "Cube")) << "Undo takes back one step only";
    auto* redo = WaitForEnabledCommand(window, "saga.command.edit.redo");
    ASSERT_NE(redo, nullptr) << StatusText(window);
    redo->trigger();
    EXPECT_TRUE(WaitUntil([&] { return HierarchyHas(window, "Light"); }, 5000)) << "Redo brings it back";

    auto* save = WaitForEnabledCommand(window, "saga.command.file.save");
    ASSERT_NE(save, nullptr) << StatusText(window);
    save->trigger();
    ASSERT_TRUE(WaitUntil([&] { return window.windowTitle() == "Saga — Roundtrip"; }, 5000))
        << "save left the title " << window.windowTitle().toStdString() << ": " << StatusText(window);
    const auto scene = ReadTextFile(root / "Scenes/Main.sagascene");
    EXPECT_NE(scene.find("\"Cube\""), std::string::npos);
    EXPECT_NE(scene.find("\"Light\""), std::string::npos);
    window.ReturnHome();
    QApplication::processEvents();
}
