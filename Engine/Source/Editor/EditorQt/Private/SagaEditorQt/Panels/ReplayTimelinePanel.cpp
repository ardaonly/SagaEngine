// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Panels/ReplayTimelinePanel.h"
#include "SagaEngine/Replay/ReplayPreview.h"

#include <QAbstractTableModel>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace SagaEditor
{
namespace
{
using namespace SagaEngine::Replay;

QString EventName(NetEventKind kind)
{
    switch (kind)
    {
    case NetEventKind::Joined: return QStringLiteral("Joined");
    case NetEventKind::Left: return QStringLiteral("Left");
    case NetEventKind::OwnerChanged: return QStringLiteral("Owner changed");
    case NetEventKind::Received: return QStringLiteral("Received");
    case NetEventKind::Sent: return QStringLiteral("Sent");
    case NetEventKind::Disconnected: return QStringLiteral("Disconnected");
    }
    return {};
}

// The table may represent hundreds of thousands of messages. Read only visible cells.
class TimelineRows final : public QAbstractTableModel
{
public:
    explicit TimelineRows(ReplayPreview& preview) : preview_(preview) {}

    void Reset(bool events)
    {
        beginResetModel();
        events_ = events;
        endResetModel();
    }

    bool Seek(int row)
    {
        if (row < 0 || row >= rowCount()) return false;
        const auto index = static_cast<std::size_t>(row);
        if (events_) return preview_.SeekEvent(index);
        return preview_.Player().SeekCheckpoint(index) == PlaybackResult::Ok;
    }

    int rowCount(const QModelIndex& parent = {}) const override
    {
        if (parent.isValid()) return 0;
        return static_cast<int>(events_ ? preview_.Events().size() : preview_.Player().Recording().FrameCount());
    }
    int columnCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : 4; }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (role != Qt::DisplayRole || orientation != Qt::Horizontal || section < 0 || section >= 4) return {};
        static const char* const titles[] = {"Tick", "Time", "Entry", "Details"};
        return QString::fromLatin1(titles[section]);
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || role != Qt::DisplayRole || index.row() >= rowCount()) return {};
        const auto row = static_cast<std::size_t>(index.row());
        const auto& tape = preview_.Player().Recording();
        const auto* event = events_ ? &preview_.Events()[row] : nullptr;
        const auto tick = event ? event->tick : *tape.TickAt(row);
        switch (index.column())
        {
        case 0: return tick;
        case 1: return QStringLiteral("%1 s").arg(double(tick - *tape.TickAt(0)) / tape.Rate(), 0, 'f', 3);
        case 2: return event ? EventName(event->kind) : QStringLiteral("Snapshot %1").arg(row + 1);
        case 3:
            if (event)
            {
                QString info = event->peer ? QStringLiteral("Player %1").arg(event->peer) : QStringLiteral("Server");
                if (event->kind == NetEventKind::OwnerChanged)
                    info += QStringLiteral("   /   Entity %1").arg(event->entity);
                if (event->kind == NetEventKind::Received || event->kind == NetEventKind::Sent)
                    info += QStringLiteral("   /   Channel %1   /   %2 B   /   %3")
                        .arg(event->channel).arg(event->bytes)
                        .arg(event->reliable ? QStringLiteral("Reliable") : QStringLiteral("Unreliable"));
                return info;
            }
            if (const auto* net = preview_.Network())
            {
                const auto* frame = net->At(tick);
                return QStringLiteral("%1 players   /   %2 owners   /   %3 shared values")
                    .arg(frame->players.size()).arg(frame->owners.size()).arg(frame->state.size());
            }
            return QStringLiteral("World");
        }
        return {};
    }

private:
    ReplayPreview& preview_;
    bool events_ = false;
};

// Absolute uint32 ticks include values above the signed QSlider range.
class TickRuler final : public QWidget
{
public:
    explicit TickRuler(QWidget* parent) : QWidget(parent)
    {
        setObjectName(QStringLiteral("ReplayRuler"));
        setAccessibleName(QStringLiteral("Replay timeline"));
        setToolTip(QStringLiteral("Drag to seek. Arrows step one tick. Home and End jump to the bounds."));
        setFocusPolicy(Qt::StrongFocus);
        setMinimumHeight(42);
        setCursor(Qt::PointingHandCursor);
    }

    void Bind(ReplayPreview& preview)
    {
        const auto& tape = preview.Player().Recording();
        first_ = *tape.TickAt(0);
        last_ = *tape.TickAt(tape.FrameCount() - 1);
        snapshots_.clear();
        events_.clear();
        for (std::size_t i = 0; i < tape.FrameCount(); ++i) Mark(snapshots_, *tape.TickAt(i));
        for (const auto& event : preview.Events()) Mark(events_, event.tick);
    }

    void SetTick(std::uint32_t tick) { tick_ = tick; update(); }
    std::function<void(std::uint32_t)> seek;

private:
    std::uint32_t first_ = 0, last_ = 0, tick_ = 0;
    std::vector<double> snapshots_, events_;
    static constexpr int margin = 8;
    int Span() const { return std::max(1, width() - margin * 2); }
    double Position(std::uint32_t tick) const
    {
        return double(tick - first_) / std::max(1u, last_ - first_);
    }

    void Mark(std::vector<double>& lane, std::uint32_t tick)
    {
        const double u = Position(tick);
        if (lane.empty() || u - lane.back() >= 1. / 4096) lane.push_back(u);
    }

    void Scrub(double x)
    {
        const auto u = std::clamp((x - margin) / Span(), 0., 1.);
        seek(first_ + static_cast<std::uint32_t>(std::llround(u * (last_ - first_))));
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton) Scrub(e->position().x());
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (e->buttons() & Qt::LeftButton) Scrub(e->position().x());
    }
    void keyPressEvent(QKeyEvent* e) override
    {
        switch (e->key())
        {
        case Qt::Key_Home: seek(first_); break;
        case Qt::Key_End: seek(last_); break;
        case Qt::Key_Left: if (tick_ > first_) seek(tick_ - 1); break;
        case Qt::Key_Right: if (tick_ < last_) seek(tick_ + 1); break;
        default: QWidget::keyPressEvent(e);
        }
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter paint(this);
        paint.fillRect(rect(), palette().base());
        if (snapshots_.empty()) return;
        const int mid = height() / 2;
        const int cursor = margin + qRound(Span() * Position(tick_));
        const auto accent = palette().highlight().color();
        paint.fillRect(margin, mid, Span(), 2, palette().mid());
        paint.fillRect(margin, mid, cursor - margin, 2, accent);
        paint.setPen(palette().text().color());
        for (double u : snapshots_)
        {
            const int x = margin + qRound(Span() * u);
            paint.drawLine(x, mid + 4, x, mid + 10);
        }
        paint.setPen(QPen(QColor(235, 156, 47), 2));
        for (double u : events_)
        {
            const int x = margin + qRound(Span() * u);
            paint.drawLine(x, mid - 10, x, mid - 4);
        }
        paint.fillRect(cursor - 1, 2, 3, height() - 4, accent);
        paint.fillRect(cursor - 4, 2, 9, 5, accent);
        if (hasFocus()) { paint.setPen(accent); paint.drawRect(rect().adjusted(0, 0, -1, -1)); }
    }
};

class TimelineWidget final : public QWidget
{
public:
    TimelineWidget()
    {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(5, 4, 5, 4);
        layout->setSpacing(4);
        auto* header = new QHBoxLayout();
        layout->addLayout(header);
        auto* open = new QPushButton(QStringLiteral("Open recording…"), this);
        open->setToolTip(QStringLiteral("Open a trusted .sagaworld or .saganet from the same engine build"));
        header->addWidget(open);
        header->addWidget(status_, 1);
        status_->setObjectName(QStringLiteral("ReplayStatus"));
        status_->setTextFormat(Qt::PlainText);
        status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        status_->setText(QStringLiteral("Choose a trusted recording from a compatible build."));
        connect(open, &QPushButton::clicked, this, [this]
        {
            Pause();
            const auto name = QFileDialog::getOpenFileName(this, QStringLiteral("Open trusted recording"), {},
                QStringLiteral("Saga recordings (*.sagaworld *.saganet)"));
            if (name.isEmpty()) return;
#ifdef _WIN32
            Open(std::filesystem::path(name.toStdWString()));
#else
            Open(std::filesystem::path(name.toStdString()));
#endif
        });

        layout->addWidget(controls_);
        auto* bar = new QHBoxLayout(controls_);
        bar->setContentsMargins(0, 0, 0, 0);
        bar->setSpacing(4);
        const auto button = [&](const char* id, const char* text, const char* hint, auto action)
        {
            auto* b = new QPushButton(QString::fromLatin1(text), controls_);
            b->setObjectName(QString::fromLatin1(id));
            b->setToolTip(QString::fromLatin1(hint));
            b->setAccessibleName(b->toolTip());
            b->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
            bar->addWidget(b);
            connect(b, &QPushButton::clicked, this, action);
            return b;
        };
        play_ = button("ReplayPlay", "Play", "Play or pause", [this] { Toggle(); });
        previous_ = button("ReplayPrevious", "<<", "Previous snapshot", [this] { Neighbor(false); });
        back_ = button("ReplayBack", "-1", "Back one tick", [this] { Step(-1); });
        forward_ = button("ReplayForward", "+1", "Forward one tick", [this] { Step(1); });
        next_ = button("ReplayNext", ">>", "Next snapshot", [this] { Neighbor(true); });
        speed_->setObjectName(QStringLiteral("ReplaySpeed"));
        for (double rate : {0.25, 0.5, 1., 2., 4.}) speed_->addItem(QString::number(rate) + "x", rate);
        speed_->setCurrentIndex(2);
        bar->addWidget(speed_);
        bar->addWidget(new QLabel(QStringLiteral("Tick"), controls_));
        tick_->setObjectName(QStringLiteral("ReplayTick"));
        tick_->setMaxLength(10);
        tick_->setFixedWidth(tick_->fontMetrics().horizontalAdvance(QStringLiteral("0000000000")) + 20);
        bar->addWidget(tick_);
        connect(tick_, &QLineEdit::textEdited, this, [this] { Pause(); });
        connect(tick_, &QLineEdit::editingFinished, this, [this]
        {
            if (!tick_->isModified()) return;
            bool ok = false;
            const auto tick = tick_->text().toUInt(&ok);
            if (ok) Seek(tick);
            else Refresh();
        });
        summary_->setObjectName(QStringLiteral("ReplaySummary"));
        summary_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        bar->addWidget(summary_, 1);

        layout->addWidget(ruler_);
        ruler_->seek = [this](std::uint32_t tick) { Seek(tick); };
        layout->addWidget(table_, 1);
        table_->setObjectName(QStringLiteral("ReplayRows"));
        table_->setModel(&rows_);
        table_->setSelectionBehavior(QAbstractItemView::SelectRows);
        table_->setSelectionMode(QAbstractItemView::SingleSelection);
        table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table_->verticalHeader()->hide();
        table_->verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 6);
        table_->horizontalHeader()->setStretchLastSection(true);
        table_->setShowGrid(false);
        table_->setAlternatingRowColors(true);
        table_->setMinimumHeight(60);
        const auto jump = [this](const QModelIndex& index)
        {
            Pause();
            if (!rows_.Seek(index.row())) FailedSeek();
            Refresh();
        };
        connect(table_, &QTableView::clicked, this, jump);
        connect(table_, &QTableView::activated, this, jump);
        header->addWidget(lane_);
        lane_->setObjectName(QStringLiteral("ReplayLane"));
        lane_->addItems({QStringLiteral("Snapshots"), QStringLiteral("Network events")});
        connect(lane_, &QComboBox::currentIndexChanged, this, [this](int i) { rows_.Reset(i == 1); });
        controls_->setEnabled(false);
        ruler_->setEnabled(false);
        lane_->setEnabled(false);

        timer_.setInterval(16);
        timer_.setTimerType(Qt::PreciseTimer);
        connect(&timer_, &QTimer::timeout, this, [this]
        {
            const auto ns = clock_.nsecsElapsed();
            clock_.restart();
            const auto scaled = std::chrono::nanoseconds{qRound64(double(ns) * speed_->currentData().toDouble())};
            if (preview_.Player().Advance(scaled) != PlaybackResult::Ok) FailedSeek();
            Refresh();
        });
    }

    bool Open(const std::filesystem::path& path)
    {
        Pause();
        const auto result = preview_.Load(path);
        if (result != WorldRecordResult::Ok)
        {
            QString reason = QStringLiteral("Invalid or incompatible recording");
            if (result == WorldRecordResult::IoError) reason = QStringLiteral("Cannot read recording");
            if (result == WorldRecordResult::ChecksumMismatch) reason = QStringLiteral("Checksum mismatch");
            status_->setText(preview_.Player().Tick() ? reason + QStringLiteral(". Still viewing ") + source_ : reason);
            return false;
        }
        const auto file = path.filename().u8string();
        source_ = QString::fromUtf8(file.data(), static_cast<qsizetype>(file.size()));
        if (const auto* frame = preview_.Frame())
            source_ += frame->localPlayer ? QStringLiteral("   /   Client %1").arg(frame->localPlayer)
                                          : QStringLiteral("   /   Server");
        const auto& tape = preview_.Player().Recording();
        source_ += QStringLiteral("   /   %1 Hz   /   %2 snapshots   /   %3 events")
            .arg(tape.Rate()).arg(tape.FrameCount()).arg(preview_.Events().size());
        status_->setText(source_);
        status_->setToolTip(source_);
        ruler_->Bind(preview_);
        ruler_->setEnabled(true);
        controls_->setEnabled(true);
        speed_->setCurrentIndex(2);
        const bool events = !preview_.Events().empty();
        lane_->setEnabled(events);
        const QSignalBlocker block(lane_);
        lane_->setCurrentIndex(events ? 1 : 0);
        rows_.Reset(events);
        table_->scrollToTop();
        Refresh();
        return true;
    }

    void Pause()
    {
        timer_.stop();
        preview_.Player().Pause();
        play_->setText(QStringLiteral("Play"));
    }

protected:
    void hideEvent(QHideEvent* event) override
    {
        Pause();
        QWidget::hideEvent(event);
    }

private:
    ReplayPreview preview_;
    TimelineRows rows_{preview_};
    QLabel* status_ = new QLabel(this);
    QWidget* controls_ = new QWidget(this);
    QComboBox* speed_ = new QComboBox(controls_);
    QLineEdit* tick_ = new QLineEdit(controls_);
    QLabel* summary_ = new QLabel(controls_);
    QComboBox* lane_ = new QComboBox(this);
    TickRuler* ruler_ = new TickRuler(this);
    QTableView* table_ = new QTableView(this);
    QPushButton *play_, *previous_, *next_, *back_, *forward_;
    QString source_;
    QTimer timer_;
    QElapsedTimer clock_;

    void FailedSeek()
    {
        Pause();
        status_->setText(QStringLiteral("Cannot restore that tick.   /   ") + source_);
    }

    void Seek(std::uint32_t tick)
    {
        Pause();
        if (preview_.Player().Seek(tick) != PlaybackResult::Ok) FailedSeek();
        else status_->setText(source_);
        Refresh();
    }

    void Neighbor(bool next)
    {
        Pause();
        if (!preview_.SeekNeighbor(next)) FailedSeek();
        Refresh();
    }

    void Step(int delta)
    {
        Pause();
        if (preview_.Player().Step(delta) != PlaybackResult::Ok) FailedSeek();
        Refresh();
    }

    void Toggle()
    {
        auto& player = preview_.Player();
        if (player.Mode() == PlaybackMode::Playing) Pause();
        else if (player.Play() != PlaybackResult::Ok) FailedSeek();
        else
        {
            clock_.start();
            timer_.start();
        }
        Refresh();
    }

    void Refresh()
    {
        const auto& player = preview_.Player();
        const auto& tape = player.Recording();
        const auto tick = *player.Tick();
        const auto first = *tape.TickAt(0), last = *tape.TickAt(tape.FrameCount() - 1);
        if (player.Mode() != PlaybackMode::Playing) timer_.stop();
        play_->setText(timer_.isActive() ? QStringLiteral("Pause") : QStringLiteral("Play"));
        play_->setEnabled(first != last);
        previous_->setEnabled(tick > first);
        back_->setEnabled(tick > first);
        forward_->setEnabled(tick < last);
        next_->setEnabled(tick < last);
        tick_->setText(QString::number(tick));
        ruler_->SetTick(tick);
        summary_->setText(QStringLiteral("%1 / %2 s   |   Snapshot %3")
            .arg((tick - first + player.TickFraction()) / tape.Rate(), 0, 'f', 2)
            .arg(double(last - first) / tape.Rate(), 0, 'f', 2).arg(*player.CheckpointTick()));
        summary_->setToolTip(summary_->text());
    }
};
} // namespace

struct ReplayTimelinePanel::Impl
{
    QPointer<TimelineWidget> widget = new TimelineWidget();
    ~Impl() { delete widget.data(); }
};

ReplayTimelinePanel::ReplayTimelinePanel() : impl_(std::make_unique<Impl>()) {}
ReplayTimelinePanel::~ReplayTimelinePanel() = default;
PanelId ReplayTimelinePanel::GetPanelId() const { return "saga.panel.replay_timeline"; }
std::string ReplayTimelinePanel::GetTitle() const { return "Replay Timeline"; }
QWidget* ReplayTimelinePanel::Widget() const noexcept { return impl_->widget.data(); }
void ReplayTimelinePanel::OnShutdown() { if (impl_->widget) impl_->widget->Pause(); }

bool ReplayTimelinePanel::OpenRecording(const std::filesystem::path& path)
{
    return impl_->widget && impl_->widget->Open(path);
}
} // namespace SagaEditor
