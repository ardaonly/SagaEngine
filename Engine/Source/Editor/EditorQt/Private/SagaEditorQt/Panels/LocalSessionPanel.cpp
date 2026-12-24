// SPDX-License-Identifier: MPL-2.0
/// @file LocalSessionPanel.cpp
/// @brief Qt backend implementation for the editor Local Session panel.

#include "SagaEditor/Panels/LocalSessionPanel.h"

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"

#include <QCheckBox>
#include <QElapsedTimer>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QString>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWidget>

#include <optional>
#include <utility>

namespace SagaEditor
{

namespace
{

/// The game writes its network cost once a second, so asking more often
/// only reads the same numbers.
constexpr int kRefreshMilliseconds = 1000;
constexpr int kEntityRole = Qt::UserRole + 1;

QString Q(const std::string& text) { return QString::fromStdString(text); }

/// Ticks, times and values read best in the editor's code font, as in the design.
QFont CodeFont(const QWidget* table)
{
    QFont font = table->font();
    font.setFamily(QStringLiteral("JetBrains Mono"));
    font.setStyleHint(QFont::Monospace);
    return font;
}

/// A recorded value that is a number, with or without its unit
/// ("speed = 4.2 m"), is measured, so it takes the accent, as the design's
/// values do.
bool Measured(const QString& value)
{
    const qsizetype equals = value.indexOf(QStringLiteral(" = "));
    if (equals < 0) return false;
    bool number = false;
    (void)value.mid(equals + 3).section(QLatin1Char(' '), 0, 0).toDouble(&number);
    return number;
}

/// The design's rows: room around the text and a line under each row. A
/// stylesheet border on the items would hide a row's own background, so
/// the delegate draws them.
class SessionRowDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        return QStyledItemDelegate::sizeHint(option, index) + QSize(16, 10);
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const QVariant background = index.data(Qt::BackgroundRole);
        if (background.canConvert<QBrush>()) painter->fillRect(option.rect, background.value<QBrush>());
        QStyleOptionViewItem inner = option;
        inner.rect = option.rect.adjusted(kInset, 0, -kInset / 2, 0);
        QStyledItemDelegate::paint(painter, inner, index);
        painter->save();
        painter->setPen(option.palette.color(QPalette::Midlight));
        painter->drawLine(option.rect.bottomLeft(), option.rect.bottomRight());
        painter->restore();
    }

private:
    static constexpr int kInset = 8;
};

QTreeWidget* MakeTable(QWidget* parent, const char* name, const QStringList& headers)
{
    auto* table = new QTreeWidget(parent);
    table->setObjectName(QString::fromLatin1(name));
    table->setColumnCount(static_cast<int>(headers.size()));
    table->setHeaderLabels(headers);
    table->setRootIsDecorated(false);
    table->setUniformRowHeights(true);
    // Rows are split by a line, as in the design, not by alternate colors.
    table->setAlternatingRowColors(false);
    table->setItemDelegate(new SessionRowDelegate(table));
    table->header()->setStretchLastSection(true);
    return table;
}

// ─── Qt Widget Implementation ────────────────────────────────────────────────

struct LocalSessionScreen
{
    QWidget* widget = nullptr;
    QLabel* summaryLabel = nullptr;
    QHBoxLayout* processRow = nullptr;
    QString processesShown;
    QLabel* following = nullptr;
    QTabWidget* tabs = nullptr;
    QTreeWidget* events = nullptr;
    QLabel* eventsNote = nullptr;
    QCheckBox* record = nullptr;
    LocalSessionRecordings recorded;
    std::string recordedSession;
    int recordingTries = 0;
    QTreeWidget* network = nullptr;
    QLabel* networkNote = nullptr;
    QCheckBox* follow = nullptr;
    QPointer<QTimer> timer;
    QElapsedTimer clock;
    LocalSessionPanel::Source source;
    SelectionManager* selection = nullptr;
    SelectionSubscription selectionSubscription = kInvalidSelectionSubscription;
    EditorDocumentWorkspace* workspace = nullptr;
    LocalSessionLog log;
    LocalPlaySession shown;
    std::optional<NetworkCostView> cost;
    std::string costSession;
    std::string summary;
    std::size_t eventsShown = 0;
    QString eventsChosen;

    LocalSessionScreen()
    {
        clock.start();
        widget = new QWidget();
        widget->setObjectName(QStringLiteral("SagaLocalSession"));
        auto* layout = new QVBoxLayout(widget);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);

        // The bar: each process and how it stands, what Play is doing, and
        // whether the next server Play is recorded.
        auto* bar = new QFrame(widget);
        bar->setObjectName(QStringLiteral("SagaLocalSessionBar"));
        auto* barRow = new QHBoxLayout(bar);
        barRow->setContentsMargins(10, 6, 10, 6);
        barRow->setSpacing(8);
        barRow->addWidget(MakeKickerLabel(QStringLiteral("LOCAL SESSION"), bar));
        processRow = new QHBoxLayout();
        processRow->setSpacing(6);
        barRow->addLayout(processRow);
        summaryLabel = new QLabel(bar);
        summaryLabel->setObjectName(QStringLiteral("SagaLocalSessionSummary"));
        SetStyleRole(summaryLabel, "muted");
        summaryLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        barRow->addWidget(summaryLabel, 1);
        record = new QCheckBox(QStringLiteral("Record the next server Play"), bar);
        record->setObjectName(QStringLiteral("SagaLocalSessionRecord"));
        record->setToolTip(QStringLiteral(
            "The server and each player window record what they keep in step. When the game stops, "
            "each change shows in Events with its tick. Recording takes time on every tick of a big game."));
        barRow->addWidget(record);
        layout->addWidget(bar);

        tabs = new QTabWidget(widget);
        tabs->setObjectName(QStringLiteral("SagaLocalSessionTabs"));
        tabs->setDocumentMode(true);
        auto* eventsPage = new QWidget(tabs);
        auto* eventsColumn = new QVBoxLayout(eventsPage);
        eventsColumn->setContentsMargins(0, 4, 0, 0);
        eventsColumn->setSpacing(4);
        eventsNote = new QLabel(eventsPage);
        eventsNote->setObjectName(QStringLiteral("SagaLocalSessionEventsNote"));
        eventsNote->setWordWrap(true);
        SetStyleRole(eventsNote, "muted");
        eventsColumn->addWidget(eventsNote);
        events = MakeTable(eventsPage, "SagaLocalSessionEvents",
                           {QStringLiteral("TICK"), QStringLiteral("PROCESS"), QStringLiteral("OBJECT"),
                            QStringLiteral("EVENT"), QStringLiteral("VALUE")});
        events->setToolTip(QStringLiteral("A recorded change by its game tick. A process starting, "
                                          "joining or stopping shows the time since Play started."));
        eventsColumn->addWidget(events, 1);
        tabs->addTab(eventsPage, QStringLiteral("Events"));

        auto* networkPage = new QWidget(tabs);
        auto* column = new QVBoxLayout(networkPage);
        column->setContentsMargins(0, 4, 0, 0);
        column->setSpacing(4);
        auto* row = new QHBoxLayout();
        networkNote = new QLabel(networkPage);
        networkNote->setObjectName(QStringLiteral("SagaLocalSessionNetworkNote"));
        networkNote->setWordWrap(true);
        SetStyleRole(networkNote, "muted");
        row->addWidget(networkNote, 1);
        follow = new QCheckBox(QStringLiteral("Follow the chosen object"), networkPage);
        follow->setObjectName(QStringLiteral("SagaLocalSessionFollow"));
        follow->setChecked(true);
        follow->setToolTip(QStringLiteral("Show only what the object chosen in the scene sends."));
        row->addWidget(follow);
        column->addLayout(row);
        network = MakeTable(networkPage, "SagaLocalSessionNetwork",
                            {QStringLiteral("PROCESS"), QStringLiteral("OBJECT"), QStringLiteral("WHAT IT SENDS"),
                             QStringLiteral("RATE")});
        network->setToolTip(QStringLiteral("Measured by the game once a second. Click a row to choose its object."));
        // What is sent is the longest text, so it gets the room.
        network->setColumnWidth(0, 100);
        network->setColumnWidth(1, 150);
        network->setColumnWidth(2, 340);
        events->setColumnWidth(0, 80);
        events->setColumnWidth(1, 100);
        events->setColumnWidth(2, 150);
        events->setColumnWidth(3, 140);
        column->addWidget(network, 1);
        tabs->addTab(networkPage, QStringLiteral("Network"));
        // What the Network tab follows sits at the tabs' right, as in the design.
        following = new QLabel(tabs);
        following->setObjectName(QStringLiteral("SagaLocalSessionFollowing"));
        SetStyleRole(following, "muted");
        following->setContentsMargins(0, 0, 10, 0);
        following->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        following->setFixedHeight(tabs->tabBar()->sizeHint().height());
        tabs->setCornerWidget(following, Qt::TopRightCorner);
        layout->addWidget(tabs, 1);

        QObject::connect(follow, &QCheckBox::toggled, widget, [this] { ShowNetwork(); });
        QObject::connect(record, &QCheckBox::toggled, widget, [this] { ShowEventsNote(); });
        QObject::connect(network, &QTreeWidget::itemClicked, widget, [this](QTreeWidgetItem* item, int)
        {
            const auto id = item->data(0, kEntityRole).toString().toStdString();
            const auto* scene = workspace ? workspace->ActiveScene() : nullptr;
            if (!id.empty() && scene && selection)
                selection->SetSelection(SceneSelectionId(scene->SceneId(), id));
        });

        // The timer only asks while the panel is on screen.
        timer = new QTimer(widget);
        timer->setInterval(kRefreshMilliseconds);
        QObject::connect(timer, &QTimer::timeout, widget, [this]
        {
            if (widget->isVisible())
                Refresh();
        });
        Show({});
    }

    ~LocalSessionScreen()
    {
        if (timer)
        {
            timer->stop();
            QObject::disconnect(timer, nullptr, widget, nullptr);
        }
        BindSelection(nullptr);
    }

    void BindSelection(SelectionManager* next)
    {
        if (selection && selectionSubscription != kInvalidSelectionSubscription)
            selection->Unsubscribe(selectionSubscription);
        selectionSubscription = kInvalidSelectionSubscription;
        selection = next;
        if (selection)
            selectionSubscription = selection->Subscribe([this](const auto&) { ShowNetwork(); });
    }

    /// The scene id of the chosen object, or empty.
    std::string Chosen() const
    {
        const auto* scene = workspace ? workspace->ActiveScene() : nullptr;
        if (!selection || selection->IsEmpty() || !scene) return {};
        const auto primary = selection->GetPrimary();
        for (const auto& entity : scene->Entities())
            if (SceneSelectionId(scene->SceneId(), entity.entityId) == primary) return entity.entityId;
        return {};
    }

    std::string ChosenName(const std::string& id) const
    {
        const auto* scene = workspace ? workspace->ActiveScene() : nullptr;
        const auto* entity = scene && !id.empty() ? scene->FindEntity(id) : nullptr;
        return entity ? (entity->name.empty() ? entity->entityId : entity->name) : std::string{};
    }

    void Refresh()
    {
        Show(source ? source() : LocalPlaySession{});
    }

    void Show(LocalPlaySession next)
    {
        shown = std::move(next);
        log.Observe(shown, static_cast<double>(clock.elapsed()) / 1000.0);
        if (shown.playSessionId != costSession && (shown.playing || shown.starting))
        {
            costSession = shown.playSessionId; // a new Play starts with nothing measured
            cost.reset();
        }
        if (shown.playing && !shown.reports.empty())
            if (auto view = ReadNetworkCost(shown.reports); view.measured) cost = std::move(view);

        const auto processes = LocalSessionProcesses(shown);
        if (shown.starting)
            summary = shown.players > 0
                ? "Starting the server and " + std::to_string(shown.players) + " player windows."
                : "Starting the game.";
        else if (shown.playing && shown.players > 0)
            summary = "The server is running and " + std::to_string(shown.playersJoined) + " of " +
                      std::to_string(shown.players) + " players have joined.";
        else if (shown.playing)
            summary = "The game is running alone. Play with Server + 2 Players to follow each player window.";
        else if (!log.Events().empty())
            summary = "The last Play stopped. What happened stays here until the next Play.";
        else
            summary = "Press Play to follow the game here. With Server + 2 Players, each player window shows too.";
        summaryLabel->setText(Q(summary));
        summaryLabel->setToolTip(Q(summary));
        ShowProcesses(processes);
        // While Play runs, each process in the bar says it better.
        summaryLabel->setVisible(processes.empty());

        const bool recordedNow = ReadRecordings();
        if (recordedNow || log.Events().size() != eventsShown || log.Events().empty())
        {
            ShowEvents();
            if (events->topLevelItemCount() > 0)
                events->scrollToItem(events->topLevelItem(events->topLevelItemCount() - 1));
        }
        ShowEventsNote();
        ShowNetwork();
    }

    /// Each process in the bar, as the design's session column: its icon,
    /// its name, how it stands and a check once it runs or has joined.
    void ShowProcesses(const std::vector<LocalSessionProcess>& processes)
    {
        QString key;
        for (const auto& process : processes)
            key += Q(process.name) + QLatin1Char('/') + Q(process.state) + QLatin1Char(';');
        if (key == processesShown) return;
        processesShown = key;
        while (auto* old = processRow->takeAt(0))
        {
            delete old->widget();
            delete old;
        }
        for (const auto& process : processes)
        {
            auto* chip = new QFrame(processRow->parentWidget());
            chip->setObjectName(QStringLiteral("SagaLocalSessionProcess"));
            chip->setProperty("ready", process.ready);
            auto* line = new QHBoxLayout(chip);
            line->setContentsMargins(8, 3, 8, 3);
            line->setSpacing(6);
            auto* picture = new QLabel(chip);
            picture->setPixmap(MakeEditorIcon(process.server ? EditorIcon::Server : EditorIcon::Player,
                                              EditorIconSurface::Theme, EditorIconColor::Category, 14)
                                   .pixmap(14, 14));
            line->addWidget(picture);
            auto* name = new QLabel(Q(process.name), chip);
            name->setObjectName(QStringLiteral("SagaLocalSessionProcessName"));
            line->addWidget(name);
            auto* state = new QLabel(Q(process.state), chip);
            SetStyleRole(state, "muted");
            line->addWidget(state);
            if (process.ready)
            {
                auto* mark = new QLabel(chip);
                mark->setPixmap(MakeEditorIcon(EditorIcon::Success).pixmap(12, 12));
                line->addWidget(mark);
            }
            chip->setToolTip(QStringLiteral("%1: %2").arg(Q(process.name), Q(process.state)));
            processRow->addWidget(chip);
        }
    }

    /// A process that started, joined or stopped shows the time since Play
    /// started; a recorded change shows its tick. Ticks and values are in
    /// the code font, a measured value in the accent and the rows of the
    /// chosen object stand out, as in the design.
    void ShowEvents()
    {
        events->clear();
        const QFont code = CodeFont(events);
        const QColor accent = events->palette().color(QPalette::Link);
        const QBrush chosenRow = events->palette().brush(QPalette::Highlight);
        const QString chosen = Q(follow->isChecked() ? ChosenName(Chosen()) : std::string{});
        // A recorded value is named by its behavior, so the chosen object's
        // behaviors, as the game measured them, count as the object too.
        QStringList chosenNames;
        if (!chosen.isEmpty())
        {
            chosenNames << chosen;
            const std::string id = Chosen();
            if (cost)
                for (const auto& item : cost->items)
                    if (item.entityId == id && !item.behavior.empty()) chosenNames << Q(item.behavior);
        }
        const auto add = [&](const QString& when, const std::string& process, const std::string& object,
                             const std::string& event, const std::string& value)
        {
            auto* item = new QTreeWidgetItem(events);
            item->setText(0, when);
            item->setText(1, Q(process));
            item->setText(2, Q(object));
            item->setText(3, Q(event));
            item->setText(4, Q(value));
            item->setFont(0, code);
            item->setFont(4, code);
            if (Measured(item->text(4))) item->setForeground(4, accent);
            if (chosenNames.contains(item->text(2)))
                for (int column = 0; column < 5; ++column) item->setBackground(column, chosenRow);
        };
        for (const auto& event : log.Events())
            add(Q(LocalSessionTime(event.seconds)), event.process, {}, event.event, event.value);
        for (const auto& event : recorded.events)
            add(QString::number(event.tick), event.process, event.object, event.event, event.value);
        eventsShown = log.Events().size();
        eventsChosen = chosen;
    }

    /// Once a recorded Play has stopped, reads what each process saved. The
    /// player windows save as they close, so a missing file gets a few more
    /// looks. True when the recordings were read just now.
    bool ReadRecordings()
    {
        const bool active = shown.playing || shown.starting;
        if (active && shown.playSessionId != recordedSession)
        {
            recorded = {};
            recordedSession.clear();
            recordingTries = 0;
        }
        if (active || shown.recordings.empty() || shown.playSessionId.empty()) return false;
        if (recordedSession == shown.playSessionId && (recorded.problems.empty() || recordingTries >= 5))
            return false;
        recordedSession = shown.playSessionId;
        ++recordingTries;
        recorded = ReadLocalSessionRecordings(shown.recordings);
        return true;
    }

    void ShowEventsNote()
    {
        QString note;
        if (!recorded.events.empty() || !recorded.problems.empty())
        {
            note = QStringLiteral("The recordings hold %1 %2.").arg(recorded.events.size())
                       .arg(recorded.events.size() == 1 ? QStringLiteral("change") : QStringLiteral("changes"));
            if (recorded.cut)
                note += QStringLiteral(" Only the first %1 show.").arg(kLocalSessionRecordedEventLimit);
            for (const auto& problem : recorded.problems) note += QStringLiteral(" ") + Q(problem);
        }
        else if ((shown.playing || shown.starting) && !shown.recordings.empty())
            note = QStringLiteral("Recording. What each process kept in step shows here when the game stops.");
        else if (record->isChecked())
            note = QStringLiteral("The next server Play is recorded.");
        eventsNote->setText(note);
        eventsNote->setVisible(!note.isEmpty());
    }

    void ShowNetwork()
    {
        network->clear();
        const std::string followed = follow->isChecked() ? Chosen() : std::string{};
        const QString followedName = Q(ChosenName(followed));
        following->setText(followedName.isEmpty() ? QString() : QStringLiteral("Following %1").arg(followedName));
        // The chosen object's rows in Events stand out too.
        if (followedName != eventsChosen && events->topLevelItemCount() > 0) ShowEvents();
        if (!cost || !cost->measured)
        {
            networkNote->setText(shown.playing && shown.players > 0
                ? QStringLiteral("The first numbers come after a second of play.")
                : QStringLiteral("A Server + 2 Players Play shows here what each object sends."));
            return;
        }
        const auto rows = LocalSessionNetworkRows(*cost, followed);
        const QString total = Q(FormatBytesPerSecond(cost->totalBytesPerSecond));
        networkNote->setText(followed.empty()
            ? QStringLiteral("%1 in all, measured once a second.").arg(total)
            : rows.empty() ? QStringLiteral("%1 sends nothing over the network.").arg(Q(ChosenName(followed)))
                           : QStringLiteral("Following %1.").arg(Q(ChosenName(followed))));
        const QIcon warning = MakeEditorIcon(EditorIcon::Warning);
        for (const auto& row : rows)
        {
            auto* item = new QTreeWidgetItem(network);
            item->setText(0, Q(row.sender));
            item->setText(1, Q(row.name));
            item->setText(2, Q(row.what));
            item->setText(3, Q(row.summary));
            item->setFont(3, CodeFont(network));
            item->setData(0, kEntityRole, Q(row.entityId));
            if (row.expensive)
            {
                item->setIcon(3, warning);
                QString tip = Q(row.warning);
                for (const auto& suggestion : row.suggestions) tip += QStringLiteral("\n- ") + Q(suggestion);
                for (int at = 0; at < 4; ++at) item->setToolTip(at, tip);
            }
        }
    }
};

// ─── Panel ───────────────────────────────────────────────────────────────────

class QtLocalSessionPanel final : public LocalSessionPanel
{
public:
    [[nodiscard]] PanelId GetPanelId() const override { return "saga.panel.local_session"; }
    [[nodiscard]] std::string GetTitle() const override { return "Local Session"; }
    [[nodiscard]] QWidget* Widget() const noexcept override { return m_screen.widget; }

    void OnInit() override
    {
        if (m_screen.timer) m_screen.timer->start();
    }

    void OnShutdown() override
    {
        if (m_screen.timer) m_screen.timer->stop();
        m_screen.BindSelection(nullptr);
    }

    void SetSource(Source source) override
    {
        m_screen.source = std::move(source);
        m_screen.Refresh();
    }

    void SetSelectionManager(SelectionManager* selection) override { m_screen.BindSelection(selection); }
    void SetDocumentWorkspace(EditorDocumentWorkspace* workspace) override { m_screen.workspace = workspace; }
    void Refresh() override { m_screen.Refresh(); }
    [[nodiscard]] bool RecordNextPlay() const noexcept override { return m_screen.record->isChecked(); }
    void SetRecordNextPlay(bool record) override { m_screen.record->setChecked(record); }
    [[nodiscard]] const LocalSessionLog& Log() const noexcept override { return m_screen.log; }
    [[nodiscard]] const LocalSessionRecordings& Recorded() const noexcept override { return m_screen.recorded; }
    [[nodiscard]] std::string SummaryText() const override { return m_screen.summary; }

private:
    LocalSessionScreen m_screen;
};

} // namespace

std::unique_ptr<LocalSessionPanel> LocalSessionPanel::Create()
{
    return std::make_unique<QtLocalSessionPanel>();
}

} // namespace SagaEditor
