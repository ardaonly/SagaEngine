// SPDX-License-Identifier: MPL-2.0

#include "GameExportResultPanel.h"
#include "SagaEditor/Standalone/NativeAotCompiler.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <chrono>
#include <exception>
#include <utility>

namespace SagaEditor
{
namespace
{
QString Display(const std::filesystem::path& path)
{
    return QDir::toNativeSeparators(QString::fromStdString(SagaEngine::Core::PathToUtf8(path)));
}

QLabel* Text(const QString& value)
{
    auto* label = new QLabel(value);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}

QPushButton* Action(const QString& title, const char* name)
{
    auto* button = new QPushButton(title);
    button->setObjectName(name);
    button->setAutoDefault(false);
    return button;
}
} // namespace

GameExportResultPanel::GameExportResultPanel(ExportedGame game, std::function<void()> back,
    std::function<void()> closeDialog, QWidget* parent)
    : QWidget(parent), game_(std::move(game)), close_(std::move(closeDialog))
{
    setObjectName("exportResult");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(14);
    auto* heading = Text(tr("%1 exported").arg(QString::fromStdString(game_.title)));
    heading->setProperty("role", "pageTitle");
    layout->addWidget(heading);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* body = new QWidget;
    scroll->setWidget(body);
    layout->addWidget(scroll, 1);
    auto* content = new QVBoxLayout(body);
    content->setContentsMargins(0, 0, 8, 0);
    content->setSpacing(10);
    auto* summary = new QFormLayout;
    summary->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    content->addLayout(summary);
    const QLocale locale;
    summary->addRow(tr("Build"), Text(tr("%1  /  %2  /  %3  /  %4 s")
        .arg(QString::fromLatin1(GameExportModeName(game_.mode)),
             QString::fromLatin1(DistributionName(game_.distribution)),
             game_.native ? tr("Native code") : tr("Managed code"),
             locale.toString(static_cast<double>(game_.elapsed.count()) / 1000, 'f', 1))));
    summary->addRow(tr("Launcher"), Text(Display(game_.folder / game_.launcher)));
    summary->addRow(tr("Output"), Text(tr("%1 files  /  %2")
        .arg(game_.files).arg(locale.formattedDataSize(static_cast<qint64>(game_.bytes)))));
    summary->addRow(tr("Content"), Text(game_.packed
        ? tr("%1 objects  /  %2 source  /  %3 packed").arg(game_.objects)
              .arg(locale.formattedDataSize(static_cast<qint64>(game_.contentBytes)),
                   locale.formattedDataSize(static_cast<qint64>(game_.packBytes)))
        : tr("Loose files")));
    if (game_.mode == GameExportMode::Development)
        content->addWidget(Text(tr("Development includes symbols and diagnostics. Keep this build private.")));
    if (!game_.nativeNotice.empty()) content->addWidget(Text(QString::fromStdString(game_.nativeNotice)));
    if (!game_.zip.empty()) summary->addRow(tr("ZIP"), Text(Display(game_.zip)));
    if (!game_.zipProblem.empty())
    {
        auto* warning = Text(tr("Folder complete. ZIP unavailable. %1").arg(QString::fromStdString(game_.zipProblem)));
        warning->setObjectName("exportZipProblem");
        content->addWidget(warning);
    }
    auto* files = new QHBoxLayout;
    content->addLayout(files);
    auto* folder = Action(tr("Open folder"), "exportOpenFolder");
    files->addWidget(folder);
    connect(folder, &QPushButton::clicked, this, [this] { Open(game_.folder); });
    if (!game_.zip.empty())
    {
        auto* archive = Action(tr("Open ZIP location"), "exportOpenArchive");
        files->addWidget(archive);
        connect(archive, &QPushButton::clicked, this, [this] { Open(game_.zip.parent_path()); });
    }
    if (game_.needsCppTools)
    {
        auto* install = Action(tr("Install C++ tools..."), "exportInstallTools");
        files->addWidget(install);
        connect(install, &QPushButton::clicked, this, [this]
        {
            if (QMessageBox::question(this, tr("Install C++ Build Tools?"),
                tr("Start Microsoft's installer for native C# exports (about 3 GB)? Export again afterwards."),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
            std::string error;
            if (!StartCppBuildToolsInstall(error))
                QMessageBox::warning(this, tr("Could not start installer"), QString::fromStdString(error));
        });
    }
    files->addStretch();
    auto* test = Text(tr("Test this export"));
    test->setProperty("role", "sectionTitle");
    content->addWidget(test);
    if (game_.distribution == GameDistribution::Client)
    {
        auto* join = new QHBoxLayout;
        address_ = new QLineEdit;
        address_->setObjectName("exportRunAddress");
        address_->setPlaceholderText(tr("Join code or server address"));
        address_->setMaxLength(255);
        player_ = new QLineEdit(tr("Player"));
        player_->setObjectName("exportRunPlayer");
        player_->setPlaceholderText(tr("Player name"));
        player_->setMaxLength(32);
        join->addWidget(address_, 2);
        join->addWidget(player_, 1);
        content->addLayout(join);
    }
    if (game_.distribution == GameDistribution::GameAndServer)
    {
        server_ = new QCheckBox(tr("Start the dedicated server instead of the game"));
        server_->setObjectName("exportRunServer");
        content->addWidget(server_);
    }
    if (server_ || game_.distribution == GameDistribution::DedicatedServer)
        content->addWidget(Text(tr("The server listens on its configured port. Tests skip automatic port forwarding.")));
#ifdef _WIN32
    if (game_.consoleMode == "OnDemand")
    {
        console_ = new QCheckBox(tr("Show console for this test"));
        console_->setObjectName("exportRunConsole");
        content->addWidget(console_);
    }
#endif
    status_ = Text(game_.cancelled ? tr("Cancelled after publishing. The folder is available.") :
        address_ ? tr("Enter the server and player name, then choose Join.") :
        tr("Ready to test. Closing this window stops the test."));
    status_->setObjectName("exportRunStatus");
    content->addWidget(status_);
    auto* actions = new QHBoxLayout;
    content->addLayout(actions);
    run_ = Action(address_ ? tr("Join") : tr("Run"), "exportRun");
    run_->setProperty("kind", "primary");
    stop_ = Action(tr("Stop"), "exportStop");
    reports_ = Action(tr("Open reports"), "exportOpenReports");
    auto* copy = Action(tr("Copy details"), "exportCopyDetails");
    for (auto* button : {run_, stop_, reports_, copy}) actions->addWidget(button);
    actions->addStretch();
    content->addStretch();
    auto* bottom = new QHBoxLayout;
    layout->addLayout(bottom);
    back_ = Action(tr("Back to settings"), "exportBack");
    auto* done = Action(tr("Close"), "exportClose");
    bottom->addWidget(back_);
    bottom->addStretch();
    bottom->addWidget(done);
    timer_ = new QTimer(this);
    timer_->setInterval(100);
    connect(timer_, &QTimer::timeout, this, &GameExportResultPanel::Poll);
    connect(run_, &QPushButton::clicked, this, &GameExportResultPanel::Start);
    connect(stop_, &QPushButton::clicked, this, &GameExportResultPanel::Stop);
    connect(reports_, &QPushButton::clicked, this, [this] { Open(last_.reports); });
    connect(copy, &QPushButton::clicked, this, &GameExportResultPanel::CopyDetails);
    connect(back_, &QPushButton::clicked, this, std::move(back));
    connect(done, &QPushButton::clicked, this, close_);
    Busy(false);
}

GameExportResultPanel::~GameExportResultPanel()
{
    if (control_) control_->stop = true;
    // The worker captures no widgets. Its future joins after the stop request.
}

void GameExportResultPanel::Open(const std::filesystem::path& folder)
{
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(Display(folder))))
        QMessageBox::warning(this, tr("Cannot open folder"), Display(folder));
}

void GameExportResultPanel::CopyDetails() const
{
    QStringList lines{QString::fromStdString(game_.title),
        QString::fromLatin1(GameExportModeName(game_.mode)),
        QString::fromLatin1(DistributionName(game_.distribution)),
        Display(game_.folder / game_.launcher),
        tr("%1 files, %2 bytes").arg(game_.files).arg(game_.bytes)};
    if (!game_.zip.empty()) lines << Display(game_.zip);
    if (!game_.zipProblem.empty()) lines << QString::fromStdString(game_.zipProblem);
    if (!last_.reports.empty()) lines << Display(last_.reports);
    if (const auto id = game_.hashes.find("snapshot"); id != game_.hashes.end())
        lines << tr("Snapshot %1").arg(QString::fromStdString(id->second));
    lines << status_->text();
    QApplication::clipboard()->setText(lines.join('\n'));
}

void GameExportResultPanel::RunOrPrompt()
{
    if (address_) address_->setFocus();
    else Start();
}

void GameExportResultPanel::Busy(bool running)
{
    run_->setEnabled(!running);
    stop_->setEnabled(running);
    reports_->setEnabled(!running && !last_.reports.empty());
    back_->setEnabled(!running);
    if (address_) address_->setEnabled(!running);
    if (player_) player_->setEnabled(!running);
    if (console_) console_->setEnabled(!running);
    if (server_) server_->setEnabled(!running);
}

void GameExportResultPanel::Start()
{
    if (pending_.valid() || closing_) return;
    ExportRunOptions options;
    if (address_)
    {
        options.address = address_->text().trimmed().toStdString();
        options.playerName = player_->text().trimmed().toStdString();
    }
    options.console = console_ && console_->isChecked();
    options.server = server_ && server_->isChecked();
    last_ = {};
    ready_ = false;
    control_ = std::make_shared<ExportRunControl>();
    status_->setText(tr("Verifying the exported files and waiting for startup..."));
    Busy(true);
    try
    {
        pending_ = std::async(std::launch::async, [game = game_, options, control = control_]
        {
            return RunExportedGame(game, options, *control);
        });
        timer_->start();
    }
    catch (const std::exception& error)
    {
        Busy(false);
        status_->setText(QString::fromUtf8(error.what()));
    }
}

void GameExportResultPanel::Stop()
{
    if (!pending_.valid()) return;
    control_->stop = true;
    stop_->setEnabled(false);
    status_->setText(tr("Stopping test..."));
}

bool GameExportResultPanel::StopBeforeClosing()
{
    if (!pending_.valid()) return false;
    closing_ = true;
    Stop();
    return true;
}

void GameExportResultPanel::Poll()
{
    using namespace std::chrono_literals;
    if (!pending_.valid()) return;
    const auto startup = control_->readyMs.load();
    if (!ready_ && startup >= 0 && !control_->stop.load())
    {
        ready_ = true;
        status_->setText(tr("Running. Ready in %1 ms. Closing this window stops the test.").arg(startup));
    }
    if (pending_.wait_for(0ms) != std::future_status::ready) return;
    timer_->stop();
    try { last_ = pending_.get(); }
    catch (const std::exception& error) { last_.issue = error.what(); }
    Busy(false);
    run_->setText(address_ ? tr("Join again") : tr("Run again"));
    if (!last_.issue.empty())
    {
        const auto issue = QString::fromStdString(last_.issue);
        status_->setText(last_.exitCode < 0 ? issue : tr("Exit %1. %2").arg(last_.exitCode).arg(issue));
    }
    else if (!last_.succeeded) status_->setText(tr("Cancelled before startup."));
    else status_->setText(tr("%1  /  %2 frames  /  %3 ms  /  exit %4")
        .arg(last_.stopped ? tr("Stopped") : tr("Finished")).arg(last_.frames)
        .arg(last_.duration.count()).arg(last_.exitCode));
    if (closing_) close_();
}
} // namespace SagaEditor
