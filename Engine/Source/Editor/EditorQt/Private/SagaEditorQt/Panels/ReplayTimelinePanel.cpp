// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Panels/ReplayTimelinePanel.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"
#include "SagaEngine/Replay/ReplayPreview.h"
#include "SagaEngine/Replay/ReplayComparison.h"
#include "SagaEngine/Replay/ReplayTest.h"

#include <QAbstractTableModel>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFormLayout>
#include <QFileDialog>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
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

std::filesystem::path FilePath(const QString& name)
{
#ifdef _WIN32
    return std::filesystem::path(name.toStdWString());
#else
    return std::filesystem::path(name.toStdString());
#endif
}

QString FileName(const std::filesystem::path& path)
{
    return QString::fromStdString(SagaEngine::Core::PathToUtf8(path.filename()));
}

QString ComparisonError(ComparisonStatus status)
{
    switch (status)
    {
    case ComparisonStatus::Ok: return {};
    case ComparisonStatus::DifferentGame: return QStringLiteral("Game identities differ.");
    case ComparisonStatus::DifferentRate: return QStringLiteral("Tick rates differ.");
    case ComparisonStatus::SameRole: return QStringLiteral("Choose one server and one client recording.");
    case ComparisonStatus::InvalidAlignment: return QStringLiteral("Check the anchor ticks and tolerance.");
    case ComparisonStatus::NoCommonSnapshots: return QStringLiteral("No exact snapshot pairs. Check the anchors.");
    case ComparisonStatus::AmbiguousKey: return QStringLiteral("Duplicate ownership or shared state key.");
    case ComparisonStatus::InvalidWorld: return QStringLiteral("Could not restore a recorded actor.");
    default: return QStringLiteral("Two multiplayer recordings are required.");
    }
}

QString DifferenceName(const ReplayDifference& diff)
{
    const auto prefix = QStringLiteral("#%1   ").arg(diff.entity);
    if (diff.field == DifferenceField::Player)
        return QStringLiteral("Player %1").arg(QString::fromStdString(diff.key));
    if (diff.field == DifferenceField::SharedValue)
        return prefix + QString::fromStdString(diff.behavior) + "." + QString::fromStdString(diff.key);
    return prefix + QString::fromLatin1(DifferenceFieldName(diff.field));
}

std::optional<ReplayAlignment> ChooseAlignment(QWidget* parent, const WorldRecording& a, const WorldRecording& b)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Align replay clocks"));
    auto* form = new QFormLayout(&dialog);
    form->addRow(new QLabel(QStringLiteral(
        "Enter the ticks of the same moment in both recordings.\n"
        "Only exact snapshot pairs will be compared. Network delay can cause differences."), &dialog));
    const auto addAnchor = [&](const QString& name, const WorldRecording& tape)
    {
        const auto first = *tape.TickAt(0);
        auto* edit = new QLineEdit(QString::number(first), &dialog);
        edit->setMaxLength(10);
        form->addRow(QStringLiteral("%1   [%2 – %3]").arg(name).arg(first).arg(*tape.TickAt(tape.FrameCount() - 1)), edit);
        return edit;
    };
    auto* first = addAnchor(QStringLiteral("A  Current"), a);
    auto* second = addAnchor(QStringLiteral("B  Comparison"), b);
    auto* tolerance = new QDoubleSpinBox(&dialog);
    tolerance->setDecimals(7);
    tolerance->setRange(0, 1000);
    tolerance->setSingleStep(0.0001);
    tolerance->setValue(0.0001);
    form->addRow(QStringLiteral("Transform tolerance per component"), tolerance);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Compare"));
    form->addRow(buttons);
    const auto validate = [&]
    {
        bool okA = false, okB = false;
        const auto x = first->text().toUInt(&okA), y = second->text().toUInt(&okB);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(
            okA && okB && a.CheckpointAtOrBefore(x) && b.CheckpointAtOrBefore(y));
    };
    QObject::connect(first, &QLineEdit::textChanged, &dialog, validate);
    QObject::connect(second, &QLineEdit::textChanged, &dialog, validate);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return std::nullopt;
    return ReplayAlignment{first->text().toUInt(), second->text().toUInt(), tolerance->value()};
}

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

    enum Lane { Snapshots, Events, Differences };

    void Reset(int lane)
    {
        beginResetModel();
        lane_ = lane;
        endResetModel();
    }

    void SetReport(ReplayComparison report)
    {
        beginResetModel();
        report_ = std::move(report);
        endResetModel();
    }

    bool Seek(int row)
    {
        if (row < 0 || row >= rowCount()) return false;
        const auto index = static_cast<std::size_t>(row);
        if (lane_ == Differences)
            return preview_.Player().Seek(report_.details[index].tickA) == PlaybackResult::Ok;
        if (lane_ == Events) return preview_.SeekEvent(index);
        return preview_.Player().SeekCheckpoint(index) == PlaybackResult::Ok;
    }

    int rowCount(const QModelIndex& parent = {}) const override
    {
        if (parent.isValid()) return 0;
        if (lane_ == Differences) return static_cast<int>(report_.details.size());
        return static_cast<int>(lane_ == Events ? preview_.Events().size() : preview_.Player().Recording().FrameCount());
    }
    int columnCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : (lane_ == Differences ? 5 : 4); }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (role != Qt::DisplayRole || orientation != Qt::Horizontal || section < 0 || section >= columnCount()) return {};
        if (lane_ == Differences)
        {
            if (section < 3) return QString::fromLatin1(section == 0 ? "Tick A" : section == 1 ? "Tick B" : "Object / field");
            const bool serverA = preview_.Frame() && preview_.Frame()->localPlayer == 0;
            if (section == 3) return serverA ? QStringLiteral("A   Server") : QStringLiteral("A   Client");
            return serverA ? QStringLiteral("B   Client") : QStringLiteral("B   Server");
        }
        static const char* const titles[] = {"Tick", "Time", "Entry", "Details"};
        return QString::fromLatin1(titles[section]);
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() >= rowCount()) return {};
        const auto row = static_cast<std::size_t>(index.row());
        if (lane_ == Differences && (role == Qt::DisplayRole || role == Qt::ToolTipRole))
        {
            const auto& diff = report_.details[row];
            if (index.column() == 0) return diff.tickA;
            if (index.column() == 1) return diff.tickB;
            const auto text = index.column() == 2 ? DifferenceName(diff)
                : QString::fromStdString(index.column() == 3 ? diff.valueA : diff.valueB);
            if (role == Qt::ToolTipRole) return QStringLiteral("<pre>") + text.toHtmlEscaped() + "</pre>";
            return text;
        }
        if (role != Qt::DisplayRole) return {};
        const auto& tape = preview_.Player().Recording();
        const auto* event = lane_ == Events ? &preview_.Events()[row] : nullptr;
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
    int lane_ = Snapshots;
    ReplayComparison report_;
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

    void SetDifferences(const ReplayComparison& report)
    {
        differences_.clear();
        for (const auto& diff : report.details) Mark(differences_, diff.tickA);
        update();
    }

    void SetTick(std::uint32_t tick) { tick_ = tick; update(); }
    std::function<void(std::uint32_t)> seek;

private:
    std::uint32_t first_ = 0, last_ = 0, tick_ = 0;
    std::vector<double> snapshots_, events_, differences_;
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
        for (double u : differences_)
            paint.fillRect(margin + qRound(Span() * u) - 3, mid + 12, 7, 5, QColor(232, 84, 81));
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
            Open(FilePath(name));
        });
        compare_->setObjectName(QStringLiteral("ReplayCompare"));
        compare_->setToolTip(QStringLiteral("Compare a trusted server and client recording of the same session"));
        compare_->setEnabled(false);
        header->insertWidget(1, compare_);
        comparison_->setObjectName(QStringLiteral("ReplayComparison"));
        comparison_->setTextFormat(Qt::PlainText);
        comparison_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        comparison_->hide();
        layout->addWidget(comparison_);
        testMessage_->setObjectName(QStringLiteral("ReplayTestResult"));
        testMessage_->setTextFormat(Qt::PlainText);
        testMessage_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        testMessage_->hide();
        layout->addWidget(testMessage_);
        tests_->setObjectName(QStringLiteral("ReplayTests"));
        tests_->setToolTip(QStringLiteral("Export server expectations after Compare, or check a client recording"));
        header->insertWidget(2, tests_);
        auto* menu = new QMenu(tests_);
        tests_->setMenu(menu);
        all_ = menu->addAction(QStringLiteral("Export all paired snapshots…"));
        single_ = menu->addAction(QStringLiteral("Export current pair…"));
        menu->addSeparator();
        check_ = menu->addAction(QStringLiteral("Check client against test…"));
        connect(menu, &QMenu::aboutToShow, this, [this] { Pause(); });
        connect(all_, &QAction::triggered, this, [this] { ChooseTestFile(false); });
        connect(single_, &QAction::triggered, this, [this] { ChooseTestFile(true); });
        connect(check_, &QAction::triggered, this, [this]
        {
            const auto name = QFileDialog::getOpenFileName(this, QStringLiteral("Check trusted replay test"), {},
                QStringLiteral("Saga replay tests (*.sagatest)"));
            if (!name.isEmpty()) CheckTest(FilePath(name));
        });
        UpdateTests();
        connect(compare_, &QPushButton::clicked, this, [this]
        {
            Pause();
            const auto name = QFileDialog::getOpenFileName(this, QStringLiteral("Compare trusted recording"), {},
                QStringLiteral("Multiplayer recordings (*.saganet)"));
            if (!name.isEmpty()) Compare(FilePath(name), std::nullopt);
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
        connect(lane_, &QComboBox::currentIndexChanged, this, [this](int i) { SelectLane(i); });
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
        source_ = FileName(path);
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
        compare_->setEnabled(preview_.Network() != nullptr);
        ClearComparison();
        Refresh();
        return true;
    }

    bool Compare(const std::filesystem::path& path, std::optional<ReplayAlignment> alignment)
    {
        Pause();
        const auto* current = preview_.Network();
        if (!current) return false;
        MultiplayerRecording other;
        if (other.Load(path) != WorldRecordResult::Ok)
        {
            ClearComparison();
            status_->setText(QStringLiteral("Cannot read comparison file. Still viewing ") + source_);
            return false;
        }
        if (!alignment) alignment = ChooseAlignment(this, current->Worlds(), other.Worlds());
        if (!alignment) return false;

        auto report = CompareRecordings(*current, other, *alignment);
        if (report.status != ComparisonStatus::Ok)
        {
            ClearComparison();
            status_->setText(ComparisonError(report.status) + QStringLiteral("   /   ") + source_);
            return false;
        }

        const auto count = report.details.size();
        const auto first = count ? report.details.front().tickA : *preview_.Player().Tick();
        auto line = QStringLiteral("%1 paired    |    skipped A %2, B %3    |    %4 differences")
            .arg(report.paired).arg(report.skippedA).arg(report.skippedB).arg(report.differences);
        if (count) line += QStringLiteral("    |    first at A %1, B %2").arg(first).arg(report.details.front().tickB);
        line += QStringLiteral("    |    B  ") + FileName(path);
        if (count < report.differences) line += QStringLiteral("    |    showing first %1").arg(count);
        comparison_->setText(line);
        comparison_->setToolTip(QStringLiteral("<pre>") + line.toHtmlEscaped() +
            QStringLiteral("\n%4 differing snapshots. Anchors A %1, B %2. Transform tolerance %3.\n"
                           "A difference may reflect latency or misalignment. Red marks indicate listed differences.</pre>")
                .arg(alignment->tickA).arg(alignment->tickB).arg(alignment->transformTolerance)
                .arg(report.differingSnapshots));
        other_ = std::move(other);
        alignment_ = *alignment;
        testMessage_->hide();
        UpdateTests();
        comparison_->show();
        status_->setText(source_);
        ruler_->SetDifferences(report);
        rows_.SetReport(std::move(report));
        const QSignalBlocker block(lane_);
        if (lane_->count() == TimelineRows::Differences) lane_->addItem(QStringLiteral("Differences"));
        lane_->setEnabled(true);
        lane_->setCurrentIndex(TimelineRows::Differences);
        SelectLane(TimelineRows::Differences);
        if (count)
        {
            table_->selectRow(0);
            Seek(first);
        }
        return true;
    }

    bool SaveTest(const std::filesystem::path& path, bool currentTickOnly)
    {
        Pause();
        if (!other_) return false;
        const auto tick = currentTickOnly ? preview_.Player().Tick() : std::nullopt;
        const auto result = ExportReplayTest(path, *preview_.Network(), *other_, alignment_, tick);
        if (result == WorldRecordResult::Ok)
            TestMessage(QStringLiteral("Saved server expectations to %1").arg(FileName(path)));
        else if (result == WorldRecordResult::Empty)
            TestMessage(QStringLiteral("Choose an exact snapshot shared by both recordings."));
        else
            TestMessage(QStringLiteral("Could not save the test. Choose a new writable file. Existing files are preserved."));
        return result == WorldRecordResult::Ok;
    }

    bool CheckTest(const std::filesystem::path& path)
    {
        Pause();
        if (!preview_.Frame() || !preview_.Frame()->localPlayer) return false;
        const auto result = CheckReplayTest(path, *preview_.Network());
        const auto name = FileName(path);
        switch (result.status)
        {
        case ReplayTestStatus::Passed:
            TestMessage(QStringLiteral("PASS    %1 snapshots    /    ").arg(result.required) + name);
            return true;
        case ReplayTestStatus::Mismatch:
        {
            const auto& diff = result.comparison.details.front();
            Seek(diff.tickB);
            TestMessage(QStringLiteral("FAIL    %1 differences    /    client tick %2    /    ")
                .arg(result.comparison.differences).arg(diff.tickB) + DifferenceName(diff)
                + QStringLiteral("    /    expected ") + QString::fromStdString(diff.valueA)
                + QStringLiteral("    /    actual ") + QString::fromStdString(diff.valueB));
            break;
        }
        case ReplayTestStatus::MissingCheckpoint:
            TestMessage(QStringLiteral("INCOMPLETE    Missing client snapshot %1").arg(*result.missingClientTick));
            break;
        case ReplayTestStatus::InvalidClient:
            TestMessage(QStringLiteral("Incompatible client. Check game, tick rate and recording data."));
            break;
        case ReplayTestStatus::InvalidTest:
            TestMessage(QStringLiteral("Cannot read this replay test. Check the file and engine version."));
            break;
        }
        return false;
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
    std::optional<MultiplayerRecording> other_;
    ReplayAlignment alignment_{};
    QPushButton* tests_ = new QPushButton(QStringLiteral("Tests"), this);
    QAction *all_, *single_, *check_;
    QLabel* testMessage_ = new QLabel(this);
    QLabel* status_ = new QLabel(this);
    QPushButton* compare_ = new QPushButton(QStringLiteral("Compare…"), this);
    QLabel* comparison_ = new QLabel(this);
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

    void TestMessage(const QString& text)
    {
        testMessage_->setText(text);
        testMessage_->setToolTip(QStringLiteral("<pre>") + text.toHtmlEscaped() + "</pre>");
        testMessage_->show();
    }

    void ChooseTestFile(bool currentTickOnly)
    {
        auto name = QFileDialog::getSaveFileName(this, QStringLiteral("Save new replay test"), {},
            QStringLiteral("Saga replay tests (*.sagatest)"), nullptr, QFileDialog::DontConfirmOverwrite);
        if (name.isEmpty()) return;
        if (!name.endsWith(QStringLiteral(".sagatest"), Qt::CaseInsensitive)) name += QStringLiteral(".sagatest");
        SaveTest(FilePath(name), currentTickOnly);
    }

    void UpdateTests()
    {
        const auto* frame = preview_.Frame();
        all_->setEnabled(other_.has_value());
        single_->setEnabled(other_.has_value());
        check_->setEnabled(frame && frame->localPlayer);
        tests_->setEnabled(all_->isEnabled() || check_->isEnabled());
    }

    void SelectLane(int lane)
    {
        rows_.Reset(lane);
        const bool diff = lane == TimelineRows::Differences;
        table_->setColumnWidth(0, 100);
        table_->setColumnWidth(1, 100);
        table_->setColumnWidth(2, diff ? 215 : 145);
        if (diff) table_->setColumnWidth(3, 180);
        table_->scrollToTop();
    }

    void ClearComparison()
    {
        other_.reset();
        testMessage_->hide();
        UpdateTests();
        const QSignalBlocker block(lane_);
        const bool events = !preview_.Events().empty();
        lane_->setEnabled(events);
        lane_->setCurrentIndex(events ? TimelineRows::Events : TimelineRows::Snapshots);
        SelectLane(lane_->currentIndex());
        if (lane_->count() > TimelineRows::Differences) lane_->removeItem(TimelineRows::Differences);
        rows_.SetReport({});
        ruler_->SetDifferences({});
        comparison_->hide();
    }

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

class QtReplayTimelinePanel final : public ReplayTimelinePanel
{
public:
    ~QtReplayTimelinePanel() override { delete widget_.data(); }

    [[nodiscard]] PanelId GetPanelId() const override { return "saga.panel.replay_timeline"; }
    [[nodiscard]] std::string GetTitle() const override { return "Replay Timeline"; }
    [[nodiscard]] QWidget* Widget() const noexcept override { return widget_.data(); }
    void OnShutdown() override { if (widget_) widget_->Pause(); }

    [[nodiscard]] bool OpenRecording(const std::filesystem::path& path) override
    {
        return widget_ && widget_->Open(path);
    }

    [[nodiscard]] bool CompareRecording(const std::filesystem::path& other, std::uint32_t currentTick,
                                        std::uint32_t otherTick, double tolerance) override
    {
        return widget_ && widget_->Compare(other, ReplayAlignment{currentTick, otherTick, tolerance});
    }

    [[nodiscard]] bool SaveTest(const std::filesystem::path& path, bool currentTickOnly) override
    {
        return widget_ && widget_->SaveTest(path, currentTickOnly);
    }

    [[nodiscard]] bool CheckTest(const std::filesystem::path& path) override
    {
        return widget_ && widget_->CheckTest(path);
    }

private:
    QPointer<TimelineWidget> widget_ = new TimelineWidget();
};
} // namespace

std::unique_ptr<ReplayTimelinePanel> ReplayTimelinePanel::Create()
{
    return std::make_unique<QtReplayTimelinePanel>();
}
} // namespace SagaEditor
