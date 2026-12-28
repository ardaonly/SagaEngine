// SPDX-License-Identifier: MPL-2.0

#include "GameExportDialog.h"
#include "SagaEditor/Standalone/StandaloneBuildCoordinator.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QStyle>
#include <QTreeWidget>
#include <QVariant>
#include <QVBoxLayout>

namespace SagaEditor
{
namespace
{
QString DisplayPath(const std::filesystem::path& path)
{
    return QDir::toNativeSeparators(QString::fromStdString(SagaEngine::Core::PathToUtf8(path)));
}
}

GameExportDialog::GameExportDialog(GameExportSettings settings, IUIMainWindow::ExportCallback start,
                                   std::function<void()> cancel, QWidget* parent)
    : QDialog(parent), settings_(std::move(settings)), start_(std::move(start)), cancel_(std::move(cancel))
{
    setObjectName("SagaGameExportDialog");
    setWindowTitle(tr("Export Game"));
    setSizeGripEnabled(true);
    resize(730, 410);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(14);
    auto* heading = new QLabel(tr("Export Game"));
    heading->setProperty("role", "pageTitle");
    layout->addWidget(heading);

    auto* row = new QHBoxLayout;
    row->setSpacing(22);
    layout->addLayout(row, 1);
    fields_ = new QWidget;
    auto* form = new QVBoxLayout(fields_);
    form->setContentsMargins(0, 0, 0, 0);
    form->setSpacing(7);
    row->addWidget(fields_, 6);
    const auto field = [form](const QString& label, const char* objectName, const QString& text)
    {
        auto* caption = new QLabel(label);
        auto* input = new QLineEdit(text);
        input->setObjectName(objectName);
        input->setClearButtonEnabled(true);
        caption->setBuddy(input);
        form->addWidget(caption);
        return input;
    };
    name_ = field(tr("Game name"), "exportGameName", QString::fromStdString(settings_.options.gameName));
    name_->setToolTip(tr("Names the exported folder and ZIP. Your project keeps its original name."));
    form->addWidget(name_);
    launcher_ = field(tr("Launch file name"), "exportLauncher",
                      QString::fromStdString(settings_.options.launcherName));
    launcher_->setPlaceholderText(DisplayPath(StandaloneLauncherFileName().stem()));
    auto* launchRow = new QHBoxLayout;
    launchRow->addWidget(launcher_);
    const auto extension = DisplayPath(StandaloneLauncherFileName().extension());
    if (!extension.isEmpty()) launchRow->addWidget(new QLabel(extension));
    form->addLayout(launchRow);
    location_ = field(tr("Export to"), "exportRoot", DisplayPath(settings_.exportsRoot));
    auto* browse = new QPushButton(tr("Browse..."));
    browse->setAutoDefault(false);
    auto* locationRow = new QHBoxLayout;
    locationRow->addWidget(location_);
    locationRow->addWidget(browse);
    form->addLayout(locationRow);
    form->addSpacing(4);
    zip_ = new QCheckBox(tr("Also create a ZIP to share"));
    zip_->setObjectName("exportZip");
    zip_->setChecked(settings_.options.createZip);
    form->addWidget(zip_);
    form->addStretch();

    auto* preview = new QVBoxLayout;
    row->addLayout(preview, 5);
    auto* previewTitle = new QLabel(tr("Output preview"));
    previewTitle->setProperty("role", "sectionTitle");
    preview->addWidget(previewTitle);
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
    const auto item = [&](const QString& label, const QIcon& icon)
    {
        auto* child = new QTreeWidgetItem(folder_, QStringList{label});
        child->setIcon(0, icon);
    };
    item(DisplayPath(StandaloneJoinFileName()), fileIcon);
    for (const auto* directory : {"bin", "Project", "Server"})
        item(QString::fromLatin1(directory), folderIcon);
    for (const auto* file : {"StandaloneManifest.saga.json", "StandalonePublication.saga.json",
                              "StandaloneRun.saga.json"})
        item(QString::fromLatin1(file), fileIcon);
    folder_->setExpanded(true);
    archive_ = new QTreeWidgetItem(tree);
    archive_->setIcon(0, fileIcon);
    auto* runtimeHint = new QLabel(tr("Managed builds also include the runtime folder."));
    runtimeHint->setProperty("role", "muted");
    runtimeHint->setWordWrap(true);
    preview->addWidget(runtimeHint);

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
    cancelButton_ = buttons->addButton(QDialogButtonBox::Cancel);
    cancelButton_->setObjectName("exportCancel");
    layout->addWidget(buttons);
    connect(browse, &QPushButton::clicked, this, [this]
    {
        const auto chosen = QFileDialog::getExistingDirectory(this, tr("Choose export folder"),
                                                               location_->text());
        if (!chosen.isEmpty()) location_->setText(QDir::toNativeSeparators(chosen));
    });
    for (auto* edit : {name_, launcher_, location_})
        connect(edit, &QLineEdit::textChanged, this, &GameExportDialog::Refresh);
    connect(zip_, &QCheckBox::toggled, this, &GameExportDialog::Refresh);
    connect(submit_, &QPushButton::clicked, this, &GameExportDialog::Submit);
    connect(cancelButton_, &QPushButton::clicked, this, &GameExportDialog::reject);
    Refresh();
}

void GameExportDialog::Refresh()
{
    if (running_) return;
    settings_.options.gameName = name_->text().trimmed().toStdString();
    settings_.options.launcherName = launcher_->text().trimmed().toStdString();
    settings_.options.createZip = zip_->isChecked();
    settings_.exportsRoot = SagaEngine::Core::PathFromUtf8(
        QDir::fromNativeSeparators(location_->text().trimmed()).toStdString());
    const auto error = CheckGameExportSettings(settings_);
    const auto folder = name_->text().trimmed();
    folder_->setText(0, folder);
    play_->setText(0, DisplayPath(GameLauncherFile(settings_.options.launcherName)));
    archive_->setHidden(!settings_.options.createZip);
    archive_->setText(0, folder + ".zip");
    for (auto* item : {folder_, play_, archive_}) item->setToolTip(0, item->text(0));
    submit_->setEnabled(error.empty());
    status_->setText(error.empty() ? tr("Export saves your project and these settings.")
                                   : QString::fromStdString(error));
}

void GameExportDialog::Submit()
{
    if (running_ || !submit_->isEnabled()) return;
    if (settings_.options.createZip)
    {
        const auto archive = GameExportDirectory(settings_.exportsRoot,
            settings_.options.gameName).concat(".zip");
        std::error_code error;
        if (std::filesystem::exists(archive, error) &&
            QMessageBox::question(this, tr("Replace ZIP?"),
                tr("Replace the existing archive?\n%1").arg(DisplayPath(archive)),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return;
    }
    running_ = true;
    fields_->setEnabled(false);
    submit_->setEnabled(false);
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

void GameExportDialog::reject()
{
    if (!running_) { QDialog::reject(); return; }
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
    Refresh();
    status_->setText(QString::fromStdString(problem));
}
} // namespace SagaEditor
