// SPDX-License-Identifier: MPL-2.0

#include "GameExportDialog.h"
#include "GameExportResultPanel.h"
#include "SagaEditor/Standalone/StandaloneBuildCoordinator.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QThreadPool>
#include <QTimer>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QFormLayout>
#include <QStyle>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVariant>
#include <QVBoxLayout>

#include <chrono>
#include <memory>

namespace SagaEditor
{
namespace
{
QString DisplayPath(const std::filesystem::path& path)
{
    return QDir::toNativeSeparators(QString::fromStdString(SagaEngine::Core::PathToUtf8(path)));
}

#ifdef _WIN32
QByteArray ImportIcon(const QString& path)
{
    QImageReader reader(path);
    const auto format = reader.format().toLower();
    if (format != "ico" && format != "png") return {};
    if (format == "ico")
    {
        int best = 0;
        int width = 0;
        const int count = reader.imageCount();
        if (count > 256) return {};
        for (int frame = 0; frame < count; ++frame)
        {
            if (!reader.jumpToImage(frame)) break;
            if (reader.size().width() > width)
            {
                width = reader.size().width();
                best = frame;
            }
        }
        reader.jumpToImage(best);
    }
    const auto size = reader.size();
    if (size.width() < 16 || size.width() > 4096 || size.width() != size.height()) return {};
    const auto original = reader.read();
    if (original.isNull() || original.size() != size) return {};
    // Draw onto a new surface to drop source metadata and guarantee an alpha channel.
    QImage image(256, 256, QImage::Format_RGBA8888);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(image.rect(), original);
    painter.end();
    QBuffer buffer;
    if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) return {};
    return buffer.data().toBase64();
}
#endif
}

GameExportDialog::GameExportDialog(GameExportSettings settings, IUIMainWindow::ExportCallback start,
                                   std::function<void()> cancel, QWidget* parent,
                                   IUIMainWindow::ExportInspector inspect)
    : QDialog(parent), inspect_(std::move(inspect)), settings_(std::move(settings)),
      start_(std::move(start)), cancel_(std::move(cancel))
{
    setObjectName("SagaGameExportDialog");
    setWindowTitle(tr("Export Game"));
    setSizeGripEnabled(true);
    resize(850, 600);
    auto* pages = new QVBoxLayout(this);
    pages->setContentsMargins(0, 0, 0, 0);
    formPage_ = new QWidget;
    pages->addWidget(formPage_);
    auto* layout = new QVBoxLayout(formPage_);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(14);
    auto* heading = new QLabel(tr("Export Game"));
    heading->setProperty("role", "pageTitle");
    layout->addWidget(heading);

    auto* row = new QHBoxLayout;
    row->setSpacing(22);
    layout->addLayout(row, 1);
    auto* tabs = new QTabWidget;
    tabs->setObjectName("exportTabs");
    fields_ = tabs;
    auto* general = new QWidget;
    tabs->addTab(general, tr("General"));
    auto* form = new QVBoxLayout(general);
    form->setContentsMargins(14, 12, 14, 12);
    form->setSpacing(7);
    row->addWidget(fields_, 6);
    auto* mode = new QComboBox;
    mode->setObjectName("exportMode");
    mode->addItem(tr("Release"), static_cast<int>(GameExportMode::Release));
    mode->addItem(tr("Development"), static_cast<int>(GameExportMode::Development));
    mode->setCurrentIndex(mode->findData(static_cast<int>(settings_.options.mode)));
    auto* modeLabel = new QLabel(tr("Build profile"));
    modeLabel->setBuddy(mode);
    auto* distribution = new QComboBox;
    distribution->setObjectName("exportDistribution");
    distribution->addItem(tr("Game Only"), static_cast<int>(GameDistribution::GameOnly));
    distribution->addItem(tr("Game + Server"), static_cast<int>(GameDistribution::GameAndServer));
    distribution->addItem(tr("Dedicated Server"), static_cast<int>(GameDistribution::DedicatedServer));
    distribution->addItem(tr("Join Server (Client)"), static_cast<int>(GameDistribution::Client));
    distribution->setCurrentIndex(distribution->findData(static_cast<int>(settings_.options.distribution)));
    auto* distributionLabel = new QLabel(tr("Distribution"));
    distributionLabel->setBuddy(distribution);
    auto* profiles = new QHBoxLayout;
    auto* modes = new QVBoxLayout;
    modes->addWidget(modeLabel);
    modes->addWidget(mode);
    auto* destinations = new QVBoxLayout;
    destinations->addWidget(distributionLabel);
    destinations->addWidget(distribution);
    profiles->addLayout(modes, 4);
    profiles->addLayout(destinations, 5);
    form->addLayout(profiles);
    const auto field = [](QVBoxLayout* section, const QString& label, const char* objectName, const QString& text)
    {
        auto* caption = new QLabel(label);
        auto* input = new QLineEdit(text);
        input->setObjectName(objectName);
        input->setClearButtonEnabled(true);
        caption->setBuddy(input);
        section->addWidget(caption);
        return input;
    };
    name_ = field(form, tr("Game name"), "exportGameName", QString::fromStdString(settings_.options.gameName));
    name_->setToolTip(tr("Names the exported folder and ZIP. Your project keeps its original name."));
    form->addWidget(name_);
    launcher_ = field(form, tr("Launch file name"), "exportLauncher",
                      QString::fromStdString(settings_.options.launcherName));
    launcher_->setPlaceholderText(DisplayPath(StandaloneLauncherFileName().stem()));
    auto* launchRow = new QHBoxLayout;
    launchRow->addWidget(launcher_);
    const auto extension = DisplayPath(StandaloneLauncherFileName().extension());
    if (!extension.isEmpty()) launchRow->addWidget(new QLabel(extension));
    form->addLayout(launchRow);
    location_ = field(form, tr("Export to"), "exportRoot", DisplayPath(settings_.exportsRoot));
    auto* browse = new QPushButton(tr("Browse..."));
    browse->setAutoDefault(false);
    auto* locationRow = new QHBoxLayout;
    locationRow->addWidget(location_);
    locationRow->addWidget(browse);
    form->addLayout(locationRow);
#ifdef _WIN32
    auto* console = new QComboBox;
    console->setObjectName("exportConsole");
    console->addItem(tr("Disabled"), QStringLiteral("Disabled"));
    console->addItem(tr("On demand (use --console)"), QStringLiteral("OnDemand"));
    console->addItem(tr("Always open"), QStringLiteral("Always"));
    console->setCurrentIndex(console->findData(QString::fromStdString(settings_.options.ConsoleMode())));
    auto* consoleLabel = new QLabel(tr("Game console"));
    consoleLabel->setBuddy(console);
    form->addWidget(consoleLabel);
    form->addWidget(console);
    connect(console, &QComboBox::currentIndexChanged, this, [this, console]
    {
        auto& options = settings_.options;
        auto& value = options.mode == GameExportMode::Development
            ? options.developmentConsole : options.consoleMode;
        value = console->currentData().toString().toStdString();
        Refresh();
    });
#endif
    form->addSpacing(4);
    pack_ = new QCheckBox(tr("Pack game content into Content.pak"));
    pack_->setObjectName("exportPackContent");
    pack_->setToolTip(tr("Stores cooked objects together. Leave unchecked for loose files. "
                         "Sound banks and UI resources stay accessible as files."));
    pack_->setChecked(settings_.options.Packed());
    form->addWidget(pack_);
    zip_ = new QCheckBox(tr("Also create a ZIP to share"));
    zip_->setObjectName("exportZip");
    zip_->setChecked(settings_.options.ZipEnabled());
    form->addWidget(zip_);
    form->addStretch();

    auto* identity = new QWidget;
    tabs->addTab(identity, tr("Game identity"));
    auto* details = new QVBoxLayout(identity);
    details->setContentsMargins(14, 12, 14, 12);
    details->setSpacing(7);
    const auto& info = settings_.options.identity;
    title_ = field(details, tr("Window title"), "exportTitle", QString::fromStdString(info.title));
    details->addWidget(title_);
    company_ = field(details, tr("Studio or publisher"), "exportCompany", QString::fromStdString(info.company));
    company_->setPlaceholderText(tr("Optional"));
    details->addWidget(company_);
    version_ = field(details, tr("Game version"), "exportVersion", QString::fromStdString(info.version));
    version_->setPlaceholderText("1.0.0");
    details->addWidget(version_);
#ifdef _WIN32
    details->addWidget(new QLabel(tr("Game icon")));
    auto* choose = new QPushButton(tr("Choose image..."));
    choose->setObjectName("exportChooseIcon");
    choose->setAutoDefault(false);
    removeIcon_ = new QPushButton(tr("Remove"));
    removeIcon_->setObjectName("exportRemoveIcon");
    removeIcon_->setAutoDefault(false);
    auto* icons = new QHBoxLayout;
    icons->addWidget(choose);
    icons->addWidget(removeIcon_);
    details->addLayout(icons);
    auto* hint = new QLabel(tr("Use a square PNG or ICO. The icon is saved with your project and embedded in the EXE."));
    hint->setWordWrap(true);
    hint->setProperty("role", "muted");
    details->addWidget(hint);
    connect(choose, &QPushButton::clicked, this, [this]
    {
        const auto path = QFileDialog::getOpenFileName(this, tr("Choose game icon"), {},
            tr("Game icons (*.png *.ico)"));
        if (path.isEmpty()) return;
        const auto icon = ImportIcon(path);
        if (icon.isEmpty())
        {
            QMessageBox::warning(this, tr("Cannot use this icon"),
                tr("Choose a square PNG or ICO between 16 and 4096 pixels wide."));
            return;
        }
        settings_.options.identity.iconPng = icon.toStdString();
        RefreshIcon();
        Refresh();
    });
    connect(removeIcon_, &QPushButton::clicked, this, [this]
    {
        settings_.options.identity.iconPng.clear();
        RefreshIcon();
        Refresh();
    });
#endif
    details->addStretch();

    auto* serverTab = new QWidget;
    const int serverIndex = tabs->addTab(serverTab, tr("Server"));
    tabs->setTabEnabled(serverIndex, IncludesServer(settings_.options.distribution));
    auto* hosting = new QVBoxLayout(serverTab);
    hosting->setContentsMargins(14, 14, 14, 14);
    hosting->setSpacing(12);
    auto* serverInfo = new QLabel(tr("Server defaults are written to Server/server-settings.txt. "
                                      "Hosts can edit that file and restart the server."));
    serverInfo->setWordWrap(true);
    hosting->addWidget(serverInfo);
    auto* controls = new QFormLayout;
    const auto spin = [controls](const QString& title, const char* id, int low, int high, int value)
    {
        auto* input = new QSpinBox;
        input->setObjectName(id);
        input->setRange(low, high);
        input->setValue(value);
        input->setGroupSeparatorShown(false);
        controls->addRow(title, input);
        return input;
    };
    const auto& defaults = settings_.options.server;
    auto* port = spin(tr("UDP port"), "exportServerPort", 1, 65535, defaults.port);
    auto* players = spin(tr("Maximum players"), "exportMaxPlayers", 1, 64, defaults.maxPlayers);
    auto* range = spin(tr("Visibility range"), "exportPlayerRange", 0, 100000, defaults.playerRange);
    range->setSpecialValueText(tr("Unlimited"));
    range->setSuffix(tr(" m"));
    hosting->addLayout(controls);
    auto* openPort = new QCheckBox(tr("Request automatic port forwarding (UPnP)"));
    openPort->setObjectName("exportOpenPort");
    openPort->setChecked(defaults.openPort);
    hosting->addWidget(openPort);
    auto* note = new QLabel(tr("Leave this off for LAN games. On supported routers, enabling it can "
                               "make this server reachable from the internet."));
    note->setWordWrap(true);
    note->setProperty("role", "muted");
    hosting->addWidget(note);
#ifdef _WIN32
    auto* consoleNote = new QLabel(tr("The server opens a console unless Game console is Disabled. "
                                      "The player keeps the selected console behavior."));
    consoleNote->setWordWrap(true);
    consoleNote->setProperty("role", "muted");
    hosting->addWidget(consoleNote);
#endif
    hosting->addStretch();
    const auto updateServer = [this, port, players, range, openPort]
    {
        settings_.options.server = {port->value(), players->value(), range->value(), openPort->isChecked()};
        Refresh();
    };
    for (auto* input : {port, players, range}) connect(input, &QSpinBox::valueChanged, this, updateServer);
    connect(openPort, &QCheckBox::toggled, this, updateServer);
    connect(distribution, &QComboBox::currentIndexChanged, this, [this, distribution, tabs, serverIndex]
    {
        auto& selected = settings_.options.distribution;
        selected = static_cast<GameDistribution>(distribution->currentData().toInt());
        tabs->setTabEnabled(serverIndex, IncludesServer(selected));
        Refresh();
    });

    if (inspect_)
    {
        auto* page = new QWidget;
        auto* column = new QVBoxLayout(page);
        auto* info = new QLabel(tr("Check this export without saving the project. "
                                   "Point to an item to see its file location."));
        info->setWordWrap(true);
        column->addWidget(info);
        checks_ = new QListWidget;
        checks_->setObjectName("exportChecks");
        checks_->setWordWrap(true);
        checks_->setTextElideMode(Qt::ElideNone);
        checks_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        checks_->setResizeMode(QListView::Adjust);
        checks_->setSpacing(4);
        column->addWidget(checks_, 1);
        recheck_ = new QPushButton(tr("Check again"));
        recheck_->setObjectName("exportRecheck");
        recheck_->setAutoDefault(false);
        column->addWidget(recheck_, 0, Qt::AlignLeft);
        checksTab_ = tabs->addTab(page, tr("Checks"));
        checkTimer_ = new QTimer(this);
        checkTimer_->setSingleShot(true);
        connect(checkTimer_, &QTimer::timeout, this, &GameExportDialog::AdvanceChecks);
        connect(recheck_, &QPushButton::clicked, this, [this] { QueueChecks(0); });
    }

    auto* preview = new QVBoxLayout;
    row->addLayout(preview, 5);
    auto* previewTitle = new QLabel(tr("Output preview"));
    previewTitle->setProperty("role", "sectionTitle");
    preview->addWidget(previewTitle);
    auto* card = new QHBoxLayout;
    appIcon_ = new QLabel;
    appIcon_->setFixedSize(48, 48);
    card->addWidget(appIcon_);
    auto* labels = new QVBoxLayout;
    appTitle_ = new QLabel;
    appTitle_->setObjectName("exportTitlePreview");
    appTitle_->setProperty("role", "sectionTitle");
    appDetails_ = new QLabel;
    appDetails_->setProperty("role", "muted");
    for (auto* label : {appTitle_, appDetails_})
    {
        label->setTextFormat(Qt::PlainText);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        labels->addWidget(label);
    }
    card->addLayout(labels, 1);
    preview->addLayout(card);
    auto* tree = new QTreeWidget;
    tree->setObjectName("exportPreview");
    tree->setHeaderHidden(true);
    tree->setSelectionMode(QAbstractItemView::NoSelection);
    tree->setIndentation(16);
    tree->setMinimumWidth(220);
    tree->setUniformRowHeights(true);
    preview->addWidget(tree);
    const auto folderIcon = style()->standardIcon(QStyle::SP_DirIcon);
    const auto fileIcon = style()->standardIcon(QStyle::SP_FileIcon);
    folder_ = new QTreeWidgetItem(tree);
    folder_->setIcon(0, folderIcon);
    play_ = new QTreeWidgetItem(folder_);
    play_->setIcon(0, style()->standardIcon(QStyle::SP_MediaPlay));
    auto* data = new QTreeWidgetItem(folder_, QStringList{QStringLiteral("Data")});
    data->setIcon(0, folderIcon);
    const auto item = [&](const QString& label, const QIcon& icon)
    {
        auto* child = new QTreeWidgetItem(data, QStringList{label});
        child->setIcon(0, icon);
        return child;
    };
    join_ = item(DisplayPath(StandaloneJoinFileName()), fileIcon);
    item("bin", folderIcon);
    auto* project = item("Project", folderIcon);
    packItem_ = new QTreeWidgetItem(project, QStringList{QStringLiteral("Content.pak")});
    packItem_->setIcon(0, fileIcon);
    diagnosticsFolder_ = new QTreeWidgetItem(project, QStringList{QStringLiteral("Diagnostics")});
    diagnosticsFolder_->setIcon(0, folderIcon);
    server_ = item("Server", folderIcon);
    const auto serverItem = [&](const QString& name)
    {
        auto* entry = new QTreeWidgetItem(server_, QStringList{name});
        entry->setIcon(0, fileIcon);
        return entry;
    };
    startServer_ = serverItem(DisplayPath(StandaloneServerLauncherPath().filename()));
#ifdef _WIN32
    serverItem(QStringLiteral("Stop Server.exe"));
#else
    serverItem(QStringLiteral("stop-server.sh"));
#endif
    serverItem(QStringLiteral("server-settings.txt"));
    serverItem(QStringLiteral("README.txt"));
    runtimeFolder_ = item("runtime", folderIcon);
    for (const auto* file : {"StandaloneManifest.saga.json", "StandalonePublication.saga.json",
                              "StandaloneRun.saga.json"})
        item(QString::fromLatin1(file), fileIcon);
    folder_->setExpanded(true);
    archive_ = new QTreeWidgetItem(tree);
    archive_->setIcon(0, fileIcon);
    profileHint_ = new QLabel;
    profileHint_->setObjectName("exportProfileHint");
    profileHint_->setWordWrap(true);
    preview->addWidget(profileHint_);
    distributionHint_ = new QLabel;
    distributionHint_->setObjectName("exportDistributionHint");
    distributionHint_->setProperty("role", "muted");
    distributionHint_->setWordWrap(true);
    preview->addWidget(distributionHint_);

    status_ = new QLabel;
    status_->setObjectName("exportStatus");
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    layout->addWidget(status_);
    progress_ = new QProgressBar;
    progress_->hide();
    layout->addWidget(progress_);
    auto* buttons = new QDialogButtonBox;
    submit_ = buttons->addButton(tr("Export"), QDialogButtonBox::AcceptRole);
    submit_->setProperty("kind", "primary");
    submit_->setObjectName("exportSubmit");
    submit_->setDefault(true);
    run_ = buttons->addButton(tr("Export && Run"), QDialogButtonBox::ActionRole);
    run_->setObjectName("exportAndRun");
    run_->setAutoDefault(false);
    cancelButton_ = buttons->addButton(QDialogButtonBox::Cancel);
    cancelButton_->setObjectName("exportCancel");
    layout->addWidget(buttons);
    connect(browse, &QPushButton::clicked, this, [this]
    {
        const auto chosen = QFileDialog::getExistingDirectory(this, tr("Choose export folder"),
                                                               location_->text());
        if (!chosen.isEmpty()) location_->setText(QDir::toNativeSeparators(chosen));
    });
    for (auto* edit : {name_, launcher_, location_, title_, company_, version_})
        connect(edit, &QLineEdit::textChanged, this, &GameExportDialog::Refresh);
    connect(pack_, &QCheckBox::toggled, this, [this](bool enabled)
    {
        auto& options = settings_.options;
        if (options.mode == GameExportMode::Development) options.developmentPackContent = enabled;
        else options.packContent = enabled;
        Refresh();
    });
    connect(zip_, &QCheckBox::toggled, this, [this](bool enabled)
    {
        auto& options = settings_.options;
        if (options.mode == GameExportMode::Development) options.developmentZip = enabled;
        else options.createZip = enabled;
        Refresh();
    });
    connect(mode, &QComboBox::currentIndexChanged, this, [=, this]
    {
        auto& options = settings_.options;
        options.mode = static_cast<GameExportMode>(mode->currentData().toInt());
        const QSignalBlocker blockPack(pack_);
        pack_->setChecked(options.Packed());
        const QSignalBlocker blockZip(zip_);
        zip_->setChecked(options.ZipEnabled());
#ifdef _WIN32
        const QSignalBlocker blockConsole(console);
        console->setCurrentIndex(console->findData(QString::fromStdString(options.ConsoleMode())));
#endif
        Refresh();
    });
    connect(submit_, &QPushButton::clicked, this, [this] { Submit(false); });
    connect(run_, &QPushButton::clicked, this, [this] { Submit(true); });
    connect(cancelButton_, &QPushButton::clicked, this, &GameExportDialog::reject);
    RefreshIcon();
    Refresh();
}

void GameExportDialog::RefreshIcon()
{
    QIcon icon = style()->standardIcon(QStyle::SP_MediaPlay);
#ifdef _WIN32
    const auto& encoded = settings_.options.identity.iconPng;
    removeIcon_->setEnabled(!encoded.empty());
    iconValid_ = encoded.empty();
    if (!encoded.empty() && encoded.size() <= 512 * 1024)
    {
        QBuffer source;
        source.setData(QByteArray::fromBase64(QByteArray::fromStdString(encoded)));
        source.open(QIODevice::ReadOnly);
        QImageReader reader(&source, "png");
        reader.setAutoDetectImageFormat(false);
        if (reader.size() == QSize(256, 256))
        {
            const auto image = reader.read();
            iconValid_ = !image.isNull();
            if (iconValid_) icon = QIcon(QPixmap::fromImage(image));
        }
    }
#endif
    appIcon_->setPixmap(icon.pixmap(48, 48));
    play_->setIcon(0, icon);
}

void GameExportDialog::Refresh()
{
    if (running_ || submitting_) return;
    settings_.options.gameName = name_->text().trimmed().toStdString();
    settings_.options.launcherName = launcher_->text().trimmed().toStdString();
    auto& identity = settings_.options.identity;
    identity.title = title_->text().trimmed().toStdString();
    identity.company = company_->text().trimmed().toStdString();
    identity.version = version_->text().trimmed().toStdString();
    settings_.exportsRoot = SagaEngine::Core::PathFromUtf8(
        QDir::fromNativeSeparators(location_->text().trimmed()).toStdString());
    const auto error = iconValid_ ? CheckGameExportSettings(settings_) :
        tr("Remove the invalid icon or choose another image in Game identity.").toStdString();
    const auto folder = name_->text().trimmed();
    title_->setPlaceholderText(folder);
    appTitle_->setText(identity.title.empty() ? folder : title_->text().trimmed());
    appDetails_->setText((identity.company.empty() ? QString{} : company_->text().trimmed() + "  /  ") +
                         version_->text().trimmed());
    for (auto* label : {appTitle_, appDetails_}) label->setToolTip(label->text());
    const bool development = settings_.options.mode == GameExportMode::Development;
    const auto outputName = DisplayPath(GameExportDirectory({}, settings_.options.gameName,
                                                            settings_.options.mode,
                                                            settings_.options.distribution));
    folder_->setText(0, outputName);
    diagnosticsFolder_->setHidden(!development);
    packItem_->setHidden(!settings_.options.Packed());
    const auto distribution = settings_.options.distribution;
    server_->setHidden(!IncludesServer(distribution));
    join_->setHidden(distribution != GameDistribution::GameAndServer);
    switch (distribution)
    {
    case GameDistribution::GameOnly:
        distributionHint_->setText(tr("Opens the game directly. No server or join tools."));
        break;
    case GameDistribution::GameAndServer:
        distributionHint_->setText(tr("Includes the game, Join and hosting tools. Configure hosting in Server."));
        break;
    case GameDistribution::DedicatedServer:
        distributionHint_->setText(tr("Starts a headless server on UDP port %1 for up to %2 players.")
            .arg(settings_.options.server.port).arg(settings_.options.server.maxPlayers));
        break;
    case GameDistribution::Client:
        distributionHint_->setText(tr("Asks for a join code or server address. No hosting tools."));
        break;
    }
    GameExportOptions defaults;
    defaults.gameName = settings_.options.gameName;
    defaults.distribution = distribution;
    launcher_->setPlaceholderText(DisplayPath(GameLauncherFile(GameLauncherStem(defaults)).stem()));
#ifdef _WIN32
    startServer_->setHidden(distribution == GameDistribution::DedicatedServer);
    runtimeFolder_->setHidden(!development);
    const auto releaseHint = tr("Release uses native game code when available. Managed builds include the runtime folder.");
#else
    const auto releaseHint = tr("Release includes the private .NET runtime without C# debug symbols.");
#endif
    profileHint_->setText(development
        ? tr("For testing. Includes .NET, C# debug symbols and diagnostics. Keep this build private.")
        : releaseHint);
    zip_->setText(development ? tr("Also create a test ZIP") :
        distribution == GameDistribution::DedicatedServer ? tr("Also create a server ZIP") :
        tr("Also create a ZIP to share"));
    play_->setText(0, DisplayPath(GameLauncherFile(GameLauncherStem(settings_.options))));
    archive_->setHidden(!settings_.options.ZipEnabled());
    archive_->setText(0, outputName + ".zip");
    for (auto* item : {folder_, play_, archive_}) item->setToolTip(0, item->text(0));
    run_->setText(distribution == GameDistribution::Client ? tr("Export && Join...") :
        distribution == GameDistribution::DedicatedServer ? tr("Export && Start server") : tr("Export && Run"));
    SetSubmitEnabled(error.empty() && !inspect_);
    status_->setText(error.empty() ? tr("Export saves your project and these settings.")
                                   : QString::fromStdString(error));
    if (!inspect_) return;
    if (error.empty()) QueueChecks(300);
    else
    {
        ++revision_;
        checkTimer_->stop();
        recheck_->setEnabled(false);
        checks_->clear();
        checks_->addItem(QString::fromStdString(error));
        fields_->setTabText(checksTab_, tr("Checks (1)"));
    }
}

void GameExportDialog::QueueChecks(int delayMs)
{
    ++revision_;
    SetSubmitEnabled(false);
    recheck_->setEnabled(false);
    checks_->clear();
    checks_->addItem(tr("Checking project, tools and destination..."));
    fields_->setTabText(checksTab_, tr("Checks"));
    status_->setText(tr("Checking export..."));
    checkTimer_->start(delayMs);
}

void GameExportDialog::AdvanceChecks()
{
    using namespace std::chrono_literals;
    if (checkResult_.valid())
    {
        if (checkResult_.wait_for(0ms) != std::future_status::ready)
        {
            checkTimer_->start(40);
            return;
        }
        if (activeRevision_ == revision_)
        {
            GameExportReport report;
            try { report = checkResult_.get(); }
            catch (const std::exception&) { report.checks.clear(); }
            if (report.checks.empty())
                report.checks.push_back({GameExportSeverity::Error, "Checks",
                    "Could not check the export. Try again.", {}});
            const bool start = submitting_;
            submitting_ = false;
            fields_->setEnabled(true);
            ShowChecks(report);
            if (start && report.CanExport() && isVisible()) StartExport();
            return;
        }
    }

    // One job per dialog at a time. A packaged task owns copies of the
    // request and inspector. Closing the dialog never waits on a worker.
    activeRevision_ = revision_;
    auto task = std::make_shared<std::packaged_task<GameExportReport()>>(
        [inspect = inspect_, settings = settings_] { return inspect(settings); });
    checkResult_ = task->get_future();
    QThreadPool::globalInstance()->start([task] { (*task)(); });
    checkTimer_->start(40);
}

void GameExportDialog::ShowChecks(const GameExportReport& report)
{
    checks_->clear();
    int errors = 0;
    int warnings = 0;
    QString firstProblem;
    QString firstWarning;
    for (const auto& result : report.checks)
    {
        const bool blocked = result.severity == GameExportSeverity::Error;
        const bool warning = result.severity == GameExportSeverity::Warning;
        const auto icon = blocked ? QStyle::SP_MessageBoxCritical :
            warning ? QStyle::SP_MessageBoxWarning : QStyle::SP_DialogApplyButton;
        const auto message = QString::fromStdString(result.message);
        if (blocked)
        {
            ++errors;
            if (firstProblem.isEmpty()) firstProblem = message;
        }
        if (warning)
        {
            ++warnings;
            if (firstWarning.isEmpty()) firstWarning = QString::fromStdString(result.label);
        }
        const auto state = blocked ? tr("Blocked") : warning ? tr("Warning") : tr("Passed");
        auto* item = new QListWidgetItem(style()->standardIcon(icon),
            state + QStringLiteral("  /  ") + QString::fromStdString(result.label) + "\n" + message, checks_);
        if (!result.path.empty()) item->setToolTip(DisplayPath(result.path).toHtmlEscaped());
    }
    const auto issues = errors + warnings;
    fields_->setTabText(checksTab_, issues ? tr("Checks (%1)").arg(issues) : tr("Checks"));
    recheck_->setEnabled(true);
    SetSubmitEnabled(report.CanExport());
    if (errors)
        status_->setText(tr("%1 Open Checks for details.").arg(firstProblem));
    else if (warnings)
        status_->setText(tr("Ready with warnings. Review %1 in Checks before exporting.").arg(firstWarning));
    else
        status_->setText(tr("Checks passed. Export saves your project and these settings."));
}

void GameExportDialog::SetSubmitEnabled(bool enabled)
{
    submit_->setEnabled(enabled);
    run_->setEnabled(enabled);
}

void GameExportDialog::Submit(bool runAfter)
{
    if (running_ || submitting_ || result_ || !submit_->isEnabled()) return;
    runAfter_ = runAfter;
    if (inspect_)
    {
        // Validate again before allowing writes if another program changed files.
        submitting_ = true;
        fields_->setEnabled(false);
        QueueChecks(0);
        return;
    }
    StartExport();
}

void GameExportDialog::StartExport()
{
    if (settings_.options.ZipEnabled())
    {
        const auto archive = GameExportDirectory(settings_.exportsRoot,
            settings_.options.gameName, settings_.options.mode, settings_.options.distribution).concat(".zip");
        std::error_code error;
        if (std::filesystem::exists(archive, error) &&
            QMessageBox::question(this, tr("Replace ZIP?"),
                tr("Replace the existing archive?\n%1").arg(DisplayPath(archive)),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return;
    }
    running_ = true;
    fields_->setEnabled(false);
    SetSubmitEnabled(false);
    progress_->setRange(0, 0);
    progress_->show();
    status_->setText(tr("Preparing export..."));
    if (const auto problem = start_(settings_); !problem.empty()) Finish(problem);
}

void GameExportDialog::UpdateProgress(const StandaloneBuildProgress& progress)
{
    if (!running_ || !cancelButton_->isEnabled()) return;
    status_->setText(QString::fromStdString(progress.message));
    progress_->setRange(0, static_cast<int>(progress.total));
    if (progress.total) progress_->setValue(static_cast<int>(progress.completed));
}

void GameExportDialog::Complete(const ExportedGame& game)
{
    if (!running_ || result_) return;
    running_ = false;
    const bool automatic = runAfter_ && cancelButton_->isEnabled() && !game.cancelled &&
        game.zipProblem.empty() && isVisible();
    formPage_->hide();
    submit_->setDefault(false);
    result_ = new GameExportResultPanel(game, [this] { BackToSettings(); }, [this] { reject(); }, this);
    layout()->addWidget(result_);
    result_->show();
    if (automatic) result_->RunOrPrompt();
}

void GameExportDialog::BackToSettings()
{
    if (!result_) return;
    result_->hide();
    result_->deleteLater();
    result_ = nullptr;
    runAfter_ = false;
    fields_->setEnabled(true);
    cancelButton_->setEnabled(true);
    progress_->hide();
    formPage_->show();
    submit_->setDefault(true);
    Refresh();
}

void GameExportDialog::reject()
{
    if (result_ && result_->StopBeforeClosing()) return;
    if (!running_)
    {
        if (checkTimer_) checkTimer_->stop();
        submitting_ = false;
        QDialog::reject();
        return;
    }
    if (!cancelButton_->isEnabled()) return;
    cancelButton_->setEnabled(false);
    status_->setText(tr("Cancelling export..."));
    cancel_();
}

void GameExportDialog::Finish(const std::string& problem)
{
    running_ = false;
    if (problem.empty()) { accept(); return; }
    fields_->setEnabled(true);
    cancelButton_->setEnabled(true);
    progress_->hide();
    if (!inspect_) Refresh();
    else
    {
        recheck_->setEnabled(true);
        SetSubmitEnabled(true);
    }
    status_->setText(QString::fromStdString(problem));
}
} // namespace SagaEditor
