// SPDX-License-Identifier: MPL-2.0
/// @file GpuTimingsPanel.cpp
/// @brief Qt backend implementation for the editor GPU Timings panel.

#include "SagaEditor/Panels/GpuTimingsPanel.h"

#include <QHeaderView>
#include <QLabel>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWidget>

#include <utility>

namespace SagaEditor
{

namespace
{

/// The renderer averages over half a second, so asking more often only
/// repeats the same numbers.
constexpr int kRefreshMilliseconds = 500;

[[nodiscard]] QString Milliseconds(double value)
{
    return QString::number(value, 'f', 2) + QStringLiteral(" ms");
}

} // namespace

// ─── Qt Widget Implementation ────────────────────────────────────────────────

struct GpuTimingsPanel::Impl
{
    QWidget* widget = nullptr;
    QLabel* summaryLabel = nullptr;
    QTreeWidget* tree = nullptr;
    // The dock may delete the widget, and the timer with it, before the
    // panel goes away.
    QPointer<QTimer> timer;
    Source source;
    GpuTimingsSnapshot shown;
    std::string summary;

    Impl()
    {
        widget = new QWidget();
        auto* layout = new QVBoxLayout(widget);
        layout->setContentsMargins(4, 4, 4, 4);
        layout->setSpacing(4);

        summaryLabel = new QLabel(widget);
        summaryLabel->setObjectName(QStringLiteral("GpuTimingsSummary"));
        summaryLabel->setToolTip(QStringLiteral(
            "GPU time averaged over half a second. It trails the picture by a few frames."));
        layout->addWidget(summaryLabel);

        tree = new QTreeWidget(widget);
        tree->setObjectName(QStringLiteral("GpuTimingsTable"));
        tree->setColumnCount(3);
        tree->setHeaderLabels({
            QStringLiteral("Pass"),
            QStringLiteral("GPU time"),
            QStringLiteral("Share of frame"),
        });
        tree->setRootIsDecorated(false);
        tree->setUniformRowHeights(true);
        tree->setAlternatingRowColors(true);
        tree->header()->setStretchLastSection(true);
        tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        layout->addWidget(tree);

        // The timer only asks while the panel is on screen; a hidden panel
        // costs nothing.
        timer = new QTimer(widget);
        timer->setInterval(kRefreshMilliseconds);
        QObject::connect(timer, &QTimer::timeout, widget, [this]
        {
            if (widget->isVisible())
                Refresh();
        });

        Show({});
    }

    ~Impl()
    {
        if (timer)
        {
            timer->stop();
            QObject::disconnect(timer, nullptr, widget, nullptr);
        }
    }

    void Refresh()
    {
        Show(source ? source() : GpuTimingsSnapshot{});
    }

    void Show(GpuTimingsSnapshot next)
    {
        shown = std::move(next);
        tree->clear();
        if (!source)
            summary = "Open a scene in the viewport to measure GPU time.";
        else if (!shown.supported)
            summary = "This GPU cannot time its own work, so there are no timings.";
        else if (shown.sampledFrames == 0)
            summary = "Waiting for the first measured frame.";
        else
            summary = "Frame " + Milliseconds(shown.frameMilliseconds).toStdString() +
                      " over " + std::to_string(shown.sampledFrames) +
                      (shown.sampledFrames == 1 ? " frame" : " frames");
        summaryLabel->setText(QString::fromStdString(summary));

        if (!shown.supported || shown.sampledFrames == 0)
            return;
        for (const GpuPassTime& pass : shown.passes)
        {
            auto* item = new QTreeWidgetItem(tree);
            item->setText(0, QString::fromStdString(pass.name));
            item->setText(1, Milliseconds(pass.milliseconds));
            item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
            if (shown.frameMilliseconds > 0.0)
            {
                const double share = pass.milliseconds * 100.0 / shown.frameMilliseconds;
                item->setText(2, QString::number(share, 'f', 0) + QStringLiteral("%"));
                item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
            }
        }
    }
};

// ─── GpuTimingsPanel ─────────────────────────────────────────────────────────

GpuTimingsPanel::GpuTimingsPanel()
    : m_impl(std::make_unique<Impl>())
{
}

GpuTimingsPanel::~GpuTimingsPanel() = default;

PanelId GpuTimingsPanel::GetPanelId() const { return "saga.panel.gpu_timings"; }
std::string GpuTimingsPanel::GetTitle() const { return "GPU Timings"; }
QWidget* GpuTimingsPanel::Widget() const noexcept { return m_impl->widget; }

void GpuTimingsPanel::OnInit()
{
    if (m_impl->timer)
        m_impl->timer->start();
}

void GpuTimingsPanel::OnShutdown()
{
    if (m_impl->timer)
        m_impl->timer->stop();
}

void GpuTimingsPanel::SetSource(Source source)
{
    m_impl->source = std::move(source);
    m_impl->Refresh();
}

void GpuTimingsPanel::Refresh() { m_impl->Refresh(); }

const GpuTimingsSnapshot& GpuTimingsPanel::Shown() const noexcept
{
    return m_impl->shown;
}

std::string GpuTimingsPanel::SummaryText() const { return m_impl->summary; }

} // namespace SagaEditor
