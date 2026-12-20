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

// ─── Qt Widget Implementation ────────────────────────────────────────────────

struct GpuTimingsScreen
{
    QWidget* widget = nullptr;
    QLabel* summaryLabel = nullptr;
    QTreeWidget* tree = nullptr;
    // The dock may delete the widget, and the timer with it, before the
    // panel goes away.
    QPointer<QTimer> timer;
    GpuTimingsPanel::Source source;
    GpuTimingsSnapshot shown;
    std::string summary;

    GpuTimingsScreen()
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

    ~GpuTimingsScreen()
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

// ─── Panel ───────────────────────────────────────────────────────────────────

class QtGpuTimingsPanel final : public GpuTimingsPanel
{
public:
    [[nodiscard]] PanelId GetPanelId() const override { return "saga.panel.gpu_timings"; }
    [[nodiscard]] std::string GetTitle() const override { return "GPU Timings"; }
    [[nodiscard]] QWidget* Widget() const noexcept override { return m_screen.widget; }

    void OnInit() override
    {
        if (m_screen.timer)
            m_screen.timer->start();
    }

    void OnShutdown() override
    {
        if (m_screen.timer)
            m_screen.timer->stop();
    }

    void SetSource(Source source) override
    {
        m_screen.source = std::move(source);
        m_screen.Refresh();
    }

    void Refresh() override { m_screen.Refresh(); }

    [[nodiscard]] const GpuTimingsSnapshot& Shown() const noexcept override { return m_screen.shown; }
    [[nodiscard]] std::string SummaryText() const override { return m_screen.summary; }

private:
    GpuTimingsScreen m_screen;
};

} // namespace

std::unique_ptr<GpuTimingsPanel> GpuTimingsPanel::Create()
{
    return std::make_unique<QtGpuTimingsPanel>();
}

} // namespace SagaEditor
