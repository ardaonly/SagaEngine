// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Panels/PackagesPanel.h"

#include "SagaEditor/Commands/CommandDispatcher.h"
#include "SagaEditor/Packages/PackageAuthoring.h"
#include "SagaEditor/Packages/PackageWorkflowController.h"
#include "SagaEditor/Packages/PackagesPanelViewModel.h"
#include "SagaEditorQt/EditorIcons.h"

#include <QtConcurrent/QtConcurrentRun>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTextEdit>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <functional>

namespace SagaEditor
{
namespace
{
/// Use short labels for bundled packages and keep unknown IDs discoverable.
struct PackageLook final
{
    QString name;
    QString description;
    EditorIcon icon = EditorIcon::Package;
};

PackageLook LookOf(const std::string& packageId)
{
    if (packageId == "com.saga.physics")
        return {QStringLiteral("Physics"),
            QStringLiteral("Move objects and interact with rigid bodies."),
            EditorIcon::PackagePhysics};
    if (packageId == "com.saga.net")
        return {QStringLiteral("Multiplayer"),
            QStringLiteral("Players, owners and messages between the server "
                           "and everyone playing."),
            EditorIcon::Client};
    if (packageId == "com.saga.gameplay.challenge")
        return {QStringLiteral("Challenges"),
            QStringLiteral("Collectibles and goals to finish a level."),
            EditorIcon::Package};
    if (packageId == "com.saga.gameplay.foundation")
        return {QStringLiteral("Game basics"),
            QStringLiteral("The blocks every game starts with."),
            EditorIcon::Package};
    // com.example.tools → "Tools".
    const auto dot = packageId.find_last_of('.');
    auto name = QString::fromStdString(
        dot == std::string::npos ? packageId : packageId.substr(dot + 1));
    if (!name.isEmpty()) name[0] = name[0].toUpper();
    return {name, QString::fromStdString(packageId), EditorIcon::Package};
}

QString OperationName(PackageModuleOperation operation)
{
    return operation == PackageModuleOperation::Enable
        ? QStringLiteral("Enable") : QStringLiteral("Disable");
}

QString Lines(const std::vector<std::string>& values)
{
    QString result;
    for (const auto& value : values)
        result += QStringLiteral("• ") + QString::fromStdString(value) + '\n';
    return result.isEmpty() ? QStringLiteral("None\n") : result;
}

class PackageReviewDialog final : public QDialog
{
public:
    PackageReviewDialog(const PackageTransactionReview& review, bool canApply,
                        bool technical, QWidget* parent) : QDialog(parent)
    {
        setObjectName(QStringLiteral("PackageReviewDialog"));
        setAccessibleName(QStringLiteral("Package transaction review"));
        setWindowTitle(QStringLiteral("Review Package Changes"));
        resize(720, 640);
        auto* layout = new QVBoxLayout(this);
        auto* title = new QLabel(
            QStringLiteral("%1 %2 / %3 (%4)")
                .arg(OperationName(review.operation),
                     QString::fromStdString(review.packageId),
                     QString::fromStdString(review.module),
                     QString::fromStdString(review.version)), this);
        title->setTextFormat(Qt::PlainText);
        title->setWordWrap(true);
        title->setAccessibleName(QStringLiteral("Package review identity"));
        layout->addWidget(title);
        auto* details = new QTextEdit(this);
        details->setAccessibleName(QStringLiteral("Package review details"));
        details->setReadOnly(true);
        if (review.blocked)
        {
            setWindowTitle(QStringLiteral("Module in use"));
            details->setPlainText(
                QStringLiteral("These references still use this module.\n"
                               "Update them before removing it. The project and lockfile "
                               "are unchanged.\n\n") + Lines(review.usageImpact));
            layout->addWidget(details, 1);
            buttons_ = new QDialogButtonBox(QDialogButtonBox::Close, this);
            connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);
            layout->addWidget(buttons_);
            return;
        }
        QString summary = QStringLiteral(
            "Only the selected module will change.\n"
            "Applying updates the project and its package lockfile.\n\n"
            "Declared capabilities\n%1\nLicense\n%2\nSource trust\n%3\n")
            .arg(Lines(review.capabilities), QString::fromStdString(review.license),
                 QString::fromStdString(review.trust));
        if (!review.localSourceHash.empty())
        {
            summary += QStringLiteral("\nProject data\nPackages/%1/package.json\n%2\n\n"
                                      "Only selected JSON modules are exported. "
                                      "The source file stays in the project.")
                .arg(QString::fromStdString(review.packageId),
                     QString::fromStdString(review.localSourceHash));
        }
        if (technical)
        {
            summary += QStringLiteral("\nIntent\n%1 → %2\n\nGraph\n%3 → %4\n\n"
                                      "Module changes\n%5\nSurfaces\n%6\nArtifacts\n%7\n"
                                      "Offline\n%8\nUsage impact\n%9\nRefresh plan\n%10")
                .arg(QString::fromStdString(review.baseIntentHash),
                     QString::fromStdString(review.candidateIntentHash),
                     QString::fromStdString(review.baseGraphHash),
                     QString::fromStdString(review.candidateGraphHash),
                     Lines(review.moduleChanges), Lines(review.surfaceChanges),
                     Lines(review.artifactChanges),
                     review.offline ? QStringLiteral("Available offline")
                                    : QStringLiteral("Not available offline"),
                     Lines(review.usageImpact), Lines(review.refreshPlan));
        }
        details->setPlainText(summary);
        layout->addWidget(details, 1);
        buttons_ = new QDialogButtonBox(
            QDialogButtonBox::Apply | QDialogButtonBox::Cancel, this);
        buttons_->button(QDialogButtonBox::Apply)->setAccessibleName(
            QStringLiteral("Apply package transaction"));
        buttons_->button(QDialogButtonBox::Apply)->setEnabled(canApply &&
            !review.blocked && !review.stale);
        connect(buttons_->button(QDialogButtonBox::Apply), &QPushButton::clicked,
            this, &QDialog::accept);
        connect(buttons_->button(QDialogButtonBox::Cancel), &QPushButton::clicked,
            this, &QDialog::reject);
        layout->addWidget(buttons_);
    }

private:
    QDialogButtonBox* buttons_ = nullptr;
};

class PackageRecoveryDialog final : public QDialog
{
public:
    PackageRecoveryDialog(const std::vector<PackageRecoveryInspection>& recovery,
                          QWidget* parent) : QDialog(parent)
    {
        setObjectName(QStringLiteral("PackageRecoveryDialog"));
        setAccessibleName(QStringLiteral("Package transaction recovery"));
        setWindowTitle(QStringLiteral("Inspect Package Recovery"));
        resize(760, 480);
        auto* layout = new QVBoxLayout(this);
        tree_ = new QTreeWidget(this);
        tree_->setAccessibleName(QStringLiteral("Package recovery journals"));
        tree_->setHeaderLabels({"Journal", "Transaction", "Phase", "Marker",
            "File", "Old hash", "New hash"});
        for (const auto& item : recovery)
        {
            if (item.files.empty())
                new QTreeWidgetItem(tree_, {QString::fromStdString(
                    item.journalPath.generic_string()),
                    QString::fromStdString(item.transactionId),
                    QString::fromStdString(item.phase),
                    item.commitMarker ? QStringLiteral("Committed")
                                      : QStringLiteral("Unmarked")});
            for (const auto& file : item.files)
                new QTreeWidgetItem(tree_, {QString::fromStdString(
                    item.journalPath.generic_string()),
                    QString::fromStdString(item.transactionId),
                    QString::fromStdString(item.phase),
                    item.commitMarker ? QStringLiteral("Committed")
                                      : QStringLiteral("Unmarked"),
                    QString::fromStdString(file.relativeTarget.generic_string()),
                    QString::fromStdString(file.oldHash),
                    QString::fromStdString(file.newHash)});
        }
        layout->addWidget(tree_, 1);
        buttons_ = new QDialogButtonBox(QDialogButtonBox::Retry |
            QDialogButtonBox::Close, this);
        buttons_->button(QDialogButtonBox::Retry)->setAccessibleName(
            QStringLiteral("Retry safe package recovery"));
        buttons_->button(QDialogButtonBox::Retry)->setEnabled(!recovery.empty());
        connect(buttons_->button(QDialogButtonBox::Retry), &QPushButton::clicked,
            this, &QDialog::accept);
        connect(buttons_->button(QDialogButtonBox::Close), &QPushButton::clicked,
            this, &QDialog::reject);
        layout->addWidget(buttons_);
    }

private:
    QTreeWidget* tree_ = nullptr;
    QDialogButtonBox* buttons_ = nullptr;
};
}

struct PackagesPanel::Impl
{
    QWidget* widget = nullptr;
    QLabel* status = nullptr;
    QComboBox* scope = nullptr;
    QLineEdit* search = nullptr;
    QListWidget* browser = nullptr;
    QLabel* heading = nullptr;
    QTextEdit* preview = nullptr;
    QPushButton* change = nullptr;
    QPushButton* rescan = nullptr;
    QLabel* localWarnings = nullptr;
    PackageWorkflowSelection browsing;
    QWidget* technical = nullptr;
    bool technicalDetails = false;
    QTreeWidget* rows = nullptr;
    QPushButton* enable = nullptr;
    QPushButton* disable = nullptr;
    QPushButton* retry = nullptr;
    QPushButton* recover = nullptr;
    QPushButton* undo = nullptr;
    QPushButton* redo = nullptr;
    PackageStateCatalog* catalog = nullptr;
    ProjectReadinessSession* readiness = nullptr;
    PackageModuleWorkflow* workflow = nullptr;
    PackageWorkflowController* controller = nullptr;
    PackageWorkflowController::ChangeSubscription subscription =
        PackageWorkflowController::InvalidChangeSubscription;
    CommandDispatcher* dispatcher = nullptr;
    PackagesPanelViewModel model;
    QFutureWatcher<PackageWorkflowResult>* watcher = nullptr;
    QPointer<PackageReviewDialog> reviewDialog;
    QPointer<PackageRecoveryDialog> recoveryDialog;

    Impl()
    {
        widget = new QWidget();
        auto* layout = new QVBoxLayout(widget);
        status = new QLabel(QStringLiteral("Package state unavailable"), widget);
        status->setAccessibleName(QStringLiteral("Package workflow status"));
        auto* filters = new QHBoxLayout();
        filters->addWidget(new QLabel(QStringLiteral("Packages"), widget));
        scope = new QComboBox(widget);
        scope->setObjectName(QStringLiteral("PackageScope"));
        scope->setAccessibleName(QStringLiteral("Package filter"));
        scope->addItems({QStringLiteral("Browse"), QStringLiteral("In project"),
            QStringLiteral("Block libraries"), QStringLiteral("Local data")});
        filters->addWidget(scope);
        search = new QLineEdit(widget);
        search->setObjectName(QStringLiteral("PackageSearch"));
        search->setAccessibleName(QStringLiteral("Search packages and blocks"));
        search->setPlaceholderText(QStringLiteral("Search packages and blocks"));
        search->setClearButtonEnabled(true);
        filters->addWidget(search, 1);
        rescan = new QPushButton(QStringLiteral("Refresh"), widget);
        rescan->setObjectName(QStringLiteral("PackageRescan"));
        rescan->setAccessibleName(QStringLiteral("Refresh packages and local data"));
        rescan->setToolTip(QStringLiteral("Scan Packages/<id>/package.json and refresh the catalog"));
        rescan->setEnabled(false);
        QObject::connect(rescan, &QPushButton::clicked, widget, [this]
        {
            Start([controller = controller] { return controller->OpenOrRefresh(); });
        });
        filters->addWidget(rescan);
        layout->addLayout(filters);
        localWarnings = new QLabel(widget);
        localWarnings->setObjectName(QStringLiteral("PackageLocalWarnings"));
        localWarnings->setTextFormat(Qt::PlainText);
        localWarnings->setWordWrap(true);
        localWarnings->hide();
        layout->addWidget(localWarnings);

        auto* split = new QSplitter(Qt::Horizontal, widget);
        split->setChildrenCollapsible(false);
        browser = new QListWidget();
        browser->setObjectName(QStringLiteral("PackageBrowser"));
        browser->setAccessibleName(QStringLiteral("Package modules"));
        browser->setIconSize(QSize(24, 24));
        browser->setUniformItemSizes(true);
        auto* details = new QWidget();
        split->addWidget(browser);
        split->addWidget(details);
        auto* right = new QVBoxLayout(details);
        right->setContentsMargins(6, 0, 0, 0);
        auto* top = new QHBoxLayout();
        heading = new QLabel(QStringLiteral("No modules available"), details);
        heading->setTextFormat(Qt::PlainText);
        heading->setWordWrap(true);
        auto font = heading->font();
        font.setBold(true);
        heading->setFont(font);
        top->addWidget(heading, 1);
        change = new QPushButton(QStringLiteral("Add to project"), details);
        change->setObjectName(QStringLiteral("PackageChangeButton"));
        change->setEnabled(false);
        top->addWidget(change);
        right->addLayout(top);
        preview = new QTextEdit(details);
        preview->setObjectName(QStringLiteral("PackagePreview"));
        preview->setAccessibleName(QStringLiteral("Module details and declared capabilities"));
        preview->setReadOnly(true);
        right->addWidget(preview, 1);
        split->setStretchFactor(0, 2);
        split->setStretchFactor(1, 3);
        layout->addWidget(split, 1);
        QObject::connect(scope, &QComboBox::currentIndexChanged, widget,
            [this] { RebuildBrowser(); });
        QObject::connect(search, &QLineEdit::textChanged, widget,
            [this] { RebuildBrowser(); });
        QObject::connect(browser, &QListWidget::currentRowChanged, widget,
            [this]
            {
                UpdatePreview();
                if (controller && BrowsedRow() && !watcher->isRunning() &&
                    controller->Snapshot().selection != browsing)
                    controller->Select(browsing);
                SyncActions();
            });
        QObject::connect(change, &QPushButton::clicked, widget,
            [this] { ReviewModule(); });
        status->setTextFormat(Qt::PlainText);
        status->setWordWrap(true);
        layout->addWidget(status);
        technical = new QWidget(widget);
        auto* technicalLayout = new QVBoxLayout(technical);
        technicalLayout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(technical, 1);
        technical->setVisible(technicalDetails);
        rows = new QTreeWidget(technical);
        rows->setAccessibleName(QStringLiteral("Packages"));
        rows->setHeaderLabels({"Package", "Version", "Module", "State",
            "Runtime", "Capabilities", "License", "Trust"});
        technicalLayout->addWidget(rows);
        auto* actions = new QHBoxLayout();
        enable = new QPushButton("Enable module…", technical);
        disable = new QPushButton("Disable module…", technical);
        retry = new QPushButton("Retry Package Refresh", technical);
        recover = new QPushButton("Recover Transaction…", technical);
        undo = new QPushButton("Package Undo…", technical);
        redo = new QPushButton("Package Redo…", technical);
        for (auto* action : {enable, disable, retry, recover, undo, redo})
            actions->addWidget(action);
        technicalLayout->addLayout(actions);
        const auto dispatch = [this](const char* id)
        { if (dispatcher) (void)dispatcher->Dispatch(id); };
        QObject::connect(enable, &QPushButton::clicked,
            [dispatch] { dispatch("saga.command.package.enable_module"); });
        QObject::connect(disable, &QPushButton::clicked,
            [dispatch] { dispatch("saga.command.package.disable_module"); });
        QObject::connect(retry, &QPushButton::clicked,
            [dispatch] { dispatch("saga.command.package.retry_refresh"); });
        QObject::connect(recover, &QPushButton::clicked,
            [dispatch] { dispatch("saga.command.package.recover_transaction"); });
        QObject::connect(undo, &QPushButton::clicked,
            [dispatch] { dispatch("saga.command.package.undo"); });
        QObject::connect(redo, &QPushButton::clicked,
            [dispatch] { dispatch("saga.command.package.redo"); });
        QObject::connect(rows, &QTreeWidget::itemSelectionChanged, widget,
            [this]
            {
                const auto selected = rows->selectedItems();
                const auto index = selected.empty() ? -1
                    : rows->indexOfTopLevelItem(selected.front());
                if (controller && index >= 0 &&
                    static_cast<std::size_t>(index) < model.Rows().size())
                {
                    const auto& row = model.Rows()[static_cast<std::size_t>(index)];
                    controller->Select({row.packageId, row.module});
                    const QSignalBlocker updating(browser);
                    for (int i = 0; i < browser->count(); ++i)
                    {
                        if (browser->item(i)->data(Qt::UserRole).toInt() != index) continue;
                        browser->setCurrentRow(i);
                        UpdatePreview();
                        break;
                    }
                }
                SyncActions();
            });
        watcher = new QFutureWatcher<PackageWorkflowResult>(widget);
        QObject::connect(watcher, &QFutureWatcher<PackageWorkflowResult>::finished,
            widget, [this]
            {
                const auto result = watcher->result();
                Refresh();
                if (result.review && controller &&
                    (result.status == PackageWorkflowStatus::Prepared ||
                     result.review->blocked))
                    ShowReview(*result.review);
            });
    }

    ~Impl()
    {
        DetachController();
        StopAndWait();
    }

    void Start(std::function<PackageWorkflowResult()> operation)
    {
        if (!controller || watcher->isRunning()) return;
        watcher->setFuture(QtConcurrent::run(std::move(operation)));
        SyncActions();
    }

    void ShowReview(const PackageTransactionReview& review)
    {
        if (reviewDialog) reviewDialog->close();
        const auto snapshot = controller->Snapshot();
        auto* dialog = new PackageReviewDialog(review, snapshot.canApply,
            technicalDetails, widget);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        reviewDialog = dialog;
        if (review.blocked)
        {
            // A rejected disable already released its lease. Closing this
            // explanation must never cancel a subsequent transaction.
            dialog->show();
            return;
        }
        QObject::connect(dialog, &QDialog::accepted, widget, [this]
        { Start([controller = controller] { return controller->Apply(); }); });
        QObject::connect(dialog, &QDialog::rejected, widget, [this]
        { Start([controller = controller] { return controller->Cancel(); }); });
        dialog->show();
    }

    void ShowRecovery()
    {
        if (!controller) return;
        const auto recovery = controller->InspectRecovery();
        if (recoveryDialog) recoveryDialog->close();
        auto* dialog = new PackageRecoveryDialog(recovery, widget);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        recoveryDialog = dialog;
        if (!recovery.empty())
        {
            const auto journal = recovery.front().journalPath;
            QObject::connect(dialog, &QDialog::accepted, widget,
                [this, journal]
                { Start([controller = controller, journal]
                    { return controller->RetryRecovery(journal); }); });
        }
        dialog->show();
    }

    void SyncActions()
    {
        const auto selected = rows->selectedItems();
        const auto index = selected.empty() ? -1
            : rows->indexOfTopLevelItem(selected.front());
        const auto snapshot = controller ? controller->Snapshot()
            : PackageWorkflowControllerSnapshot{};
        const bool idle = !watcher->isRunning() && !snapshot.active &&
            snapshot.state == PackageWorkflowControllerState::Ready;
        enable->setEnabled(idle && index >= 0 &&
            model.Rows()[static_cast<std::size_t>(index)].canEnable);
        disable->setEnabled(idle && index >= 0 &&
            model.Rows()[static_cast<std::size_t>(index)].canDisable);
        retry->setEnabled(!watcher->isRunning() && snapshot.canRetry);
        recover->setEnabled(!watcher->isRunning() &&
            snapshot.state == PackageWorkflowControllerState::RecoveryRequired);
        undo->setEnabled(!watcher->isRunning() && snapshot.canUndo);
        redo->setEnabled(!watcher->isRunning() && snapshot.canRedo);
        rows->setEnabled(idle);
        browser->setEnabled(idle);
        rescan->setEnabled(controller && idle && !model.BusyOrUnavailable());
        const auto* row = BrowsedRow();
        change->setEnabled(controller && idle && row &&
            (row->canEnable || row->canDisable));
        if (!snapshot.active && !snapshot.message.empty())
            status->setText(QString::fromStdString(snapshot.message));
        else if (snapshot.active && !snapshot.progress.empty())
            status->setText(QString::fromStdString(snapshot.progress));
        else if (snapshot.state == PackageWorkflowControllerState::AwaitingReview)
            status->setText(QStringLiteral("Review the pending change"));
        else if (model.BusyOrUnavailable())
            status->setText(QStringLiteral("Save your changes or refresh the project to edit packages."));
        else
            status->setText(QStringLiteral("Ready"));
    }

    void Refresh()
    {
        // During worker updates the catalog is being replaced. Only read
        // immutable controller snapshots until the operation completes.
        if (watcher->isRunning() || (controller && controller->Snapshot().active))
        {
            SyncActions();
            return;
        }
        // Programmatic selection must not feed back into controller->Select().
        const QSignalBlocker updating(rows);
        if (!catalog || !readiness)
        {
            localWarnings->hide();
            if (!model.Rows().empty())
            {
                model = {};
                rows->clear();
                RebuildBrowser();
            }
            SyncActions();
            return;
        }

        const auto& skipped = catalog->LocalWarnings();
        localWarnings->setVisible(!skipped.empty());
        if (!skipped.empty())
        {
            localWarnings->setText(QStringLiteral("Skipped local data (%1) · %2")
                .arg(static_cast<qulonglong>(skipped.size()))
                .arg(QString::fromStdString(skipped.front())));
            localWarnings->setToolTip(Lines(skipped).toHtmlEscaped());
        }
        if (model.Refresh(*catalog, *readiness))
        {
            RebuildRows();
            RebuildBrowser();
        }

        if (controller)
        {
            const auto selected = controller->Snapshot().selection;
            const auto& data = model.Rows();
            const auto matches = [&](const PackagesPanelRow& row)
            { return row.packageId == selected.packageId && row.module == selected.module; };
            const auto items = rows->selectedItems();
            const int index = items.isEmpty() ? -1 : rows->indexOfTopLevelItem(items.front());
            if (index < 0 || static_cast<std::size_t>(index) >= data.size() ||
                !matches(data[static_cast<std::size_t>(index)]))
            {
                if (!items.isEmpty()) rows->clearSelection();
                if (!selected.packageId.empty())
                {
                    for (std::size_t i = 0; i < data.size(); ++i)
                    {
                        if (!matches(data[i])) continue;
                        rows->topLevelItem(static_cast<int>(i))->setSelected(true);
                        break;
                    }
                }
            }
        }
        SyncActions();
    }

    void RebuildRows()
    {
        rows->clear();
        for (const auto& row : model.Rows())
        {
            auto* item = new QTreeWidgetItem({
                QString::fromStdString(row.packageId),
                QString::fromStdString(row.version),
                QString::fromStdString(row.module),
                QString::fromStdString(row.state),
                QString::fromStdString(row.runtimeReadiness),
                QString::fromStdString(row.capabilities),
                QString::fromStdString(row.license),
                QString::fromStdString(row.trust)});
            rows->addTopLevelItem(item);
        }
    }

    const PackagesPanelRow* BrowsedRow() const
    {
        const auto* item = browser->currentItem();
        if (!item) return nullptr;
        const int index = item->data(Qt::UserRole).toInt();
        if (index < 0 || static_cast<std::size_t>(index) >= model.Rows().size())
            return nullptr;
        return &model.Rows()[static_cast<std::size_t>(index)];
    }

    void RebuildBrowser()
    {
        const QSignalBlocker updating(browser);
        browser->clear();
        const auto query = search->text().trimmed();
        int restore = 0;
        for (std::size_t i = 0; i < model.Rows().size(); ++i)
        {
            const auto& row = model.Rows()[i];
            if (scope->currentIndex() == 1 && !row.enabled) continue;
            if (scope->currentIndex() == 2 && row.previewBlockApiIds.empty()) continue;
            if (scope->currentIndex() == 3 && row.trust != "ProjectLocalData") continue;
            const auto look = LookOf(row.packageId);
            const auto matches = [&](const std::string& value)
            { return QString::fromStdString(value).contains(query, Qt::CaseInsensitive); };
            if (!query.isEmpty() && !look.name.contains(query, Qt::CaseInsensitive) &&
                !matches(row.packageId) && !matches(row.module) &&
                !matches(row.capabilities) && !matches(row.origin) &&
                !std::any_of(row.previewBlockApiIds.begin(), row.previewBlockApiIds.end(), matches))
                continue;

            const auto label = look.name + (row.enabled ? QStringLiteral("   ·   In project")
                                                        : QString{}) +
                QStringLiteral("\n") + QString::fromStdString(row.module);
            auto* item = new QListWidgetItem(MakeEditorIcon(look.icon,
                EditorIconSurface::Theme, EditorIconColor::Category, 24), label, browser);
            item->setData(Qt::UserRole, static_cast<int>(i));
            item->setToolTip(QString::fromStdString(row.packageId));
            if (row.packageId == browsing.packageId && row.module == browsing.module)
                restore = browser->count() - 1;
        }
        if (browser->count() > 0) browser->setCurrentRow(restore);
        UpdatePreview();
        SyncActions();
    }

    void UpdatePreview()
    {
        const auto* row = BrowsedRow();
        if (!row)
        {
            heading->setText(model.Rows().empty() ? QStringLiteral("No modules available")
                                                  : QStringLiteral("No matching modules"));
            if (scope->currentIndex() == 3 && search->text().trimmed().isEmpty())
                preview->setPlainText(QStringLiteral(
                    "Place a JSON data library in Packages/<id>/package.json "
                    "inside the project, then click Refresh."));
            else
                preview->clear();
            change->hide();
            return;
        }
        browsing = {row->packageId, row->module};
        const auto look = LookOf(row->packageId);
        heading->setText(look.name + QStringLiteral("  ") + QString::fromStdString(row->version));
        change->show();
        const bool localData = row->trust == "ProjectLocalData";
        change->setText(localData && row->localSourceHash.empty() ? QStringLiteral("Project data")
            : row->required && row->enabled ? QStringLiteral("Required by project")
            : row->enabled ? QStringLiteral("Review removal") : QStringLiteral("Add to project"));
        QString text = look.description + QStringLiteral("\n") +
            QString::fromStdString(row->module) + QStringLiteral("\n\n");
        if (localData)
        {
            text += QStringLiteral("Local data library\n%1/package.json\nLicense: %2\n\n"
                                   "Exports JSON data only. Removing a module keeps its source file.")
                .arg(QString::fromStdString(row->origin), QString::fromStdString(row->license));
            if (row->localSourceHash.empty())
                text += QStringLiteral("\n\nUpdate the package tools and refresh to edit this library.");
            else if (technicalDetails)
                text += QStringLiteral("\n\n") + QString::fromStdString(row->localSourceHash);
            preview->setPlainText(text);
            return;
        }
        if (row->required && row->enabled)
            text += QStringLiteral("Provides the managed runtime reference.\n\n");
        text += QStringLiteral("Declared capabilities\n") +
            (row->capabilities.empty() ? QStringLiteral("None listed")
                                       : QString::fromStdString(row->capabilities));
        text += QStringLiteral("\n\nAPIs with block support\n");
        text += row->previewBlockApiIds.empty() ? QStringLiteral("No preview listed\n")
                                               : Lines(row->previewBlockApiIds);
        text += QStringLiteral("\nPackage\n%1\n%2\n%3 · %4\nRuntime: %5")
            .arg(QString::fromStdString(row->packageId), QString::fromStdString(row->origin),
                 QString::fromStdString(row->license), QString::fromStdString(row->trust),
                 QString::fromStdString(row->runtimeReadiness));
        preview->setPlainText(text);
    }

    void ReviewModule()
    {
        const auto* row = BrowsedRow();
        if (!row || !controller || watcher->isRunning() ||
            (!row->canEnable && !row->canDisable)) return;
        const auto operation = row->enabled ? PackageModuleOperation::Disable
                                            : PackageModuleOperation::Enable;
        controller->Select({row->packageId, row->module});
        Start([controller = controller, operation]
            { return controller->PrepareSelected(operation); });
    }

    void AttachController(PackageWorkflowController* next)
    {
        DetachController();
        controller = next;
        if (!controller) return;
        QPointer<QWidget> target = widget;
        subscription = controller->Subscribe([this, target](const auto&)
        {
            if (!target) return;
            QMetaObject::invokeMethod(target, [this, target]
            { if (target) Refresh(); }, Qt::QueuedConnection);
        });
    }

    void DetachController()
    {
        if (controller && subscription !=
            PackageWorkflowController::InvalidChangeSubscription)
            controller->Unsubscribe(subscription);
        subscription = PackageWorkflowController::InvalidChangeSubscription;
        controller = nullptr;
    }

    void StopAndWait()
    {
        if (!watcher || !watcher->isRunning()) return;
        if (controller) controller->RequestCancellation();
        watcher->waitForFinished();
    }
};

PackagesPanel::PackagesPanel() : impl_(std::make_unique<Impl>()) {}
PackagesPanel::~PackagesPanel() = default;
PanelId PackagesPanel::GetPanelId() const { return "saga.panel.packages"; }
std::string PackagesPanel::GetTitle() const { return "Packages"; }
QWidget* PackagesPanel::Widget() const noexcept { return impl_->widget; }
void PackagesPanel::OnInit() { Refresh(); }
void PackagesPanel::OnShutdown() { impl_->StopAndWait(); }
void PackagesPanel::SetCatalog(PackageStateCatalog* catalog) noexcept
{ impl_->catalog = catalog; }
void PackagesPanel::SetReadiness(ProjectReadinessSession* readiness) noexcept
{ impl_->readiness = readiness; }
void PackagesPanel::SetWorkflow(PackageModuleWorkflow* workflow) noexcept
{ impl_->workflow = workflow; }
void PackagesPanel::SetController(PackageWorkflowController* controller) noexcept
{ impl_->AttachController(controller); }
void PackagesPanel::SetCommandDispatcher(CommandDispatcher* dispatcher) noexcept
{ impl_->dispatcher = dispatcher; }
void PackagesPanel::OpenOrRefresh()
{ impl_->Start([controller = impl_->controller]
    { return controller->OpenOrRefresh(); }); }
void PackagesPanel::EnableSelected()
{ impl_->Start([controller = impl_->controller]
    { return controller->PrepareSelected(PackageModuleOperation::Enable); }); }
void PackagesPanel::DisableSelected()
{ impl_->Start([controller = impl_->controller]
    { return controller->PrepareSelected(PackageModuleOperation::Disable); }); }
void PackagesPanel::RetryRefresh()
{ impl_->Start([controller = impl_->controller]
    { return controller->RetryRefresh(); }); }
void PackagesPanel::InspectRecovery() { impl_->ShowRecovery(); }
void PackagesPanel::Undo()
{ impl_->Start([controller = impl_->controller]
    { return controller->PrepareUndo(); }); }
void PackagesPanel::Redo()
{ impl_->Start([controller = impl_->controller]
    { return controller->PrepareRedo(); }); }
void PackagesPanel::Refresh() { impl_->Refresh(); }
void PackagesPanel::SetTechnicalDetails(bool technicalDetails)
{
    impl_->technicalDetails = technicalDetails;
    impl_->technical->setVisible(technicalDetails);
}
}
