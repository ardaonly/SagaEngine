// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditorQt/EditorStyle.h"

#include <QFrame>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QProgressBar>
#include <QResizeEvent>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace SagaEditor
{
/// A single import owns this row until placement, cancellation or failure.
/// All widget access stays on the GUI thread, including the progress signals.
class ModelImportStrip final : public QFrame
{
public:
    explicit ModelImportStrip(QWidget* parent) : QFrame(parent)
    {
        setObjectName(QStringLiteral("SagaModelImportStrip"));
        setAttribute(Qt::WA_StyledBackground, true);
        SetStyleRole(this, "sceneBehaviorLine");
        auto* column = new QVBoxLayout(this);
        column->setContentsMargins(12, 4, 12, 7);
        column->setSpacing(3);
        auto* row = new QHBoxLayout;
        row->setSpacing(10);
        column->addLayout(row);
        name->setObjectName(QStringLiteral("SagaModelImportName"));
        stage->setObjectName(QStringLiteral("SagaModelImportStage"));
        for (auto* label : {name, stage})
        {
            label->setTextFormat(Qt::PlainText);
            label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        }
        SetStyleRole(name, "muted");
        name->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        row->addWidget(stage, 1);
        row->addWidget(name, 1);
        action->setObjectName(QStringLiteral("SagaModelImportAction"));
        action->setAutoRaise(true);
        row->addWidget(action);
        bar->setObjectName(QStringLiteral("SagaModelImportProgress"));
        bar->setAccessibleName(tr("3D model import"));
        bar->setTextVisible(false);
        bar->setFixedHeight(5);
        bar->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        column->addWidget(bar);
        dismiss.setSingleShot(true);
        connect(&dismiss, &QTimer::timeout, this, &QWidget::hide);
        connect(action, &QToolButton::clicked, this, [this]
        {
            if (!reader) { hide(); return; }
            // Even a completed future can still be waiting for its GUI callback.
            cancelled = true;
            reader->cancel();
            action->setEnabled(false);
            Busy(tr("Cancelling…"));
        });
        hide();
    }

    void Start(QFutureWatcherBase* job, const QString& file, bool scanning)
    {
        dismiss.stop();
        reader = job;
        cancelled = false;
        fileName = file;
        name->setText(file);
        name->setToolTip(file.toHtmlEscaped());
        stage->setWordWrap(false);
        stage->setMaximumHeight(QWIDGETSIZE_MAX);
        action->setText(tr("Cancel"));
        action->setEnabled(true);
        action->show();
        bar->show();
        Busy(scanning ? tr("Reading archive…") : tr("Reading geometry…"));
        connect(job, &QFutureWatcherBase::progressRangeChanged, this, [this, job](int, int total)
        {
            if (reader == job && !cancelled && total > 0)
            {
                bar->setRange(0, total);
                Surfaces(0);
            }
        });
        connect(job, &QFutureWatcherBase::progressValueChanged, this, [this, job](int done)
        {
            if (reader == job && !cancelled && bar->maximum() > 0) Surfaces(done);
        });
        FitName();
        show();
    }

    bool EndRead()
    {
        reader.clear();
        action->hide();
        if (!cancelled) return true;
        Finish(tr("Import cancelled"), false);
        return false;
    }

    void Busy(const QString& message)
    {
        bar->setRange(0, 0);
        Message(message);
    }

    void Finish(const QString& message, bool success, bool keep = false)
    {
        dismiss.stop();
        bar->setRange(0, 1);
        bar->setValue(success ? 1 : 0);
        bar->setVisible(success);
        stage->setWordWrap(keep);
        if (keep) stage->setMaximumHeight(3 * stage->fontMetrics().lineSpacing() + 4);
        Message(message);
        action->setText(tr("Close"));
        action->setEnabled(true);
        action->show();
        FitName();
        show();
        if (!keep) dismiss.start(3500);
    }

    /// A step that is done at once, such as a dropped sound: its file and what came of it.
    void Done(const QString& file, const QString& message, bool success)
    {
        reader.clear();
        cancelled = false;
        fileName = file;
        name->setText(file);
        name->setToolTip(file.toHtmlEscaped());
        Finish(message, success, true);
    }

    void Reset()
    {
        dismiss.stop();
        if (reader)
        {
            cancelled = true;
            reader->cancel();
            reader.clear();
        }
        hide();
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QFrame::resizeEvent(event);
        FitName();
    }

private:
    void FitName()
    {
        // Reserve the counter and action before allocating space to long names.
        const int available = width() - action->sizeHint().width() - 44;
        const int space = std::min(available / 2, available - 172);
        const bool showName = space >= 58 && !stage->wordWrap();
        name->setVisible(showName);
        if (!showName) return;
        name->setText(name->fontMetrics().elidedText(fileName, Qt::ElideMiddle, space));
        name->setMaximumWidth(space);
    }

    void Message(const QString& text)
    {
        stage->setText(text);
        stage->setToolTip(text.toHtmlEscaped());
        bar->setAccessibleDescription(text);
    }

    void Surfaces(int done)
    {
        bar->setValue(done);
        Message(tr("%1 / %2 surfaces ready").arg(done).arg(bar->maximum()));
    }

    QString fileName;
    QLabel* name = new QLabel(this);
    QLabel* stage = new QLabel(this);
    QProgressBar* bar = new QProgressBar(this);
    QToolButton* action = new QToolButton(this);
    QTimer dismiss;
    QPointer<QFutureWatcherBase> reader;
    bool cancelled = false;
};
} // namespace SagaEditor
