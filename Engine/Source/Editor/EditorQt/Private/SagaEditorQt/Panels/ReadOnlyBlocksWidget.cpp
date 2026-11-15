// SPDX-License-Identifier: MPL-2.0

#include "SagaEditorQt/Panels/ReadOnlyBlocksWidget.h"

#include "SagaEditor/VisualBlocks/ControlledBlockEditController.h"

#include <QtConcurrent/QtConcurrentRun>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <limits>

namespace SagaEditor
{
namespace
{
constexpr const char* kEditorPrefix = "ControlledFieldEditor:";
constexpr const char* kPreviewPrefix = "ControlledFieldPreview:";

QWidget* CreateFieldEditor(const VisualBlocks::EditableProjectionField& field,
                           QWidget* parent)
{
    if (field.valueType == "Boolean") return new QCheckBox(parent);
    if (field.valueType == "Int32")
    {
        auto* editor = new QSpinBox(parent);
        editor->setRange(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
        return editor;
    }
    if (field.valueType == "Single" || field.valueType == "Double")
    {
        auto* editor = new QDoubleSpinBox(parent);
        editor->setRange(-1.0e12, 1.0e12);
        editor->setDecimals(6);
        return editor;
    }
    if (field.valueType == "String") return new QLineEdit(parent);
    return nullptr;
}

void PresentFieldValue(QWidget* editor, const VisualBlocks::EditableProjectionField& field)
{
    const QSignalBlocker blocker(editor);
    const auto value = QString::fromStdString(field.editValue);
    if (auto* boolean = qobject_cast<QCheckBox*>(editor))
        boolean->setChecked(value == QStringLiteral("true"));
    else if (auto* integer = qobject_cast<QSpinBox*>(editor))
        integer->setValue(value.toInt());
    else if (auto* real = qobject_cast<QDoubleSpinBox*>(editor))
        real->setValue(value.toDouble());
    else if (auto* text = qobject_cast<QLineEdit*>(editor))
        text->setText(value);
}

std::string RequestedFieldValue(const QWidget* editor)
{
    if (const auto* boolean = qobject_cast<const QCheckBox*>(editor))
        return boolean->isChecked() ? "true" : "false";
    if (const auto* integer = qobject_cast<const QSpinBox*>(editor))
        return std::to_string(integer->value());
    if (const auto* real = qobject_cast<const QDoubleSpinBox*>(editor))
        return QString::number(real->value(), 'g', 15).toStdString();
    if (const auto* text = qobject_cast<const QLineEdit*>(editor))
        return text->text().toStdString();
    return {};
}
}

ReadOnlyBlocksWidget::ReadOnlyBlocksWidget(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    status_ = new QLabel(QStringLiteral("Save and analyze to view blocks"), this);
    status_->setAccessibleName(QStringLiteral("Blocks projection status"));
    tree_ = new QTreeWidget(this);
    tree_->setAccessibleName(QStringLiteral("Controlled script blocks"));
    tree_->setHeaderLabels({QStringLiteral("Projection"), QStringLiteral("Package origin")});
    tree_->header()->setStretchLastSection(false);
    tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    fields_ = new QWidget(this);
    fields_->setObjectName(QStringLiteral("ControlledFields"));
    fields_->setAccessibleName(QStringLiteral("Controlled constant fields"));
    fieldForm_ = new QFormLayout(fields_);
    noFields_ = new QLabel(QStringLiteral(
        "No controlled constants in this source. Blocks can edit bool, int, float, "
        "double, and string constants that have one literal value."), this);
    noFields_->setObjectName(QStringLiteral("ControlledFieldsEmpty"));
    noFields_->setWordWrap(true);
    layout->addWidget(status_);
    layout->addWidget(fields_);
    layout->addWidget(noFields_);
    layout->addWidget(tree_, 1);
    RefreshControlledState();
    connect(tree_, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item)
    {
        const auto index = item->data(0, Qt::UserRole).toInt();
        if (index >= 0 && static_cast<std::size_t>(index) < spans_.size() && sourceActivated_)
            sourceActivated_(spans_[static_cast<std::size_t>(index)]);
    });
}

ReadOnlyBlocksWidget::~ReadOnlyBlocksWidget()
{
    if (planWatcher_ && planWatcher_->isRunning()) planWatcher_->waitForFinished();
}

void ReadOnlyBlocksWidget::SetStatus(const QString& status)
{ status_->setText(status); }

void ReadOnlyBlocksWidget::SetSourceActivated(
    std::function<void(const VisualBlocks::ProjectionSourceSpan&)> callback)
{ sourceActivated_ = std::move(callback); }

void ReadOnlyBlocksWidget::SetControlledEditing(
    ControlledBlockEditController* controller, CSharpSourceDocument* document)
{
    if (planWatcher_ && planWatcher_->isRunning()) planWatcher_->waitForFinished();
    controlledController_ = controller;
    if (document && rowsDocument_ != document)
    {
        // Rows belong to one document; never show another source's constants.
        // A transient detach (document == nullptr) keeps them, disabled, so a
        // re-attach of the same document does not rebuild the form.
        while (fieldForm_->rowCount() > 0) fieldForm_->removeRow(0);
        rows_.clear();
        rowsDocument_ = document;
    }
    controlledDocument_ = document;
    RebuildControlledFields();
}

std::vector<VisualBlocks::EditableProjectionField>
ReadOnlyBlocksWidget::DocumentFields() const
{
    std::vector<VisualBlocks::EditableProjectionField> fields;
    if (!projection_ || !controlledDocument_) return fields;
    // A project-wide projection carries every source; only constants declared
    // in the open document can be planned against it.
    const auto document =
        controlledDocument_->Snapshot().canonicalSourcePath.generic_string();
    for (const auto& field : projection_->EditableFields())
    {
        const auto& path = field.source.sourcePath;
        if (path.empty() || !document.ends_with(path)) continue;
        if (document.size() > path.size() &&
            document[document.size() - path.size() - 1] != '/') continue;
        fields.push_back(field);
    }
    return fields;
}

void ReadOnlyBlocksWidget::RebuildControlledFields()
{
    if (!projection_ || !controlledDocument_)
    {
        // Between projections (dirty, analyzing) and during a transient
        // document detach the rows stay, disabled.
        RefreshControlledState();
        return;
    }
    const auto fields = DocumentFields();
    const bool sameRows = fields.size() == rows_.size() &&
        std::equal(fields.begin(), fields.end(), rows_.begin(),
            [](const auto& field, const FieldRow& row)
            { return field.fieldId == row.fieldId && field.valueType == row.valueType; });
    if (!sameRows)
    {
        while (fieldForm_->rowCount() > 0) fieldForm_->removeRow(0);
        rows_.clear();
        for (const auto& field : fields)
        {
            auto* row = new QWidget(fields_);
            auto* rowLayout = new QHBoxLayout(row);
            rowLayout->setContentsMargins(0, 0, 0, 0);
            auto* editor = CreateFieldEditor(field, row);
            if (!editor) { delete row; continue; }
            const auto fieldId = QString::fromStdString(field.fieldId);
            editor->setObjectName(QString::fromLatin1(kEditorPrefix) + fieldId);
            editor->setAccessibleName(QString::fromStdString(
                field.containingSymbol + "." + field.name));
            auto* preview = new QPushButton(QStringLiteral("Preview change"), row);
            preview->setObjectName(QString::fromLatin1(kPreviewPrefix) + fieldId);
            rowLayout->addWidget(editor, 1);
            rowLayout->addWidget(preview);
            auto* label = new QLabel(QString::fromStdString(field.name), fields_);
            label->setToolTip(QString::fromStdString(
                field.containingSymbol + " — " + field.valueType + " constant"));
            fieldForm_->addRow(label, row);
            rows_.push_back({field.fieldId, field.valueType, editor, preview});
            connect(preview, &QPushButton::clicked, this,
                [this, id = field.fieldId, editor]
                { PreviewControlledField(id, RequestedFieldValue(editor)); });
        }
    }
    for (const auto& field : fields)
    {
        const auto row = std::find_if(rows_.begin(), rows_.end(),
            [&field](const FieldRow& candidate) { return candidate.fieldId == field.fieldId; });
        if (row != rows_.end()) PresentFieldValue(row->editor, field);
    }
    RefreshControlledState();
}

void ReadOnlyBlocksWidget::RefreshControlledState()
{
    const bool planning = planWatcher_ && planWatcher_->isRunning();
    const bool editable = controlledController_ && controlledDocument_ && projection_ &&
        !planning;
    for (const auto& row : rows_)
    {
        row.editor->setEnabled(editable);
        row.preview->setEnabled(editable);
    }
    fields_->setVisible(!rows_.empty());
    noFields_->setVisible(rows_.empty() && projection_ != nullptr);
}

void ReadOnlyBlocksWidget::PreviewControlledField(
    const std::string& fieldId, const std::string& value)
{
    if (!controlledController_ || !controlledDocument_ ||
        (planWatcher_ && planWatcher_->isRunning())) return;
    SetStatus(QStringLiteral("Planning controlled source edit..."));
    auto* controller = controlledController_;
    auto* document = controlledDocument_;
    planWatcher_ = new QFutureWatcher<ControlledBlockEditPlan>(this);
    connect(planWatcher_, &QFutureWatcher<ControlledBlockEditPlan>::finished,
        this, [this, controller, document]
    {
        const auto plan = planWatcher_->result();
        planWatcher_->deleteLater();
        planWatcher_ = nullptr;
        if (controller != controlledController_ || document != controlledDocument_)
        {
            RefreshControlledState();
            return;
        }
        auto* review = new QDialog(this);
        review->setAttribute(Qt::WA_DeleteOnClose);
        review->setObjectName(QStringLiteral("ControlledEditReviewDialog"));
        review->setWindowTitle(QStringLiteral("Review controlled C# change"));
        auto* layout = new QVBoxLayout(review);
        auto* diff = new QPlainTextEdit(review);
        diff->setAccessibleName(QStringLiteral("Controlled C# diff"));
        diff->setReadOnly(true);
        QString preview = QString::fromStdString(plan.minimalDiff);
        for (const auto& diagnostic : plan.diagnostics)
            preview += QStringLiteral("\n") + QString::fromStdString(diagnostic);
        diff->setPlainText(preview);
        layout->addWidget(diff);
        auto* buttons = new QDialogButtonBox(
            QDialogButtonBox::Apply | QDialogButtonBox::Cancel, review);
        buttons->button(QDialogButtonBox::Apply)->setEnabled(plan.accepted);
        connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked,
            review, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, review, &QDialog::reject);
        layout->addWidget(buttons);
        connect(review, &QDialog::accepted, this,
            [this, controller, document, plan]
        {
            const bool applied = controller->Apply(*document, plan);
            SetStatus(applied ? QStringLiteral("Controlled source edit applied") :
                QString::fromStdString(controller->Diagnostic()));
            RefreshControlledState();
        });
        connect(review, &QDialog::rejected, this, [this, controller]
        {
            controller->Cancel();
            // A refused or cancelled plan leaves source untouched; show it again.
            RebuildControlledFields();
        });
        review->open();
        RefreshControlledState();
    });
    planWatcher_->setFuture(QtConcurrent::run(
        [controller, document, fieldId, value]
        { return controller->Plan(*document, fieldId, value); }));
    RefreshControlledState();
}

void ReadOnlyBlocksWidget::Present(
    std::shared_ptr<const VisualBlocks::ReadOnlyScriptProjection> projection)
{
    projection_ = std::move(projection);
    spans_.clear();
    tree_->clear();
    if (!projection_)
    {
        RebuildControlledFields();
        SetStatus(QStringLiteral("No current projection"));
        return;
    }
    for (const auto& card : projection_->Roots()) AddCard(card, nullptr);
    for (const auto& card : projection_->OpaqueRegions()) AddCard(card, nullptr);
    tree_->expandAll();
    RebuildControlledFields();
    SetStatus(QStringLiteral("Current controlled projection - revision %1 - %2")
        .arg(QString::fromStdString(projection_->SourceRevision()),
            QString::fromStdString(projection_->PackageGenerationId())));
}

void ReadOnlyBlocksWidget::PresentSnapshot(const ScriptProjectionSnapshot& snapshot)
{
    if (snapshot.state == ScriptProjectionState::Current && snapshot.projection)
    {
        Present(snapshot.projection);
        return;
    }

    Present(nullptr);
    switch (snapshot.state)
    {
    case ScriptProjectionState::NoDocument:
        SetStatus(QStringLiteral("No document"));
        break;
    case ScriptProjectionState::DirtyNeedsSave:
        SetStatus(QStringLiteral("Save changes before analysis"));
        break;
    case ScriptProjectionState::Analyzing:
        SetStatus(QStringLiteral("Analyzing..."));
        break;
    case ScriptProjectionState::Stale:
        SetStatus(QStringLiteral("Stale projection rejected"));
        break;
    case ScriptProjectionState::Failed:
        SetStatus(snapshot.diagnostic.empty()
            ? QStringLiteral("Projection failed")
            : QStringLiteral("Projection failed: %1")
                .arg(QString::fromStdString(snapshot.diagnostic)));
        break;
    case ScriptProjectionState::Cancelled:
        SetStatus(QStringLiteral("Analysis cancelled"));
        break;
    case ScriptProjectionState::ProjectClosed:
        SetStatus(QStringLiteral("Project closed"));
        break;
    case ScriptProjectionState::PackageGenerationChanged:
        SetStatus(QStringLiteral("Package generation changed"));
        break;
    case ScriptProjectionState::Current:
        SetStatus(QStringLiteral("Current projection unavailable"));
        break;
    }
}

void ReadOnlyBlocksWidget::AddCard(const VisualBlocks::ProjectionCard& card, void* parentItem)
{
    auto* item = parentItem
        ? new QTreeWidgetItem(static_cast<QTreeWidgetItem*>(parentItem))
        : new QTreeWidgetItem(tree_);
    item->setText(0, QString::fromStdString(card.DisplayName()));
    item->setText(1, QString::fromStdString(card.PackageOrigin()));
    item->setFlags(item->flags() & ~Qt::ItemIsEditable);
    const auto index = static_cast<int>(spans_.size());
    spans_.push_back(card.Source());
    item->setData(0, Qt::UserRole, index);
    for (const auto& child : card.Children()) AddCard(child, item);
}
}
