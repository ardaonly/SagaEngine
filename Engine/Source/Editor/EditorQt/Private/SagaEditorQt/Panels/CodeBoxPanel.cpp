// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Panels/CodeBoxPanel.h"
#include "SagaEditorQt/Style/CSharpHighlighter.h"

#include "SagaEditor/Commands/CommandDispatcher.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Documents/SourceDocumentTransaction.h"
#include "SagaEditor/Scripting/CSharpOutline.h"
#include "SagaEditor/Scripting/NewBehavior.h"
#include "SagaEditor/Scripting/ScriptAnalysisCoordinator.h"
#include "SagaEditor/Scripting/ScriptProjectionSession.h"
#include "SagaEditor/Scripting/SagaScriptLanguageServiceSession.h"
#include "SagaEditor/VisualBlocks/BehaviorBlocksController.h"
#include "SagaEditor/VisualBlocks/ControlledBlockEditController.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"
#include "SagaEditorQt/Panels/BehaviorBlocksCanvas.h"
#include "SagaEditorQt/Panels/ReadOnlyBlocksWidget.h"

#include <algorithm>
#include <utility>
#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>
#include <QActionGroup>
#include <QCompleter>
#include <QAction>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QMenu>
#include <QTabBar>
#include <QToolButton>
#include <QDockWidget>
#include <QMainWindow>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPaintEvent>
#include <QStyledItemDelegate>
#include <QPlainTextEdit>
#include <QKeyEvent>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QShortcut>
#include <QFontMetricsF>
#include <QSyntaxHighlighter>
#include <QStringListModel>
#include <QTextCharFormat>
#include <QApplication>
#include <QButtonGroup>
#include <QTextBlock>
#include <QTabWidget>
#include <QTimer>
#include <tuple>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWidget>

#include <atomic>
#include <filesystem>
#include <map>
#include <system_error>

namespace SagaEditor
{
namespace
{
class LanguageCodeEditor final : public QPlainTextEdit
{
public:
    explicit LanguageCodeEditor(QWidget* parent = nullptr) : QPlainTextEdit(parent), gutter_(new Gutter(this))
    {
        // Line numbers down the left and the caret's line marked, as the
        // C# beside the blocks and Full Control's code page show them.
        gutter_->setObjectName(QStringLiteral("CodeBoxLineNumbers"));
        QObject::connect(this, &QPlainTextEdit::blockCountChanged, this, [this](int) { FitGutter(); });
        QObject::connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect& rect, int dy)
        {
            if (dy) gutter_->scroll(0, dy);
            else gutter_->update(0, rect.y(), gutter_->width(), rect.height());
            if (rect.contains(viewport()->rect())) FitGutter();
        });
        QObject::connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this]
        {
            ShowMarks();
            gutter_->update();
        });
        FitGutter();
        completionModel_ = new QStringListModel(this);
        completer_ = new QCompleter(completionModel_, this);
        completer_->setWidget(this);
        completer_->setCompletionMode(QCompleter::PopupCompletion);
        completer_->setCaseSensitivity(Qt::CaseInsensitive);
        completer_->popup()->setAccessibleName(QStringLiteral("Code Box completion popup"));
        QObject::connect(completer_, qOverload<const QString&>(&QCompleter::activated),
            this, [this](const QString& value)
            {
                auto cursor = textCursor();
                cursor.select(QTextCursor::WordUnderCursor);
                cursor.insertText(value);
                setTextCursor(cursor);
            });
    }
    std::function<void()> completionRequested;
    std::function<void()> paletteChanged;
    /// Underlines and other marks on the text; the caret's line is kept under them.
    void SetMarks(QList<QTextEdit::ExtraSelection> marks)
    {
        marks_ = std::move(marks);
        ShowMarks();
    }
    [[nodiscard]] int GutterWidth() const
    {
        int digits = 2;
        for (int count = std::max(1, blockCount()); count >= 100; count /= 10) ++digits;
        return 18 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits;
    }
    void ShowCompletions(const QStringList& values)
    {
        completionModel_->setStringList(values);
        if (values.isEmpty()) { completer_->popup()->hide(); return; }
        const auto cursor = textCursor();
        const auto prefixCursor = [&]
        {
            auto copy = cursor;
            copy.select(QTextCursor::WordUnderCursor);
            return copy;
        }();
        completer_->setCompletionPrefix(prefixCursor.selectedText());
        auto rectangle = cursorRect();
        rectangle.setWidth(completer_->popup()->sizeHintForColumn(0) +
            completer_->popup()->verticalScrollBar()->sizeHint().width());
        completer_->complete(rectangle);
    }
protected:
    void changeEvent(QEvent* event) override
    {
        QPlainTextEdit::changeEvent(event);
        if (event->type() == QEvent::PaletteChange)
        {
            if (paletteChanged) paletteChanged();
            ShowMarks();
        }
        if (event->type() == QEvent::FontChange) FitGutter();
    }
    void resizeEvent(QResizeEvent* event) override
    {
        QPlainTextEdit::resizeEvent(event);
        const auto area = contentsRect();
        gutter_->setGeometry(area.left(), area.top(), GutterWidth(), area.height());
    }
    void keyPressEvent(QKeyEvent* event) override
    {
        const bool explicitRequest = event->key() == Qt::Key_Space &&
            event->modifiers().testFlag(Qt::ControlModifier);
        QPlainTextEdit::keyPressEvent(event);
        if ((explicitRequest || event->text() == QStringLiteral(".")) && completionRequested)
            completionRequested();
    }
private:
    struct Gutter final : QWidget
    {
        explicit Gutter(LanguageCodeEditor* code) : QWidget(code), code(code) {}
        void paintEvent(QPaintEvent* event) override { code->PaintGutter(event->rect()); }
        LanguageCodeEditor* code;
    };

    void FitGutter()
    {
        setViewportMargins(GutterWidth(), 0, 0, 0);
        const auto area = contentsRect();
        gutter_->setGeometry(area.left(), area.top(), GutterWidth(), area.height());
    }

    /// The caret's line in the theme's soft accent, under every other mark.
    void ShowMarks()
    {
        QList<QTextEdit::ExtraSelection> selections;
        if (isEnabled() && !document()->isEmpty())
        {
            QTextEdit::ExtraSelection line;
            line.format.setBackground(palette().color(QPalette::Highlight));
            line.format.setProperty(QTextFormat::FullWidthSelection, true);
            line.cursor = textCursor();
            line.cursor.clearSelection();
            selections.push_back(line);
        }
        selections.append(marks_);
        setExtraSelections(selections);
    }

    void PaintGutter(const QRect& area)
    {
        QPainter painter(gutter_);
        auto number = palette().color(QPalette::Text);
        auto faint = number;
        faint.setAlpha(110);
        auto strong = font();
        strong.setWeight(QFont::DemiBold);
        const int right = gutter_->width() - 10;
        const int current = textCursor().blockNumber();
        auto block = firstVisibleBlock();
        int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
        while (block.isValid() && top <= area.bottom())
        {
            const int height = qRound(blockBoundingRect(block).height());
            if (block.isVisible() && top + height >= area.top())
            {
                const bool here = block.blockNumber() == current && isEnabled() && !document()->isEmpty();
                painter.setPen(here ? number : faint);
                painter.setFont(here ? strong : font());
                painter.drawText(0, top, right, height, Qt::AlignRight | Qt::AlignVCenter,
                                 QString::number(block.blockNumber() + 1));
            }
            block = block.next();
            top += height;
        }
    }

    QStringListModel* completionModel_ = nullptr;
    QCompleter* completer_ = nullptr;
    Gutter* gutter_ = nullptr;
    QList<QTextEdit::ExtraSelection> marks_;
};

/// A row of the Symbols list: the name, indented under its type, with its
/// line at the right in the muted color. A type's name is bold.
class SymbolRowDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    static constexpr int kLineRole = Qt::UserRole + 1;
    static constexpr int kDepthRole = Qt::UserRole + 2;
    static constexpr int kTypeRole = Qt::UserRole + 3;

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        painter->save();
        const auto& colors = option.palette;
        const bool chosen = option.state.testFlag(QStyle::State_Selected);
        if (chosen)
        {
            painter->fillRect(option.rect, colors.color(QPalette::Highlight));
            painter->fillRect(QRect(option.rect.left(), option.rect.top(), 3, option.rect.height()),
                              colors.color(QPalette::Link));
        }
        else if (option.state.testFlag(QStyle::State_MouseOver))
            painter->fillRect(option.rect, colors.color(QPalette::Window));
        const int depth = index.data(kDepthRole).toInt();
        auto text = colors.color(QPalette::Text);
        auto muted = text;
        muted.setAlpha(150);
        auto name = option.font;
        if (index.data(kTypeRole).toBool() || chosen) name.setWeight(QFont::DemiBold);
        const auto line = QString::number(index.data(kLineRole).toInt());
        const QFontMetrics lineMetrics(option.font);
        const int lineWidth = lineMetrics.horizontalAdvance(line);
        const auto area = option.rect.adjusted(12 + 12 * depth, 0, -12, 0);
        painter->setFont(option.font);
        painter->setPen(muted);
        painter->drawText(area, Qt::AlignRight | Qt::AlignVCenter, line);
        painter->setFont(name);
        painter->setPen(text);
        const QFontMetrics nameMetrics(name);
        painter->drawText(area.adjusted(0, 0, -lineWidth - 10, 0), Qt::AlignLeft | Qt::AlignVCenter,
            nameMetrics.elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight,
                                   area.width() - lineWidth - 10));
        painter->restore();
    }

    [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        auto size = QStyledItemDelegate::sizeHint(option, index);
        size.setHeight(std::max(26, option.fontMetrics.height() + 10));
        return size;
    }
};

class ScriptSourceMutationPort final : public IScriptSourceMutationPort
{
public:
    [[nodiscard]] bool ReplaceText(CSharpSourceDocument& document,
        UndoRedoStack& journal, std::string text) override
    {
        CSharpDocumentTransaction transaction(document, journal);
        return transaction.ReplaceText(std::move(text));
    }
};

[[nodiscard]] QString PathText(const std::filesystem::path& path)
{
    return QString::fromStdU16String(path.u16string());
}

/// Where the places of a script's block stacks are kept:
/// .saga/shared/blocks/<script path in the project>.layout.json, shared with
/// everyone who opens the project. Empty for a script outside the project.
[[nodiscard]] std::filesystem::path BlocksLayoutPath(
    const EditorDocumentWorkspace* workspace, const std::filesystem::path& script)
{
    if (!workspace || !workspace->Project() || workspace->Project()->rootPath.empty() || script.empty())
        return {};
    const std::filesystem::path root(workspace->Project()->rootPath);
    std::error_code error;
    const auto relative = std::filesystem::relative(script, root, error);
    if (error || relative.empty() || *relative.begin() == "..") return {};
    auto path = root / ".saga" / "shared" / "blocks" / relative;
    path += ".layout.json";
    return path;
}

[[nodiscard]] std::map<std::string, QPoint> LoadStackPositions(const std::filesystem::path& path)
{
    std::map<std::string, QPoint> positions;
    if (path.empty()) return positions;
    QFile file(PathText(path));
    if (!file.open(QIODevice::ReadOnly)) return positions;
    const auto document = QJsonDocument::fromJson(file.readAll());
    const auto root = document.object();
    if (root.value(QStringLiteral("schemaVersion")).toInt() != 1) return positions;
    const auto stacks = root.value(QStringLiteral("stacks")).toObject();
    for (auto stack = stacks.begin(); stack != stacks.end(); ++stack)
    {
        const auto place = stack.value().toObject();
        if (!place.value(QStringLiteral("x")).isDouble() || !place.value(QStringLiteral("y")).isDouble()) continue;
        positions[stack.key().toStdString()] = QPoint(
            std::max(0, place.value(QStringLiteral("x")).toInt()), std::max(0, place.value(QStringLiteral("y")).toInt()));
    }
    return positions;
}

void SaveStackPositions(const std::filesystem::path& path, const std::map<std::string, QPoint>& positions)
{
    if (path.empty()) return;
    std::error_code error;
    if (positions.empty())
    {
        // Tidied up: nothing is pinned, so the file is not needed.
        std::filesystem::remove(path, error);
        return;
    }
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) return;
    QJsonObject stacks;
    for (const auto& [id, place] : positions)
        stacks.insert(QString::fromStdString(id),
            QJsonObject{{QStringLiteral("x"), place.x()}, {QStringLiteral("y"), place.y()}});
    const QJsonObject root{{QStringLiteral("schemaVersion"), 1}, {QStringLiteral("stacks"), stacks}};
    QSaveFile file(PathText(path));
    if (!file.open(QIODevice::WriteOnly)) return;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    (void)file.commit();
}
}

struct CodeBoxPanel::Impl
{
    QWidget* widget = nullptr;
    QWidget* strip = nullptr;
    /// Quick's Blocks page: the header that takes the strip's place.
    QWidget* pageHeader = nullptr;
    QLabel* pageName = nullptr;
    QToolButton* pageBack = nullptr;
    QToolButton* pageSettings = nullptr;
    QToolButton* pageBlocks = nullptr;
    QToolButton* pageViewCode = nullptr;
    std::function<void()> backToScene;
    bool asPage = false;
    /// Blocks first, as in Saga Studio: the blocks with their list always
    /// open beside them, and C# one switch away.
    bool presentedBlocksOnly = false;
    QMargins dockMargins;
    QLabel* identity = nullptr;
    QLabel* state = nullptr;
    /// One tab per C# script of the project; a dot on the tab marks unsaved changes.
    QTabBar* scriptTabs = nullptr;
    /// Blocks | Split | C# on the right of the strip; blocks first shows
    /// only Blocks | C#.
    QWidget* viewSwitch = nullptr;
    QButtonGroup* viewButtons = nullptr;
    /// The view the creator picked last, or the work mode's when it changed.
    std::string chosenView = "code";
    /// High | Mixed | Low: which blocks show. Every mode can show any level;
    /// the mode only picks where it starts. One switch on the strip, one on
    /// Quick's Blocks page.
    QWidget* levelSwitch = nullptr;
    QButtonGroup* levelButtons = nullptr;
    QWidget* pageLevelSwitch = nullptr;
    QButtonGroup* pageLevelButtons = nullptr;
    std::string blockDepth = "mixed";
    std::function<void(const std::string&)> depthChosen;
    /// The same levels under "⋯", where blocks first keeps them.
    QActionGroup* levelActions = nullptr;
    /// Check, Definition, References and Symbols as buttons: Full Control only.
    QWidget* technicalTools = nullptr;
    /// Everything else (and the same tools in the simpler modes) under "⋯".
    QToolButton* moreButton = nullptr;
    QAction* valuesAction = nullptr;
    QAction* saveAction = nullptr;
    QAction* restartAction = nullptr;
    LanguageCodeEditor* editor = nullptr;
    CSharpCodeHighlighter* highlighter = nullptr;
    /// Full Control's Symbols list beside the C#: the file's types and
    /// members with their lines, read from the text as it is.
    QWidget* symbols = nullptr;
    QLineEdit* symbolFilter = nullptr;
    QListWidget* symbolList = nullptr;
    QTimer* symbolTimer = nullptr;
    /// Under the Symbols, the file's source card from the editor design:
    /// what it is, how many objects in the scene run it, Find references.
    QLabel* sourceKind = nullptr;
    QLabel* sourceUsers = nullptr;
    QPushButton* sourceReferences = nullptr;
    std::string sourceType; ///< The file's first type, which Find references looks for.
    std::function<void(const std::string&)> findReferencesOf;
    QListWidget* diagnostics = nullptr;
    QListWidget* languageResults = nullptr;
    QLabel* languageResultTitle = nullptr;
    QPushButton* save = nullptr;
    /// Shown only while the language service is down, so it can be restarted.
    QPushButton* restartService = nullptr;
    /// Code navigation lives in the editor's right-click menu and shortcuts.
    QAction* analyzeAction = nullptr;
    QAction* definitionAction = nullptr;
    QAction* referencesAction = nullptr;
    QAction* symbolsAction = nullptr;
    /// Runs the full check once a saved source has settled.
    QTimer* analysisTimer = nullptr;
    QTimer* recoveryTimer = nullptr;
    std::string analyzedKey;
    bool technical = true;
    QPushButton* recover = nullptr;
    QPushButton* discardRecovery = nullptr;
    QTabWidget* tabs = nullptr;
    QWidget* scriptingTab = nullptr;
    std::string presentedView;
    ReadOnlyBlocksWidget* blocks = nullptr;
    BehaviorBlocksCanvas* blockCanvas = nullptr;
    /// The file that keeps where this script's block stacks sit on the canvas.
    std::filesystem::path blocksLayoutPath;
    std::uint32_t pendingBlockLine = 0;
    std::unique_ptr<BehaviorBlocksController> blocksController;
    QFutureWatcher<BehaviorBlocksProjection>* blocksWatcher = nullptr;
    bool blocksRefreshPending = false;
    bool waitingForBlockPackages = false;
    std::string blocksRequestIdentity;
    EditorDocumentWorkspace* workspace = nullptr;
    UndoRedoStack* journal = nullptr;
    CommandDispatcher* dispatcher = nullptr;
    ScriptAnalysisCoordinator* coordinator = nullptr;
    ScriptProjectionSession* projectionSession = nullptr;
    SagaScriptLanguageServiceSession* languageSession = nullptr;
    std::unique_ptr<ControlledBlockEditController> controlledController;
    SagaScriptLanguageServiceSession::PublicationSubscription languageSubscription =
        SagaScriptLanguageServiceSession::InvalidPublicationSubscription;
    ScriptProjectionSession::ChangeSubscription projectionSubscription =
        ScriptProjectionSession::InvalidChangeSubscription;
    QFutureWatcher<ScriptAnalysisResult>* analysisWatcher = nullptr;
    QFutureWatcher<ControlledProjectionResult>* projectionWatcher = nullptr;
    QTimer* hoverTimer = nullptr;
    QTimer* serviceStateTimer = nullptr;
    QTimer* projectionTimer = nullptr;
    std::shared_ptr<std::atomic_bool> cancellation;
    EditorDocumentWorkspace::ChangeSubscription workspaceSubscription =
        EditorDocumentWorkspace::InvalidChangeSubscription;
    CSharpSourceDocument* document = nullptr;
    /// The selected object's scripts, listed above its blocks.
    std::vector<CSharpSourceDocument*> objectScripts;

    void ShowObjectScripts()
    {
        std::vector<std::string> names;
        int current = -1;
        // A script taken out of the project since is no longer listed.
        if (workspace)
            std::erase_if(objectScripts, [this](CSharpSourceDocument* listed)
            {
                return std::none_of(workspace->Scripts().begin(), workspace->Scripts().end(),
                    [listed](const auto& script) { return script.get() == listed; });
            });
        else objectScripts.clear();
        for (std::size_t index = 0; index < objectScripts.size(); ++index)
        {
            names.push_back(objectScripts[index]->Snapshot().canonicalSourcePath.stem().string());
            if (objectScripts[index] == document) current = static_cast<int>(index);
        }
        // One script needs no list, unless the open C# is not the object's.
        if (names.size() < 2 && current == 0) names.clear();
        blockCanvas->SetObjectScripts(std::move(names), current, [this](std::size_t index)
        {
            if (index >= objectScripts.size() || !workspace) return;
            for (const auto& script : workspace->Scripts())
                if (script.get() == objectScripts[index])
                {
                    AttachDocument(script.get());
                    RefreshWorkspace();
                    ShowObjectScripts();
                    return;
                }
        });
    }
    CSharpSourceDocument::ChangeSubscription documentSubscription =
        CSharpSourceDocument::InvalidChangeSubscription;
    bool synchronizing = false;
    /// True while a key press in the editor is being written to the
    /// document: the editor already shows that text.
    bool editorTyping = false;
    /// The scripts the selector lists, to tell a real change of the list
    /// from a change inside one script.
    std::vector<const CSharpSourceDocument*> listedScripts;
    const CSharpSourceDocument* listedDocument = nullptr;
    bool projectionRefreshPending = false;
    ScriptSourceMutationPort defaultMutationPort;
    IScriptSourceMutationPort* mutationPort = &defaultMutationPort;

    Impl()
    {
        widget = new QWidget();
        auto* layout = new QVBoxLayout(widget);
        layout->setSpacing(0);
        // One thin strip: the scripts as tabs, the state, then the view switch
        // and the "⋯" menu on the right.
        BuildPageHeader(layout);
        strip = new QWidget(widget);
        strip->setObjectName(QStringLiteral("CodeBoxStrip"));
        auto* toolbar = new QHBoxLayout(strip);
        toolbar->setContentsMargins(0, 0, 4, 0);
        toolbar->setSpacing(6);
        // The tabs name the open source, so no second label repeats it.
        identity = new QLabel("No C# source open", widget);
        identity->hide();
        scriptTabs = new QTabBar(strip);
        scriptTabs->setObjectName(QStringLiteral("CodeBoxScriptTabs"));
        scriptTabs->setAccessibleName(QStringLiteral("C# source document"));
        scriptTabs->setDocumentMode(true);
        scriptTabs->setDrawBase(false);
        scriptTabs->setExpanding(false);
        scriptTabs->setUsesScrollButtons(true);
        scriptTabs->setElideMode(Qt::ElideNone);
        state = new QLabel(widget);
        state->setObjectName(QStringLiteral("CodeBoxState"));
        save = new QPushButton("Save", widget);
        save->setObjectName(QStringLiteral("CodeBoxSaveButton"));
        restartService = new QPushButton("Restart code help", widget);
        restartService->setObjectName(QStringLiteral("CodeBoxRestartServiceButton"));
        restartService->setVisible(false);
        recover = new QPushButton("Recover", widget);
        discardRecovery = new QPushButton("Discard recovery", widget);
        recover->setVisible(false);
        discardRecovery->setVisible(false);
        technicalTools = new QWidget(strip);
        technicalTools->setObjectName(QStringLiteral("CodeBoxTechnicalTools"));
        auto* technicalLayout = new QHBoxLayout(technicalTools);
        technicalLayout->setContentsMargins(0, 0, 0, 0);
        technicalLayout->setSpacing(2);
        technicalTools->setVisible(false);
        viewSwitch = new QWidget(strip);
        viewSwitch->setObjectName(QStringLiteral("CodeBoxViewSwitch"));
        viewSwitch->setAccessibleName(QStringLiteral("Code Box view"));
        auto* switchLayout = new QHBoxLayout(viewSwitch);
        switchLayout->setContentsMargins(0, 0, 0, 0);
        switchLayout->setSpacing(0);
        viewButtons = new QButtonGroup(viewSwitch);
        viewButtons->setExclusive(true);
        for (const auto& [name, label] : {std::pair{"blocks", "Blocks"}, std::pair{"split", "Split"},
                 std::pair{"code", "C#"}})
        {
            auto* button = new QToolButton(viewSwitch);
            button->setObjectName(QStringLiteral("CodeBoxView.%1").arg(QString::fromLatin1(name)));
            button->setProperty("view", QString::fromLatin1(name));
            button->setText(QString::fromLatin1(label));
            button->setCheckable(true);
            button->setAutoRaise(true);
            viewButtons->addButton(button);
            switchLayout->addWidget(button);
        }
        moreButton = new QToolButton(strip);
        moreButton->setObjectName(QStringLiteral("CodeBoxMoreButton"));
        moreButton->setAccessibleName(QStringLiteral("More code tools"));
        moreButton->setToolTip(QStringLiteral("More code tools"));
        moreButton->setText(QStringLiteral("\u22EF"));
        moreButton->setAutoRaise(true);
        moreButton->setPopupMode(QToolButton::InstantPopup);
        moreButton->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; }"));
        toolbar->addWidget(scriptTabs); toolbar->addWidget(state);
        toolbar->addStretch(1);
        toolbar->addWidget(recover); toolbar->addWidget(discardRecovery);
        toolbar->addWidget(restartService); toolbar->addWidget(technicalTools); toolbar->addWidget(save);
        levelSwitch = MakeLevelSwitch(strip, QStringLiteral("CodeBoxLevel"), levelButtons);
        toolbar->addWidget(levelSwitch);
        toolbar->addWidget(viewSwitch); toolbar->addWidget(moreButton);
        layout->addWidget(strip);
        tabs = new QTabWidget(widget);
        tabs->setAccessibleName(QStringLiteral("Code Box"));
        // The strip's view switch picks the page; the pages keep their names
        // (C#, Blocks, Values) for tests and screen readers.
        tabs->tabBar()->hide();
        tabs->setDocumentMode(true);
        scriptingTab = new QWidget(tabs);
        auto* scriptingLayout = new QVBoxLayout(scriptingTab);
        scriptingLayout->setContentsMargins(0, 0, 0, 0);
        editor = new LanguageCodeEditor(scriptingTab);
        editor->setObjectName(QStringLiteral("CodeBoxCSharpEditor"));
        editor->setAccessibleName(QStringLiteral("Code Box C# editor"));
        editor->setUndoRedoEnabled(false);
        editor->setLineWrapMode(QPlainTextEdit::NoWrap);
        // The same font and colors as the C# beside the blocks, so Code and
        // Split show one script the same way.
        editor->setFont(CodeFont(13));
        editor->setTabStopDistance(4 * QFontMetricsF(editor->font()).horizontalAdvance(QLatin1Char(' ')));
        highlighter = new CSharpCodeHighlighter(editor->document());
        highlighter->SetDark(editor->palette().color(QPalette::Base).lightness() < 128);
        editor->paletteChanged = [this]
        {
            if (highlighter) highlighter->SetDark(editor->palette().color(QPalette::Base).lightness() < 128);
        };
        auto* codeRow = new QWidget(scriptingTab);
        auto* codeRowLayout = new QHBoxLayout(codeRow);
        codeRowLayout->setContentsMargins(0, 0, 0, 0);
        codeRowLayout->setSpacing(0);
        symbols = new QWidget(codeRow);
        symbols->setObjectName(QStringLiteral("CodeBoxSymbols"));
        symbols->setAccessibleName(QStringLiteral("Symbols"));
        symbols->setAttribute(Qt::WA_StyledBackground, true);
        symbols->setFixedWidth(208);
        auto* symbolsLayout = new QVBoxLayout(symbols);
        symbolsLayout->setContentsMargins(0, 10, 0, 0);
        symbolsLayout->setSpacing(6);
        auto* symbolsTitle = MakeKickerLabel(QStringLiteral("Symbols"), symbols);
        symbolsTitle->setObjectName(QStringLiteral("CodeBoxSymbolsTitle"));
        symbolsTitle->setContentsMargins(12, 0, 12, 0);
        symbolsLayout->addWidget(symbolsTitle);
        symbolFilter = new QLineEdit(symbols);
        symbolFilter->setObjectName(QStringLiteral("CodeBoxSymbolFilter"));
        symbolFilter->setPlaceholderText(QStringLiteral("Go to symbol"));
        symbolFilter->setAccessibleName(QStringLiteral("Go to symbol"));
        symbolFilter->setClearButtonEnabled(true);
        symbolFilter->addAction(MakeEditorIcon(EditorIcon::Search, EditorIconSurface::Theme, EditorIconColor::Mono),
                                QLineEdit::LeadingPosition);
        auto* filterRow = new QHBoxLayout();
        filterRow->setContentsMargins(10, 0, 10, 0);
        filterRow->addWidget(symbolFilter);
        symbolsLayout->addLayout(filterRow);
        symbolList = new QListWidget(symbols);
        symbolList->setObjectName(QStringLiteral("CodeBoxSymbolList"));
        symbolList->setAccessibleName(QStringLiteral("Symbols in this file"));
        symbolList->setItemDelegate(new SymbolRowDelegate(symbolList));
        symbolList->setFrameShape(QFrame::NoFrame);
        symbolList->setMouseTracking(true);
        symbolList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        symbolsLayout->addWidget(symbolList, 1);
        BuildSourceCard(symbolsLayout);
        symbols->setVisible(false);
        codeRowLayout->addWidget(symbols);
        codeRowLayout->addWidget(editor, 1);
        scriptingLayout->addWidget(codeRow, 3);
        // Problems and results take room only when there is something in them,
        // and never more than about three lines: under a short scene the code
        // was left five lines tall. The full list is in Problems.
        diagnostics = new QListWidget(scriptingTab);
        diagnostics->setAccessibleName("SagaScript diagnostics");
        diagnostics->setVisible(false);
        diagnostics->setMaximumHeight(3 * (diagnostics->fontMetrics().height() + 8) +
                                      2 * diagnostics->frameWidth());
        scriptingLayout->addWidget(diagnostics, 0);
        languageResultTitle = new QLabel(QStringLiteral("Language results"), scriptingTab);
        languageResultTitle->setAccessibleName(QStringLiteral("Code Box result type"));
        languageResultTitle->setVisible(false);
        scriptingLayout->addWidget(languageResultTitle);
        languageResults = new QListWidget(scriptingTab);
        languageResults->setAccessibleName(QStringLiteral("Code Box language results"));
        languageResults->setVisible(false);
        scriptingLayout->addWidget(languageResults, 1);
        blocks = new ReadOnlyBlocksWidget(tabs);
        blockCanvas = new BehaviorBlocksCanvas(tabs);
        tabs->addTab(scriptingTab, QStringLiteral("C#"));
        tabs->addTab(blockCanvas, QStringLiteral("Blocks"));
        tabs->addTab(blocks, QStringLiteral("Values"));
        blockCanvas->SetOperationHandler([this](const BehaviorBlockOperation& operation) -> std::string
        {
            if (!blocksController || !document) return "Open a C# behavior first.";
            if (waitingForBlockPackages) return "Refresh packages before editing blocks.";
            QApplication::setOverrideCursor(Qt::WaitCursor);
            auto failure = blocksController->Apply(*document, operation);
            QApplication::restoreOverrideCursor();
            return failure;
        });
        blockCanvas->SetStackPositionsChanged([this](const std::map<std::string, QPoint>& positions)
        { SaveStackPositions(blocksLayoutPath, positions); });
        blockCanvas->SetLineActivated([this](std::uint32_t line)
        {
            if (line == 0) return;
            QTextCursor cursor(editor->document()->findBlockByNumber(static_cast<int>(line) - 1));
            editor->setTextCursor(cursor);
            tabs->setCurrentWidget(scriptingTab);
            editor->setFocus();
        });
        layout->addWidget(tabs, 1);
        QObject::connect(tabs, &QTabWidget::currentChanged, widget, [this](int)
        {
            FitTabsToCurrent();
            CheckViewButton();
            if (tabs->currentWidget() == blockCanvas) GiveBlocksRoom();
        });
        FitTabsToCurrent();
        blocks->SetSourceActivated([this](const VisualBlocks::ProjectionSourceSpan& source)
        {
            if (!document || source.sourcePath.empty()) return;
            const auto current = document->Snapshot().canonicalSourcePath.generic_string();
            if (!current.ends_with(source.sourcePath)) return;
            const auto text = document->Text();
            const auto startByte = std::min<std::size_t>(source.startByte, text.size());
            const auto endByte = std::min<std::size_t>(source.endByte, text.size());
            QTextCursor cursor(editor->document());
            cursor.setPosition(QString::fromUtf8(text.data(), static_cast<qsizetype>(startByte)).size());
            cursor.setPosition(QString::fromUtf8(text.data(), static_cast<qsizetype>(endByte)).size(),
                QTextCursor::KeepAnchor);
            editor->setTextCursor(cursor);
            tabs->setCurrentWidget(scriptingTab);
            editor->setFocus();
        });
        QObject::connect(editor, &QPlainTextEdit::textChanged, [this]
        {
            if (synchronizing || !document || !journal || !mutationPort) return;
            editorTyping = true;
            (void)mutationPort->ReplaceText(
                *document, *journal, editor->toPlainText().toStdString());
            editorTyping = false;
            if (recoveryTimer) recoveryTimer->start();
        });
        editor->completionRequested = [this] { StartLanguageRequest("completion", true); };
        // The list is read again a moment after the typing stops.
        symbolTimer = new QTimer(widget);
        symbolTimer->setSingleShot(true);
        symbolTimer->setInterval(150);
        QObject::connect(symbolTimer, &QTimer::timeout, widget, [this] { ReadSymbols(); });
        QObject::connect(editor, &QPlainTextEdit::textChanged, widget, [this] { symbolTimer->start(); });
        QObject::connect(editor, &QPlainTextEdit::cursorPositionChanged, widget, [this] { FollowCaretInSymbols(); });
        QObject::connect(symbolList, &QListWidget::itemActivated, widget, [this](QListWidgetItem* item) { GoToSymbol(item); });
        QObject::connect(symbolList, &QListWidget::itemClicked, widget, [this](QListWidgetItem* item) { GoToSymbol(item); });
        QObject::connect(symbolFilter, &QLineEdit::textChanged, widget, [this] { FilterSymbols(); });
        QObject::connect(symbolFilter, &QLineEdit::returnPressed, widget, [this]
        {
            for (int row = 0; row < symbolList->count(); ++row)
                if (!symbolList->item(row)->isHidden()) { GoToSymbol(symbolList->item(row)); return; }
        });
        auto* goToSymbol = new QAction(QStringLiteral("Go to Symbol"), widget);
        goToSymbol->setObjectName(QStringLiteral("CodeBoxGoToSymbolAction"));
        goToSymbol->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_T));
        goToSymbol->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        QObject::connect(goToSymbol, &QAction::triggered, widget, [this] { (void)FocusSymbols(); });
        widget->addAction(goToSymbol);
        auto* leaveFilter = new QShortcut(QKeySequence(Qt::Key_Escape), symbolFilter);
        leaveFilter->setContext(Qt::WidgetShortcut);
        QObject::connect(leaveFilter, &QShortcut::activated, widget, [this]
        {
            symbolFilter->clear();
            editor->setFocus();
        });
        const auto makeAction = [this](const char* objectName, const QString& text,
                                       const QKeySequence& keys, const char* command)
        {
            auto* action = new QAction(text, widget);
            action->setObjectName(QString::fromLatin1(objectName));
            if (!keys.isEmpty())
            {
                action->setShortcut(keys);
                action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
            }
            const std::string id = command;
            QObject::connect(action, &QAction::triggered, widget, [this, id]
            { if (dispatcher) (void)dispatcher->Dispatch(id); });
            widget->addAction(action);
            return action;
        };
        definitionAction = makeAction("CodeBoxDefinitionAction", QStringLiteral("Go to Definition"),
            QKeySequence(Qt::Key_F12), "saga.command.script.definition");
        referencesAction = makeAction("CodeBoxReferencesAction", QStringLiteral("Find References"),
            QKeySequence(Qt::SHIFT | Qt::Key_F12), "saga.command.script.references");
        symbolsAction = makeAction("CodeBoxSymbolsAction", QStringLiteral("Go to Symbol in File"),
            QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O), "saga.command.script.symbols");
        analyzeAction = makeAction("CodeBoxAnalyzeAction", QStringLiteral("Check Code Now"),
            QKeySequence(), "saga.command.script.analyze");
        for (auto* action : {analyzeAction, definitionAction, referencesAction, symbolsAction})
        {
            auto* button = new QToolButton(technicalTools);
            button->setDefaultAction(action);
            button->setAutoRaise(true);
            technicalTools->layout()->addWidget(button);
        }
        valuesAction = new QAction(QStringLiteral("Show Values"), widget);
        valuesAction->setObjectName(QStringLiteral("CodeBoxValuesAction"));
        QObject::connect(valuesAction, &QAction::triggered, widget, [this] { tabs->setCurrentWidget(blocks); });
        saveAction = new QAction(QStringLiteral("Save"), widget);
        saveAction->setObjectName(QStringLiteral("CodeBoxSaveAction"));
        QObject::connect(saveAction, &QAction::triggered, widget, [this]
        { if (dispatcher) (void)dispatcher->Dispatch("saga.command.file.save"); });
        restartAction = new QAction(QStringLiteral("Restart Code Help"), widget);
        restartAction->setObjectName(QStringLiteral("CodeBoxRestartAction"));
        QObject::connect(restartAction, &QAction::triggered, widget, [this]
        { if (dispatcher) (void)dispatcher->Dispatch("saga.command.script.restart_language_service"); });
        auto* more = new QMenu(moreButton);
        more->addAction(analyzeAction);
        more->addAction(definitionAction);
        more->addAction(referencesAction);
        more->addAction(symbolsAction);
        more->addSeparator();
        auto* detail = more->addMenu(QStringLiteral("Block Detail"));
        detail->setObjectName(QStringLiteral("CodeBoxLevelMenu"));
        levelActions = new QActionGroup(detail);
        levelActions->setExclusive(true);
        for (const auto& [depth, label] : {std::pair{"high", "High: plain sentences"},
                 std::pair{"mixed", "Mixed: sentences and engine blocks"},
                 std::pair{"low", "Low: the exact engine calls"}})
        {
            auto* action = detail->addAction(QString::fromLatin1(label));
            action->setObjectName(QStringLiteral("CodeBoxMenuLevel.%1").arg(QString::fromLatin1(depth)));
            action->setProperty("depth", QString::fromLatin1(depth));
            action->setCheckable(true);
            levelActions->addAction(action);
        }
        QObject::connect(levelActions, &QActionGroup::triggered, widget, [this](QAction* action)
        {
            const std::string depth = action->property("depth").toString().toStdString();
            ShowDepth(depth);
            if (depthChosen) depthChosen(depth);
        });
        more->addAction(valuesAction);
        more->addSeparator();
        more->addAction(saveAction);
        more->addAction(restartAction);
        moreButton->setMenu(more);
        QObject::connect(viewButtons, &QButtonGroup::buttonClicked, widget, [this](QAbstractButton* button)
        {
            chosenView = button->property("view").toString().toStdString();
            ShowView(chosenView);
        });
        editor->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(editor, &QWidget::customContextMenuRequested, editor,
            [this](const QPoint& at)
        {
            // Navigation starts from the word that was clicked.
            const QTextCursor clicked = editor->cursorForPosition(at);
            if (!editor->textCursor().hasSelection()) editor->setTextCursor(clicked);
            std::unique_ptr<QMenu> menu(editor->createStandardContextMenu());
            const auto first = menu->actions().isEmpty() ? nullptr : menu->actions().front();
            menu->insertAction(first, definitionAction);
            menu->insertAction(first, referencesAction);
            menu->insertAction(first, symbolsAction);
            menu->insertSeparator(first);
            menu->addSeparator();
            menu->addAction(analyzeAction);
            menu->exec(editor->viewport()->mapToGlobal(at));
        });
        analysisTimer = new QTimer(widget);
        analysisTimer->setSingleShot(true);
        analysisTimer->setInterval(600);
        QObject::connect(analysisTimer, &QTimer::timeout, widget, [this] { AnalyzeIfSettled(); });
        // Typing writes the recovery journal at most once a second; a short
        // pause writes the last keys too, so a crash loses at most that pause.
        recoveryTimer = new QTimer(widget);
        recoveryTimer->setSingleShot(true);
        recoveryTimer->setInterval(TextDocument::RecoveryWriteInterval);
        QObject::connect(recoveryTimer, &QTimer::timeout, widget, [this] { FlushRecovery(); });
        auto* restartShortcut = new QShortcut(
            QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_R), widget);
        restartShortcut->setContext(Qt::WidgetWithChildrenShortcut);
        QObject::connect(restartShortcut, &QShortcut::activated, [this]
        { if (dispatcher) (void)dispatcher->Dispatch(
            "saga.command.script.restart_language_service"); });
        hoverTimer = new QTimer(widget);
        hoverTimer->setSingleShot(true);
        hoverTimer->setInterval(500);
        QObject::connect(editor, &QPlainTextEdit::cursorPositionChanged, [this]
        { hoverTimer->start(); });
        QObject::connect(hoverTimer, &QTimer::timeout, [this]
        { StartLanguageRequest("hover", true); });
        serviceStateTimer = new QTimer(widget);
        serviceStateTimer->setInterval(250);
        QObject::connect(serviceStateTimer, &QTimer::timeout, [this]
        {
            if (!languageSession) return;
            const auto serviceState = languageSession->State();
            restartService->setVisible(serviceState == LanguageServiceState::Recovering ||
                                       serviceState == LanguageServiceState::Unavailable);
            switch (serviceState)
            {
            case LanguageServiceState::Starting: SetState(QStringLiteral("Language service starting")); break;
            case LanguageServiceState::Recovering: SetState(QStringLiteral("Language service recovering")); break;
            case LanguageServiceState::Unavailable: SetState(QStringLiteral("Language service unavailable")); break;
            default:
                if (projectionRefreshPending) StartControlledProjection();
                if (blocksRefreshPending) StartBlocksProjection();
                break;
            }
        });
        serviceStateTimer->start();
        projectionTimer = new QTimer(widget);
        projectionTimer->setSingleShot(true);
        projectionTimer->setInterval(100);
        QObject::connect(projectionTimer, &QTimer::timeout, [this]
        { StartControlledProjection(); });
        QObject::connect(scriptTabs, &QTabBar::currentChanged, [this](int index)
        {
            if (synchronizing || !workspace || index < 0 ||
                static_cast<std::size_t>(index) >= workspace->Scripts().size()) return;
            AttachDocument(workspace->Scripts()[static_cast<std::size_t>(index)].get());
            RefreshText();
        });
        QObject::connect(save, &QPushButton::clicked, [this]
        { if (dispatcher) (void)dispatcher->Dispatch("saga.command.file.save"); });
        QObject::connect(restartService, &QPushButton::clicked, [this]
        { if (dispatcher) (void)dispatcher->Dispatch(
            "saga.command.script.restart_language_service"); });
        QObject::connect(recover, &QPushButton::clicked, [this]
        { if (document) (void)document->RecoverAsDirtyBuffer(); });
        QObject::connect(discardRecovery, &QPushButton::clicked, [this]
        { if (document) (void)document->DiscardRecovery(); });
        analysisWatcher = new QFutureWatcher<ScriptAnalysisResult>(widget);
        blocksWatcher = new QFutureWatcher<BehaviorBlocksProjection>(widget);
        QObject::connect(blocksWatcher, &QFutureWatcher<BehaviorBlocksProjection>::finished, widget, [this]
        {
            auto result = blocksWatcher->result();
            if (waitingForBlockPackages) return;
            const bool current = document && languageSession &&
                blocksRequestIdentity == languageSession->Snapshot().projectSnapshotIdentity &&
                result.documentId == document->Snapshot().documentId &&
                result.documentVersion == document->Snapshot().inMemoryRevision &&
                (!result.Succeeded() || result.sourceHash == HashDocumentBytes(document->Text()));
            if (current)
            {
                const auto layoutPath =
                    BlocksLayoutPath(workspace, document->Snapshot().canonicalSourcePath);
                if (layoutPath != blocksLayoutPath)
                {
                    // Another script: its stacks go back where they were left.
                    blocksLayoutPath = layoutPath;
                    blockCanvas->SetStackPositions(LoadStackPositions(layoutPath));
                }
                blockCanvas->SetSource(QString::fromStdString(
                    document->Snapshot().canonicalSourcePath.filename().generic_string()),
                    QString::fromStdString(document->Text()));
                blockCanvas->Present(std::move(result));
                if (pendingBlockLine != 0)
                    blockCanvas->SelectAtLine(static_cast<int>(std::exchange(pendingBlockLine, 0)));
            }
            else blocksRefreshPending = true;
            if (blocksRefreshPending) StartBlocksProjection();
        });
        projectionWatcher = new QFutureWatcher<ControlledProjectionResult>(widget);
        QObject::connect(projectionWatcher,
            &QFutureWatcher<ControlledProjectionResult>::finished, widget, [this]
        {
            const auto result = projectionWatcher->result();
            if (document && result.documentId == document->Snapshot().documentId &&
                result.documentVersion == document->Snapshot().inMemoryRevision &&
                result.sourceHash == HashDocumentBytes(document->Text()) && projectionSession)
            {
                if (!result.Succeeded())
                    blocks->SetStatus(QString::fromStdString(result.diagnostic));
                else
                    (void)projectionSession->PublishUnsaved(result.documentVersion,
                        result.sourceHash, result.projection);
            }
            if (document && document->Snapshot().dirty &&
                (result.documentId != document->Snapshot().documentId ||
                    result.documentVersion != document->Snapshot().inMemoryRevision))
                projectionRefreshPending = true;
            if (projectionRefreshPending) projectionTimer->start();
        });
        QObject::connect(analysisWatcher, &QFutureWatcher<ScriptAnalysisResult>::finished,
            widget, [this]
        {
            const auto result = analysisWatcher->result();
            diagnostics->clear();
            for (const auto& diagnostic : result.diagnostics)
            {
                QString text = QString::fromStdString(diagnostic.code + ": " + diagnostic.message);
                if (!diagnostic.path.empty())
                    text += QStringLiteral(" [") +
                        QString::fromStdString(diagnostic.path.generic_string()) + QStringLiteral("]");
                diagnostics->addItem(text);
            }
            ShowResultLists();
            SetState(result.passed ? QStringLiteral("Analysis passed") :
                result.cancelled ? QStringLiteral("Analysis cancelled") :
                result.stale ? QStringLiteral("Stale result rejected") :
                QStringLiteral("Analysis failed"));
            ScriptProjectionSnapshot snapshot;
            snapshot.state = result.passed ? ScriptProjectionState::Current :
                result.cancelled ? ScriptProjectionState::Cancelled :
                result.stale ? ScriptProjectionState::Stale : ScriptProjectionState::Failed;
            snapshot.projection = result.projection;
            if (!result.diagnostics.empty())
                snapshot.diagnostic = result.diagnostics.front().code + ": " +
                    result.diagnostics.front().message;
            blocks->PresentSnapshot(snapshot);
            analyzeAction->setEnabled(document != nullptr);
            cancellation.reset();
        });
    }

    // Blocks need room to read. A docked Code box that is shorter than a few
    // rows of blocks grows when the Blocks tab opens; a floating one is the
    // user's size and stays as it is.
    void BuildPageHeader(QVBoxLayout* layout)
    {
        pageHeader = new QWidget(widget);
        pageHeader->setObjectName(QStringLiteral("CodeBoxPageHeader"));
        auto* column = new QVBoxLayout(pageHeader);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(0);
        auto* row = new QHBoxLayout;
        row->setContentsMargins(10, 6, 12, 0);
        row->setSpacing(12);
        pageBack = new QToolButton(pageHeader);
        pageBack->setObjectName(QStringLiteral("CodeBoxBackToScene"));
        pageBack->setText(QStringLiteral("Back to scene"));
        pageBack->setToolTip(QStringLiteral("Show the scene again"));
        pageBack->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        pageBack->setAutoRaise(true);
        BindThemedIcon(pageBack, [button = pageBack](const QIcon& icon) { button->setIcon(icon); },
                       EditorIcon::Visible, EditorIconSurface::Theme, EditorIconColor::Mono);
        row->addWidget(pageBack);
        auto* divider = new QFrame(pageHeader);
        SetStyleRole(divider, "kitDivider");
        divider->setFixedSize(1, 18);
        row->addWidget(divider);
        auto* icon = new QLabel(pageHeader);
        icon->setPixmap(MakeEditorIcon(EditorIcon::BlockBehavior, EditorIconSurface::Theme,
                                       EditorIconColor::Category, 24).pixmap(24, 24));
        row->addWidget(icon);
        pageName = new QLabel(pageHeader);
        pageName->setObjectName(QStringLiteral("CodeBoxPageName"));
        SetStyleRole(pageName, "pageTitle");
        row->addWidget(pageName);
        row->addSpacing(24);
        pageSettings = new QToolButton(pageHeader);
        pageSettings->setObjectName(QStringLiteral("CodeBoxPageSettings"));
        pageSettings->setText(QStringLiteral("Settings"));
        pageSettings->setToolTip(QStringLiteral("Back to the scene, with this object's settings"));
        SetButtonKind(pageSettings, "inspectorTab");
        row->addWidget(pageSettings);
        pageBlocks = new QToolButton(pageHeader);
        pageBlocks->setObjectName(QStringLiteral("CodeBoxPageBlocks"));
        pageBlocks->setText(QStringLiteral("Blocks"));
        pageBlocks->setCheckable(true);
        pageBlocks->setChecked(true);
        pageBlocks->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        SetButtonKind(pageBlocks, "inspectorTab");
        BindThemedIcon(pageBlocks, [button = pageBlocks](const QIcon& icon) { button->setIcon(icon); },
                       EditorIcon::BlockBehavior, EditorIconSurface::Theme, EditorIconColor::Category);
        row->addWidget(pageBlocks);
        row->addStretch(1);
        pageLevelSwitch = MakeLevelSwitch(pageHeader, QStringLiteral("CodeBoxPageLevel"), pageLevelButtons);
        row->addWidget(pageLevelSwitch, 0, Qt::AlignVCenter);
        row->addSpacing(12);
        pageViewCode = new QToolButton(pageHeader);
        pageViewCode->setObjectName(QStringLiteral("CodeBoxViewRelatedCode"));
        pageViewCode->setText(QStringLiteral("View related code"));
        pageViewCode->setToolTip(QStringLiteral("Show the C# these blocks write beside them"));
        pageViewCode->setCheckable(true);
        pageViewCode->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        BindThemedIcon(pageViewCode, [button = pageViewCode](const QIcon& icon) { button->setIcon(icon); },
                       EditorIcon::ScriptCSharp, EditorIconSurface::Theme, EditorIconColor::Category);
        row->addWidget(pageViewCode, 0, Qt::AlignVCenter);
        column->addLayout(row);
        auto* rule = new QFrame(pageHeader);
        SetStyleRole(rule, "inspectorRule");
        rule->setFixedHeight(1);
        column->addWidget(rule);
        pageHeader->setVisible(false);
        layout->addWidget(pageHeader);
        const auto back = [this] { if (backToScene) backToScene(); };
        QObject::connect(pageBack, &QToolButton::clicked, widget, back);
        QObject::connect(pageSettings, &QToolButton::clicked, widget, back);
        // Blocks is the page itself; pressing it again keeps it chosen.
        QObject::connect(pageBlocks, &QToolButton::clicked, widget, [this] { pageBlocks->setChecked(true); });
        QObject::connect(pageViewCode, &QToolButton::toggled, widget, [this](bool shown)
        {
            blockCanvas->SetCodePlacement(shown ? BlockCodePlacement::Beside : BlockCodePlacement::Hidden);
            pageViewCode->setText(shown ? QStringLiteral("Hide code") : QStringLiteral("View related code"));
        });
    }

    /// High, Mixed and Low as one row of buttons; a press shows that level
    /// at once and keeps it for this work mode.
    QWidget* MakeLevelSwitch(QWidget* parent, const QString& objectName, QButtonGroup*& group)
    {
        auto* box = new QWidget(parent);
        box->setObjectName(objectName);
        box->setAccessibleName(QStringLiteral("Block level"));
        auto* row = new QHBoxLayout(box);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(0);
        group = new QButtonGroup(box);
        group->setExclusive(true);
        for (const auto& [depth, label, tip] : {
                 std::tuple{"high", "High", "Blocks in plain sentences"},
                 std::tuple{"mixed", "Mixed", "Plain sentences, with the exact engine blocks beside them"},
                 std::tuple{"low", "Low", "The exact engine calls, the same C# one level down"}})
        {
            auto* button = new QToolButton(box);
            button->setObjectName(QStringLiteral("%1.%2").arg(objectName, QString::fromLatin1(depth)));
            button->setProperty("depth", QString::fromLatin1(depth));
            button->setText(QString::fromLatin1(label));
            button->setToolTip(QString::fromLatin1(tip));
            button->setCheckable(true);
            button->setAutoRaise(true);
            group->addButton(button);
            row->addWidget(button);
        }
        QObject::connect(group, &QButtonGroup::buttonClicked, box, [this](QAbstractButton* button)
        {
            const std::string depth = button->property("depth").toString().toStdString();
            ShowDepth(depth);
            // The level is a personal choice for this mode, never a change to the script.
            if (depthChosen) depthChosen(depth);
        });
        return box;
    }

    void ShowDepth(const std::string& depth)
    {
        blockDepth = depth;
        blockCanvas->SetDepth(depth == "high" ? BlockDepth::High
                              : depth == "low" ? BlockDepth::Low
                                               : BlockDepth::Mixed);
        for (QButtonGroup* group : {levelButtons, pageLevelButtons})
        {
            if (!group) continue;
            const QSignalBlocker blocker(group);
            for (auto* button : group->buttons())
                button->setChecked(button->property("depth").toString().toStdString() == depth);
        }
        if (levelActions)
        {
            const QSignalBlocker blocker(levelActions);
            for (QAction* action : levelActions->actions())
                action->setChecked(action->property("depth").toString().toStdString() == depth);
        }
    }

    void PresentAsPage(const std::string& objectName, std::function<void()> back)
    {
        backToScene = std::move(back);
        pageName->setText(QString::fromStdString(objectName));
        if (asPage) return;
        asPage = true;
        // The page runs edge to edge under the toolbar.
        dockMargins = widget->layout()->contentsMargins();
        widget->layout()->setContentsMargins(0, 0, 0, 0);
        strip->setVisible(false);
        pageHeader->setVisible(true);
        {
            const QSignalBlocker blocker(pageViewCode);
            pageViewCode->setChecked(false);
            pageViewCode->setText(QStringLiteral("View related code"));
        }
        blockCanvas->SetPaletteSideList(true);
        ShowView("blocks");
    }

    void PresentInDock()
    {
        if (!asPage) return;
        asPage = false;
        backToScene = nullptr;
        widget->layout()->setContentsMargins(dockMargins);
        pageHeader->setVisible(false);
        strip->setVisible(true);
        blockCanvas->SetPaletteSideList(presentedBlocksOnly);
        ShowView(PresentedView());
    }

    /// The view to show: blocks first never opens on Split.
    [[nodiscard]] std::string PresentedView() const
    {
        return presentedBlocksOnly && chosenView == "split" ? std::string("blocks") : chosenView;
    }

    void PresentWorkMode(const std::string& view, const std::string& blockDepth,
                         bool technicalDetails)
    {
        technical = technicalDetails;
        // Saving is automatic in the simpler modes; Ctrl+S still saves.
        save->setVisible(technicalDetails);
        // Blocks first, as in Saga Studio: the blocks with their list always
        // open beside them, and their C# one switch away. Split, the values
        // and the block level on the strip stay Full Control's.
        const bool blocksOnly = view == "blocks" && !technicalDetails;
        presentedBlocksOnly = blocksOnly;
        tabs->setTabVisible(tabs->indexOf(blocks), !blocksOnly);
        for (auto* button : viewButtons->buttons())
            if (button->property("view").toString() == QLatin1String("split"))
                button->setVisible(!blocksOnly);
        valuesAction->setVisible(!blocksOnly);
        if (!asPage) blockCanvas->SetPaletteSideList(blocksOnly);
        // Full Control keeps the code tools on the strip; the simpler modes
        // find them under "⋯" and in the editor's right-click menu.
        technicalTools->setVisible(technicalDetails);
        saveAction->setVisible(!technicalDetails);
        if (!stateText.isEmpty()) SetState(stateText);
        ShowSymbolColumn();
        ShowDepth(blockDepth);
        // The view follows a new work mode only, so a view the creator picked stays.
        if (view != presentedView)
        {
            presentedView = view;
            chosenView = view == "blocks" || view == "split" ? view : std::string("code");
        }
        // The Blocks page stays on its blocks, with its code shown as the creator left it.
        if (asPage) return;
        ShowView(PresentedView());
    }

    /// Full Control shows the Symbols list beside an open script's C#.
    void ShowSymbolColumn()
    {
        const bool shown = technical && document != nullptr;
        const bool appearing = shown && symbols->isHidden();
        symbols->setHidden(!shown);
        // Typing reads the list again through the timer.
        if (appearing || (shown && symbolList->count() == 0)) ReadSymbols();
    }

    void BuildSourceCard(QVBoxLayout* column)
    {
        auto* card = new QWidget(symbols);
        card->setObjectName(QStringLiteral("CodeBoxSource"));
        card->setAttribute(Qt::WA_StyledBackground, true);
        auto* rows = new QVBoxLayout(card);
        rows->setContentsMargins(12, 10, 12, 12);
        rows->setSpacing(4);
        rows->addWidget(MakeKickerLabel(QStringLiteral("Source"), card));
        sourceKind = new QLabel(QStringLiteral("C#  /  Project"), card);
        sourceKind->setObjectName(QStringLiteral("CodeBoxSourceKind"));
        rows->addWidget(sourceKind);
        sourceUsers = new QLabel(card);
        sourceUsers->setObjectName(QStringLiteral("CodeBoxSourceUsers"));
        SetStyleRole(sourceUsers, "muted");
        sourceUsers->setWordWrap(true);
        rows->addWidget(sourceUsers);
        rows->addSpacing(4);
        sourceReferences = new QPushButton(QStringLiteral("Find references"), card);
        sourceReferences->setObjectName(QStringLiteral("CodeBoxSourceFindReferences"));
        sourceReferences->setIcon(MakeEditorIcon(EditorIcon::Search, EditorIconSurface::Theme, EditorIconColor::Mono));
        rows->addWidget(sourceReferences);
        column->addWidget(card);
        QObject::connect(sourceReferences, &QPushButton::clicked, card, [this]
        { if (findReferencesOf && !sourceType.empty()) findReferencesOf(sourceType); });
    }

    /// The objects in the open scene that run this file, by name.
    [[nodiscard]] QStringList ObjectsRunningScript() const
    {
        QStringList names;
        const auto* scene = workspace ? workspace->ActiveScene() : nullptr;
        if (!scene || !document) return names;
        const auto ids = BehaviorIdsOfScript(editor->toPlainText().toStdString(),
                                             document->Snapshot().canonicalSourcePath.stem().string());
        for (const auto& entity : scene->Entities())
            for (const auto& component : entity.components)
            {
                if (component.type != "BehaviorAttachment") continue;
                const auto moduleId = QJsonDocument::fromJson(QByteArray::fromStdString(component.canonicalProperties))
                                          .object().value(QStringLiteral("behaviorModuleId")).toString().toStdString();
                if (std::find(ids.begin(), ids.end(), moduleId) == ids.end()) continue;
                names << QString::fromStdString(entity.name.empty() ? entity.entityId : entity.name);
                break;
            }
        return names;
    }

    void ShowSource(const std::vector<CSharpSymbol>& outline)
    {
        sourceType.clear();
        for (const auto& symbol : outline)
            if (symbol.kind == CSharpSymbolKind::Type)
            {
                sourceType = symbol.name;
                break;
            }
        sourceReferences->setEnabled(!sourceType.empty());
        const auto names = ObjectsRunningScript();
        const bool scene = workspace && workspace->ActiveScene();
        sourceUsers->setText(!scene ? QStringLiteral("Open a scene to see which objects run it.")
                             : names.isEmpty() ? QStringLiteral("No object in this scene runs it.")
                             : names.size() == 1 ? QStringLiteral("Attached to 1 object")
                                                 : QStringLiteral("Attached to %1 objects").arg(names.size()));
        sourceUsers->setToolTip(names.join('\n'));
    }

    void ReadSymbols()
    {
        if (!technical || !document) { symbolList->clear(); return; }
        const auto outline = ReadCSharpOutline(editor->toPlainText().toStdString());
        ShowSource(outline);
        const QSignalBlocker blocker(symbolList);
        symbolList->clear();
        for (const auto& symbol : outline)
        {
            auto* item = new QListWidgetItem(QString::fromStdString(symbol.label), symbolList);
            item->setData(SymbolRowDelegate::kLineRole, static_cast<int>(symbol.line));
            item->setData(SymbolRowDelegate::kDepthRole, static_cast<int>(symbol.depth));
            item->setData(SymbolRowDelegate::kTypeRole, symbol.kind == CSharpSymbolKind::Type);
            item->setToolTip(QStringLiteral("%1, line %2").arg(QString::fromStdString(symbol.label)).arg(symbol.line));
        }
        FilterSymbols();
        FollowCaretInSymbols();
    }

    void FilterSymbols()
    {
        const auto words = symbolFilter->text().trimmed();
        for (int row = 0; row < symbolList->count(); ++row)
        {
            auto* item = symbolList->item(row);
            item->setHidden(!words.isEmpty() && !item->text().contains(words, Qt::CaseInsensitive));
        }
    }

    /// The row of the member the caret is in stays chosen.
    void FollowCaretInSymbols()
    {
        if (symbols->isHidden() || symbolList->hasFocus()) return;
        const int line = editor->textCursor().blockNumber() + 1;
        QListWidgetItem* here = nullptr;
        for (int row = 0; row < symbolList->count(); ++row)
        {
            auto* item = symbolList->item(row);
            if (item->data(SymbolRowDelegate::kLineRole).toInt() > line) break;
            here = item;
        }
        const QSignalBlocker blocker(symbolList);
        if (here) symbolList->setCurrentItem(here);
        else symbolList->clearSelection();
    }

    void GoToSymbol(QListWidgetItem* item)
    {
        if (!item) return;
        const int line = item->data(SymbolRowDelegate::kLineRole).toInt();
        const auto block = editor->document()->findBlockByNumber(line - 1);
        if (!block.isValid()) return;
        QTextCursor cursor(block);
        // At the name, not the start of the line.
        const auto name = item->text().section(QLatin1Char('('), 0, 0);
        if (const auto at = block.text().indexOf(QRegularExpression(
                QStringLiteral("\\b%1\\b").arg(QRegularExpression::escape(name)))); at >= 0)
            cursor.setPosition(block.position() + at);
        editor->setTextCursor(cursor);
        editor->centerCursor();
        tabs->setCurrentWidget(scriptingTab);
        CheckViewButton();
        editor->setFocus();
    }

    /// Puts the keyboard in the Symbols list's filter. False when the list
    /// is not shown.
    bool FocusSymbols()
    {
        if (!technical || !document) return false;
        tabs->setCurrentWidget(scriptingTab);
        CheckViewButton();
        ShowSymbolColumn();
        symbolFilter->setFocus();
        symbolFilter->selectAll();
        return true;
    }

    /// Blocks: the blocks alone. Split: the blocks with their C# beside them.
    /// Code: the C# editor.
    void ShowView(const std::string& view)
    {
        // Blocks first keeps the level under "⋯", so the strip stays short.
        if (levelSwitch) levelSwitch->setVisible(view != "code" && technical);
        if (view == "code")
        {
            tabs->setCurrentWidget(scriptingTab);
        }
        else
        {
            blockCanvas->SetCodePlacement(view == "split" ? BlockCodePlacement::Beside : BlockCodePlacement::Hidden);
            tabs->setCurrentWidget(blockCanvas);
        }
        CheckViewButton();
    }

    /// Keeps the switch on the page that shows, also when a page opens some
    /// other way (a block's "Show in C#", the Values item).
    void CheckViewButton()
    {
        if (!viewButtons) return;
        QString view;
        if (tabs->currentWidget() == scriptingTab) view = QStringLiteral("code");
        else if (tabs->currentWidget() == blockCanvas)
            view = QString::fromStdString(chosenView == "split" ? chosenView : std::string("blocks"));
        const QSignalBlocker blocker(viewButtons);
        viewButtons->setExclusive(false);
        for (auto* button : viewButtons->buttons()) button->setChecked(button->property("view").toString() == view);
        viewButtons->setExclusive(true);
    }

    /// Only the open tab sets how small the Code Box may get, so the C#
    /// editor does not keep the scene short for the blocks it is not showing.
    void FitTabsToCurrent()
    {
        for (int index = 0; index < tabs->count(); ++index)
        {
            QWidget* page = tabs->widget(index);
            const bool open = page == tabs->currentWidget();
            page->setSizePolicy(open ? QSizePolicy::Preferred : QSizePolicy::Ignored,
                                open ? QSizePolicy::Preferred : QSizePolicy::Ignored);
        }
        tabs->updateGeometry();
    }

    void GiveBlocksRoom()
    {
        QDockWidget* dock = nullptr;
        for (auto* up = widget->parentWidget(); up && !dock; up = up->parentWidget())
            dock = qobject_cast<QDockWidget*>(up);
        if (!dock || dock->isFloating()) return;
        auto* window = qobject_cast<QMainWindow*>(dock->parentWidget());
        if (!window) return;
        const auto area = window->dockWidgetArea(dock);
        const bool vertical = area == Qt::BottomDockWidgetArea || area == Qt::TopDockWidgetArea;
        const int have = vertical ? dock->height() : dock->width();
        const int whole = vertical ? window->height() : window->width();
        const int want = std::min(vertical ? 480 : 760, whole * 3 / 5);
        if (have >= want) return;
        window->resizeDocks({dock}, {want}, vertical ? Qt::Vertical : Qt::Horizontal);
    }

    void DetachDocument()
    {
        if (document && documentSubscription != CSharpSourceDocument::InvalidChangeSubscription)
            document->UnsubscribeChanges(documentSubscription);
        documentSubscription = CSharpSourceDocument::InvalidChangeSubscription;
        document = nullptr;
        blocks->SetControlledEditing(controlledController.get(), nullptr);
    }

    void AttachDocument(CSharpSourceDocument* next)
    {
        DetachDocument(); document = next;
        if (document)
            documentSubscription = document->SubscribeChanges([this] { RefreshText(); });
        blocks->SetControlledEditing(controlledController.get(), document);
    }

    void RefreshControlledController()
    {
        if (projectionWatcher && projectionWatcher->isRunning())
            projectionWatcher->waitForFinished();
        controlledController.reset();
        if (languageSession && journal)
            controlledController = std::make_unique<ControlledBlockEditController>(
                *languageSession, *journal);
        blocks->SetControlledEditing(controlledController.get(), document);
        if (blocksWatcher && blocksWatcher->isRunning()) blocksWatcher->waitForFinished();
        blocksController.reset();
        if (languageSession && journal)
            blocksController = std::make_unique<BehaviorBlocksController>(*languageSession, *journal);
    }

    void RefreshBlockPackages(const ScriptProjectionSnapshot& snapshot)
    {
        if (!document || !languageSession) return;
        if (snapshot.state == ScriptProjectionState::PackageGenerationChanged)
        {
            waitingForBlockPackages = true;
            blocksRefreshPending = false;
            blockCanvas->Present({.diagnostic = "Updating blocks. If this fails, retry in Packages."});
            return;
        }
        // Package refresh starts saved-source analysis after publishing the
        // generation. Its revision belongs to the workspace, not this buffer.
        if (snapshot.state != ScriptProjectionState::Analyzing ||
            snapshot.identity.packageGenerationId.empty()) return;
        languageSession->Refresh();
        const auto& active = languageSession->Snapshot();
        waitingForBlockPackages =
            active.packageGenerationId != snapshot.identity.packageGenerationId ||
            active.packageGeneration != snapshot.identity.packageGenerationHash;
        if (waitingForBlockPackages)
        {
            blockCanvas->Present({.diagnostic = "Refresh packages to load the current blocks."});
            return;
        }
        StartBlocksProjection();
    }

    void StartBlocksProjection()
    {
        if (waitingForBlockPackages) return;
        if (!blocksController || !document || blocksWatcher->isRunning() ||
            languageSession->State() != LanguageServiceState::Ready)
        {
            blocksRefreshPending = blocksController && document;
            return;
        }
        blocksRefreshPending = false;
        blocksRequestIdentity = languageSession->Snapshot().projectSnapshotIdentity;
        auto* controller = blocksController.get();
        auto source = document->Snapshot();
        auto sourceText = document->Text();
        blocksWatcher->setFuture(QtConcurrent::run(
            [controller, source = std::move(source), sourceText = std::move(sourceText)]() mutable
            {
                auto projection = controller->Project(source, std::move(sourceText));
                // A refused projection still names the document it was for.
                projection.documentId = source.documentId;
                projection.documentVersion = source.inMemoryRevision;
                return projection;
            }));
    }

    void RefreshText()
    {
        synchronizing = true;
        if (!document)
        {
            waitingForBlockPackages = false;
            identity->setText("No C# source open"); SetState(QString()); editor->clear(); editor->setEnabled(false);
            ShowSymbolColumn();
            highlighter->ClearSemantic();
            recover->setVisible(false); discardRecovery->setVisible(false);
            ScriptProjectionSnapshot snapshot;
            snapshot.state = ScriptProjectionState::NoDocument;
            blocks->PresentSnapshot(snapshot);
            blockCanvas->Present({.diagnostic = "Open a C# behavior to see its blocks."});
            if (projectionSession) projectionSession->NoDocument();
        }
        else
        {
            identity->setText(QString::fromStdString(document->Snapshot().canonicalSourcePath.filename().string()));
            ShowSymbolColumn();
            SetState(document->Snapshot().dirty ? QStringLiteral("Modified") : QStringLiteral("Saved"));
            MarkUnsavedTabs();
            const auto recovery = document->Recovery().status;
            const auto canRecover = recovery == DocumentRecoveryStatus::Recoverable &&
                !document->Snapshot().dirty;
            recover->setVisible(canRecover);
            discardRecovery->setVisible(recovery != DocumentRecoveryStatus::None &&
                !document->Snapshot().dirty);
            if (recovery == DocumentRecoveryStatus::StaleBase)
                SetState(QStringLiteral("Stale recovery requires discard"));
            else if (recovery == DocumentRecoveryStatus::Invalid)
                SetState(QStringLiteral("Invalid recovery requires discard"));
            const auto revision = document->Snapshot().inMemoryRevision;
            const auto sourceHash = HashDocumentBytes(document->Text());
            if (document->Snapshot().dirty)
            {
                ScriptProjectionSnapshot snapshot;
                snapshot.state = ScriptProjectionState::DirtyNeedsSave;
                blocks->PresentSnapshot(snapshot);
            }
            if (languageSession) languageSession->Refresh();
            if (projectionSession) projectionSession->Dirty(revision, sourceHash);
            StartBlocksProjection();
            if (controlledController)
            {
                projectionRefreshPending = true;
                if (!projectionWatcher->isRunning() && languageSession &&
                    languageSession->State() == LanguageServiceState::Ready)
                    StartControlledProjection();
                else
                    projectionTimer->start();
            }
            // Reloading the whole script repaints every line and loses the
            // editor's own undo, so it happens only when the text changed
            // somewhere else, such as Undo, the blocks or another file.
            const auto text = QString::fromStdString(document->Text());
            if (editorTyping || editor->toPlainText() == text)
            {
                highlighter->ForgetSemantic();
            }
            else
            {
                highlighter->ClearSemantic();
                const auto cursor = editor->textCursor();
                editor->setPlainText(text);
                editor->setTextCursor(cursor);
                // A script opened or changed elsewhere is listed at once.
                symbolTimer->stop();
                ReadSymbols();
            }
            editor->setEnabled(true);
            ScheduleAnalysis();
        }
        synchronizing = false;
    }

    /// The full check reads saved files, so it runs once a source is saved
    /// (or opened) and nothing in the workspace waits to be saved.
    void ScheduleAnalysis()
    {
        if (!document || document->Snapshot().dirty) return;
        const auto key = document->Snapshot().documentId + "@" + document->Snapshot().baseDiskHash;
        if (key == analyzedKey) return;
        analysisTimer->start();
    }

    void AnalyzeIfSettled()
    {
        if (!document || !coordinator || !workspace || document->Snapshot().dirty ||
            !workspace->DirtyDocumentIds().empty())
            return;
        if (analysisWatcher->isRunning()) { analysisTimer->start(); return; }
        analyzedKey = document->Snapshot().documentId + "@" + document->Snapshot().baseDiskHash;
        StartAnalysis();
    }

    void ShowResultLists()
    {
        diagnostics->setVisible(diagnostics->count() > 0);
        const bool results = languageResults->count() > 0;
        languageResultTitle->setVisible(results);
        languageResults->setVisible(results);
    }

    QString stateText;

    /// Every mode reads what a state means for the creator; Full Control
    /// keeps the engine's own words one hover away in the tooltip, where a
    /// developer looking into the tools can find them.
    void SetState(const QString& text)
    {
        stateText = text;
        state->setToolTip(technical ? text : QString());
        if (text.isEmpty() || text == QLatin1String("Saved") ||
            text == QLatin1String("Modified"))
        {
            state->setText(text);
            return;
        }
        if (text == QLatin1String("Analysis passed")) state->setText(QStringLiteral("Code check passed"));
        else if (text == QLatin1String("Analysis failed")) state->setText(QStringLiteral("Problems found"));
        else if (text.contains(QLatin1String("recovery"))) state->setText(text);
        else if (text.startsWith(QLatin1String("Find references"))) state->setText(text);
        else if (text == QLatin1String("Language service unavailable"))
            state->setText(QStringLiteral("Code help is off"));
        else if (text == QLatin1String("Language service starting") ||
                 text == QLatin1String("Language service recovering"))
            state->setText(QStringLiteral("Starting code help…"));
        else if (text == QLatin1String("Language service ready") ||
                 text == QLatin1String("Analysis cancelled") ||
                 text == QLatin1String("Stale result rejected"))
            state->setText(document ? (document->Snapshot().dirty ? QStringLiteral("Modified")
                                                                   : QStringLiteral("Saved"))
                                    : QString());
        else state->setText(QStringLiteral("Checking…"));
    }

    /// A dot after a script's name while it has unsaved changes. It sits
    /// beside the name, so the tab's text stays the file name.
    void MarkUnsavedTabs()
    {
        if (!workspace) return;
        const auto& scripts = workspace->Scripts();
        for (int tab = 0; tab < scriptTabs->count() && static_cast<std::size_t>(tab) < scripts.size(); ++tab)
        {
            const bool dirty = scripts[static_cast<std::size_t>(tab)]->Snapshot().dirty;
            auto* dot = qobject_cast<QLabel*>(scriptTabs->tabButton(tab, QTabBar::RightSide));
            if (!dirty)
            {
                if (dot) dot->hide();
                continue;
            }
            if (!dot)
            {
                dot = new QLabel(QStringLiteral("\u2022"), scriptTabs);
                dot->setObjectName(QStringLiteral("CodeBoxUnsavedDot"));
                dot->setAccessibleName(QStringLiteral("Unsaved changes"));
                dot->setToolTip(QStringLiteral("Unsaved changes. Ctrl+S saves."));
                scriptTabs->setTabButton(tab, QTabBar::RightSide, dot);
            }
            dot->show();
        }
    }

    void RefreshWorkspace()
    {
        std::vector<const CSharpSourceDocument*> scripts;
        if (workspace)
            for (const auto& script : workspace->Scripts()) scripts.push_back(script.get());
        if (document && document == listedDocument && scripts == listedScripts)
        {
            // Only something inside a script changed. The open script tells
            // the Code Box itself, so a key press is not handled twice.
            if (!editorTyping) RefreshText();
            return;
        }
        listedScripts = std::move(scripts);
        const auto prior = document ? document->Snapshot().documentId : std::string{};
        DetachDocument(); synchronizing = true;
        while (scriptTabs->count() > 0) scriptTabs->removeTab(0);
        int selected = 0;
        if (workspace)
        {
            for (std::size_t index = 0; index < workspace->Scripts().size(); ++index)
            {
                const auto& script = workspace->Scripts()[index];
                const int tab = scriptTabs->addTab(QString::fromStdString(
                    script->Snapshot().canonicalSourcePath.filename().string()));
                scriptTabs->setTabToolTip(tab, QString::fromStdString(
                    script->Snapshot().canonicalSourcePath.generic_string()));
                if (script->Snapshot().documentId == prior) selected = static_cast<int>(index);
            }
            if (!workspace->Scripts().empty()) AttachDocument(workspace->Scripts()[selected].get());
        }
        scriptTabs->setCurrentIndex(selected); synchronizing = false;
        scriptTabs->setVisible(scriptTabs->count() > 0);
        listedDocument = document;
        RefreshText();
    }

    void StartControlledProjection()
    {
        if (!controlledController || !document || !projectionSession ||
            projectionWatcher->isRunning() ||
            languageSession->State() != LanguageServiceState::Ready)
            return;
        projectionRefreshPending = false;
        auto* controller = controlledController.get();
        auto source = document->Snapshot();
        auto sourceText = document->Text();
        projectionWatcher->setFuture(QtConcurrent::run(
            [controller, source = std::move(source),
             sourceText = std::move(sourceText)]() mutable
            { return controller->AnalyzeProjection(
                std::move(source), std::move(sourceText)); }));
    }

    void StartLanguageRequest(std::string method, bool needsPosition)
    {
        if (!languageSession || !document || languageSession->State() != LanguageServiceState::Ready) return;
        std::optional<LanguageServicePosition> position;
        if (needsPosition)
        {
            const auto cursor = editor->textCursor();
            position = LanguageServicePosition{static_cast<std::uint32_t>(cursor.blockNumber()),
                static_cast<std::uint32_t>(cursor.positionInBlock())};
        }
        const auto expectedId = document->Snapshot().documentId;
        const auto expectedVersion = document->Snapshot().inMemoryRevision;
        const auto requestedMethod = method;
        auto future = languageSession->Request(std::move(method), *document, position);
        auto* watcher = new QFutureWatcher<LanguageServiceResponse>(widget);
        QObject::connect(watcher, &QFutureWatcher<LanguageServiceResponse>::finished,
            widget, [this, watcher, expectedId, expectedVersion, requestedMethod]
        {
            const auto response = watcher->result(); watcher->deleteLater();
            if (!document || document->Snapshot().documentId != expectedId ||
                document->Snapshot().inMemoryRevision != expectedVersion ||
                response.documentId != expectedId || response.documentVersion != expectedVersion) return;
            // Hover shows as a tooltip at the cursor, not in the list.
            if (requestedMethod == "hover")
            {
                if (!response.hoverText.empty())
                    QToolTip::showText(editor->mapToGlobal(editor->cursorRect().bottomRight()),
                        QString::fromStdString(response.hoverText), editor);
                return;
            }
            if (requestedMethod == "completion")
            {
                QStringList completionValues;
                for (const auto& item : response.completions)
                    completionValues.push_back(QString::fromStdString(item.label));
                editor->ShowCompletions(completionValues);
                return;
            }
            languageResults->clear();
            languageResultTitle->setText(QString::fromStdString(
                requestedMethod == "definition" ? "Definition results" :
                requestedMethod == "references" ? "Reference results" :
                requestedMethod == "symbols" ? "Symbol results" :
                "Results"));
            for (const auto& location : response.locations)
                languageResults->addItem(QString::fromStdString(location.path.generic_string()) +
                    QStringLiteral(":%1:%2").arg(location.range.start.line + 1).arg(location.range.start.character + 1));
            for (const auto& symbol : response.symbols)
                languageResults->addItem(QString::fromStdString(symbol.kind + " " + symbol.name));
            ShowResultLists();
        });
        watcher->setFuture(QtConcurrent::run([future = std::move(future)]() mutable
        { return future.get(); }));
    }

    void PresentLanguagePublication(LanguageServiceResponse publication)
    {
        if (!document || publication.documentId != document->Snapshot().documentId ||
            publication.documentVersion != document->Snapshot().inMemoryRevision) return;
        std::vector<std::tuple<int, int, QString>> spans;
        for (const auto& item : publication.classifications)
        {
            const auto startBlock = editor->document()->findBlockByNumber(static_cast<int>(item.range.start.line));
            const auto endBlock = editor->document()->findBlockByNumber(static_cast<int>(item.range.end.line));
            if (!startBlock.isValid() || !endBlock.isValid()) continue;
            const auto start = startBlock.position() + static_cast<int>(item.range.start.character);
            const auto end = endBlock.position() + static_cast<int>(item.range.end.character);
            if (end >= start) spans.emplace_back(start, end - start, QString::fromStdString(item.kind));
        }
        highlighter->SetSemantic(std::move(spans));
        diagnostics->clear();
        QList<QTextEdit::ExtraSelection> diagnosticSelections;
        for (const auto& item : publication.diagnostics)
        {
            diagnostics->addItem(QString::fromStdString(item.id + ": " + item.message));
            const auto block = editor->document()->findBlockByNumber(
                static_cast<int>(item.range.start.line));
            if (!block.isValid()) continue;
            QTextEdit::ExtraSelection selection;
            selection.cursor = QTextCursor(block);
            selection.cursor.setPosition(block.position() +
                static_cast<int>(item.range.start.character));
            const auto end = item.range.end.line == item.range.start.line ?
                block.position() + static_cast<int>(item.range.end.character) :
                block.position() + block.length() - 1;
            selection.cursor.setPosition(end, QTextCursor::KeepAnchor);
            selection.format.setUnderlineColor(QColor("#f14c4c"));
            selection.format.setUnderlineStyle(QTextCharFormat::WaveUnderline);
            selection.format.setProperty(QTextFormat::FullWidthSelection, false);
            diagnosticSelections.push_back(selection);
        }
        ShowResultLists();
        editor->SetMarks(diagnosticSelections);
        SetState(QStringLiteral("Language service ready"));
    }

    void AttachLanguageSession(SagaScriptLanguageServiceSession* session)
    {
        DetachLanguageSession(); languageSession = session;
        if (!languageSession) return;
        QPointer<QWidget> target = widget;
        languageSubscription = languageSession->Subscribe(
            [this, target](LanguageServiceResponse publication)
            {
                if (!target) return;
                QMetaObject::invokeMethod(target, [this, target, publication = std::move(publication)]() mutable
                { if (target) PresentLanguagePublication(std::move(publication)); }, Qt::QueuedConnection);
            });
        RefreshControlledController();
    }

    void DetachLanguageSession()
    {
        if (languageSession && languageSubscription !=
            SagaScriptLanguageServiceSession::InvalidPublicationSubscription)
            languageSession->Unsubscribe(languageSubscription);
        languageSubscription = SagaScriptLanguageServiceSession::InvalidPublicationSubscription;
        languageSession = nullptr;
        RefreshControlledController();
    }

    void FlushRecovery()
    {
        if (recoveryTimer) recoveryTimer->stop();
        if (!workspace) return;
        for (const auto& script : workspace->Scripts())
            if (script) script->FlushRecovery();
    }

    void DetachWorkspace()
    {
        FlushRecovery();
        DetachDocument();
        if (workspace && workspaceSubscription != EditorDocumentWorkspace::InvalidChangeSubscription)
            workspace->UnsubscribeChanges(workspaceSubscription);
        workspaceSubscription = EditorDocumentWorkspace::InvalidChangeSubscription;
        workspace = nullptr;
        listedScripts.clear();
        listedDocument = nullptr;
    }

    void AttachProjectionSession(ScriptProjectionSession* session)
    {
        if (projectionSession && projectionSubscription !=
            ScriptProjectionSession::InvalidChangeSubscription)
            projectionSession->Unsubscribe(projectionSubscription);
        projectionSession = session;
        projectionSubscription = ScriptProjectionSession::InvalidChangeSubscription;
        if (!projectionSession) return;
        QPointer<ReadOnlyBlocksWidget> target = blocks;
        projectionSubscription = projectionSession->Subscribe(
            [this, target, session](const ScriptProjectionSnapshot& snapshot)
            {
                if (!target) return;
                QMetaObject::invokeMethod(target, [this, target, session, snapshot]
                {
                    if (!target || session != projectionSession) return;
                    RefreshBlockPackages(snapshot);
                    if (document && snapshot.identity.documentRevision != 0 &&
                        snapshot.identity.documentRevision !=
                            document->Snapshot().inMemoryRevision)
                        return;
                    target->PresentSnapshot(snapshot);
                },
                    Qt::QueuedConnection);
            });
    }

    void DetachProjectionSession()
    {
        if (projectionSession && projectionSubscription !=
            ScriptProjectionSession::InvalidChangeSubscription)
            projectionSession->Unsubscribe(projectionSubscription);
        projectionSubscription = ScriptProjectionSession::InvalidChangeSubscription;
        projectionSession = nullptr;
    }

    void StartAnalysis()
    {
        if (!coordinator || !workspace || analysisWatcher->isRunning()) return;
        diagnostics->clear();
        ShowResultLists();
        SetState(QStringLiteral("Preparing analysis…"));
        ScriptProjectionSnapshot snapshot;
        snapshot.state = ScriptProjectionState::Analyzing;
        blocks->PresentSnapshot(snapshot);
        analyzeAction->setEnabled(false);
        cancellation = std::make_shared<std::atomic_bool>(false);
        auto cancelled = cancellation;
        auto* analysisCoordinator = coordinator;
        auto* documentWorkspace = workspace;
        QPointer<QLabel> status = state;
        const bool plain = !technical;
        ScriptAnalysisRequest analysisRequest;
        analysisRequest.cancellationRequested = [cancelled]
        { return cancelled->load(std::memory_order_relaxed); };
        analysisRequest.progress = [status, plain](std::string_view stage)
        {
            const auto message = QString::fromStdString(std::string(stage));
            if (!status) return;
            QMetaObject::invokeMethod(status, [status, message, plain]
            {
                if (status) status->setText(plain ? QStringLiteral("Checking…") : message);
            }, Qt::QueuedConnection);
        };
        analysisWatcher->setFuture(QtConcurrent::run(
            [analysisCoordinator, documentWorkspace, analysisRequest]
            { return analysisCoordinator->Analyze(*documentWorkspace, analysisRequest); }));
    }

    void Cancel()
    {
        if (cancellation) cancellation->store(true, std::memory_order_relaxed);
    }

    /// The panel's screen, its timers and every handler that reaches back
    /// into this panel go together. A screen left behind in a dock would
    /// keep its timers ticking into a panel that no longer exists.
    ~Impl()
    {
        StopAndWait();
        if (QPointer<QWidget> screen = widget) delete screen.data();
    }

    void StopAndWait()
    {
        Cancel();
        if (analysisWatcher && analysisWatcher->isRunning()) analysisWatcher->waitForFinished();
        if (projectionWatcher && projectionWatcher->isRunning()) projectionWatcher->waitForFinished();
        if (blocksWatcher && blocksWatcher->isRunning()) blocksWatcher->waitForFinished();
    }
};

CodeBoxPanel::CodeBoxPanel() : impl_(std::make_unique<Impl>())
{
    impl_->findReferencesOf = [this](const std::string& symbol) { (void)FindReferences(symbol); };
}
CodeBoxPanel::~CodeBoxPanel()
{ impl_->StopAndWait(); impl_->DetachLanguageSession(); impl_->DetachProjectionSession(); impl_->DetachWorkspace(); }
PanelId CodeBoxPanel::GetPanelId() const { return "saga.panel.code_box"; }
std::string CodeBoxPanel::GetTitle() const { return "Code Box"; }
QWidget* CodeBoxPanel::Widget() const noexcept { return impl_->widget; }
void CodeBoxPanel::OnInit() { impl_->RefreshWorkspace(); }
void CodeBoxPanel::OnShutdown()
{ impl_->StopAndWait(); impl_->DetachLanguageSession(); impl_->DetachProjectionSession(); impl_->DetachWorkspace(); }
void CodeBoxPanel::SetDocumentWorkspace(EditorDocumentWorkspace* workspace)
{
    impl_->DetachWorkspace(); impl_->workspace = workspace;
    if (workspace)
        impl_->workspaceSubscription = workspace->SubscribeChanges(
            [impl = impl_.get()] { impl->RefreshWorkspace(); });
    impl_->RefreshWorkspace();
}
void CodeBoxPanel::SetUndoRedoStack(UndoRedoStack* journal) noexcept
{ impl_->journal = journal; impl_->RefreshControlledController(); }
void CodeBoxPanel::SetCommandDispatcher(CommandDispatcher* dispatcher) noexcept { impl_->dispatcher = dispatcher; }
void CodeBoxPanel::SetAnalysisCoordinator(ScriptAnalysisCoordinator* coordinator) noexcept
{ impl_->coordinator = coordinator; }
void CodeBoxPanel::SetProjectionSession(ScriptProjectionSession* session) noexcept
{ impl_->AttachProjectionSession(session); }
void CodeBoxPanel::SetLanguageServiceSession(SagaScriptLanguageServiceSession* session) noexcept
{ impl_->AttachLanguageSession(session); }
void CodeBoxPanel::SetScriptSourceMutationPort(IScriptSourceMutationPort* port) noexcept
{ impl_->mutationPort = port ? port : &impl_->defaultMutationPort; }
void CodeBoxPanel::OpenScript(const CSharpSourceDocument& document)
{
    if (!impl_->workspace) return;
    for (const auto& script : impl_->workspace->Scripts())
    {
        if (script.get() != &document) continue;
        // RefreshWorkspace keeps the attached document selected.
        impl_->AttachDocument(script.get());
        impl_->RefreshWorkspace();
        impl_->ShowObjectScripts();
        return;
    }
}
void CodeBoxPanel::RevealLine(std::uint32_t line)
{
    if (line == 0 || !impl_->document) return;
    QTextCursor cursor(impl_->editor->document()->findBlockByNumber(static_cast<int>(line) - 1));
    impl_->editor->setTextCursor(cursor);
    impl_->editor->centerCursor();
    if (impl_->tabs->currentWidget() == impl_->blockCanvas)
    {
        // The blocks may still be on their way; select once they arrive.
        impl_->pendingBlockLine = line;
        impl_->blockCanvas->SelectAtLine(static_cast<int>(line));
    }
    else
    {
        impl_->tabs->setCurrentWidget(impl_->scriptingTab);
        impl_->editor->setFocus();
    }
}
void CodeBoxPanel::Analyze() { impl_->StartAnalysis(); }
void CodeBoxPanel::CancelAnalysis() { impl_->Cancel(); }
void CodeBoxPanel::SetWorkModePresentation(const std::string& view,
                                           const std::string& blockDepth,
                                           bool technicalDetails)
{
    impl_->PresentWorkMode(view, blockDepth, technicalDetails);
}

void CodeBoxPanel::SetOnShownChanged(std::function<void(bool)> changed)
{
    // Opening and closing the dock shows and hides the panel's widget.
    class Watcher final : public QObject
    {
    public:
        Watcher(QObject* parent, std::function<void(bool)> changed)
            : QObject(parent), changed_(std::move(changed)) {}
        bool eventFilter(QObject* watched, QEvent* event) override
        {
            if (event->type() == QEvent::Show) changed_(true);
            else if (event->type() == QEvent::Hide) changed_(false);
            return QObject::eventFilter(watched, event);
        }
    private:
        std::function<void(bool)> changed_;
    };
    if (!impl_->widget || !changed) return;
    impl_->widget->installEventFilter(new Watcher(impl_->widget, std::move(changed)));
}

void CodeBoxPanel::ChooseView(const std::string& view)
{
    if (view != "blocks" && view != "split" && view != "code") return;
    impl_->chosenView = view;
    if (!impl_->asPage) impl_->ShowView(impl_->PresentedView());
}

void CodeBoxPanel::SetBlockLook(const std::string& look)
{
    if (look == "swiss") impl_->blockCanvas->SetTheme(BlockTheme::SwissLabel);
    else if (look == "code") impl_->blockCanvas->SetTheme(BlockTheme::CodeLine);
    else if (look == "puzzle") impl_->blockCanvas->SetTheme(BlockTheme::SoftPuzzle);
    else impl_->blockCanvas->FollowEditorTheme();
}

void CodeBoxPanel::PresentAsPage(const std::string& objectName, std::function<void()> backToScene)
{
    impl_->PresentAsPage(objectName, std::move(backToScene));
}

void CodeBoxPanel::PresentInDock() { impl_->PresentInDock(); }

bool CodeBoxPanel::PresentedAsPage() const noexcept { return impl_->asPage; }
std::string CodeBoxPanel::CodePlace() const
{
    auto* focus = QApplication::focusWidget();
    auto* box = impl_->widget;
    if (!focus || !box || !box->isVisible() || !box->isAncestorOf(focus)) return {};
    if (impl_->tabs->currentWidget() == impl_->blockCanvas) return impl_->blockCanvas->ChosenPlace().toStdString();
    if (impl_->tabs->currentWidget() != impl_->scriptingTab || !impl_->document) return {};
    return impl_->document->Snapshot().canonicalSourcePath.filename().string() + " / Line " +
           std::to_string(impl_->editor->textCursor().blockNumber() + 1);
}

void CodeBoxPanel::SetOpenPackages(std::function<void()> open) { impl_->blockCanvas->SetOpenPackages(std::move(open)); }
void CodeBoxPanel::SetOnNewScript(std::function<std::string()> newScript)
{
    impl_->blockCanvas->SetNewScriptHandler(std::move(newScript));
}
void CodeBoxPanel::SetObjectScripts(std::vector<CSharpSourceDocument*> scripts)
{
    impl_->objectScripts = std::move(scripts);
    impl_->ShowObjectScripts();
}

void CodeBoxPanel::SetOnBlockDepthChosen(std::function<void(const std::string&)> chosen)
{
    impl_->depthChosen = std::move(chosen);
}

void CodeBoxPanel::SetBlockValuePanel(bool shown) { impl_->blockCanvas->SetValuePanelEnabled(shown); }

void CodeBoxPanel::SetSceneTwoDimensional(bool twoDimensional)
{
    impl_->blockCanvas->SetSceneTwoDimensional(twoDimensional);
}

void CodeBoxPanel::RequestDefinition() { impl_->StartLanguageRequest("definition", true); }
void CodeBoxPanel::RequestReferences() { impl_->StartLanguageRequest("references", true); }
bool CodeBoxPanel::FindReferences(const std::string& symbol)
{
    auto& impl = *impl_;
    if (!impl.document || symbol.empty()) return false;
    impl.tabs->setCurrentWidget(impl.scriptingTab);
    impl.CheckViewButton();
    const auto name = QRegularExpression::escape(QString::fromStdString(symbol));
    // The declaration first ("class OpeningDoor"), else the first use.
    auto found = impl.editor->document()->find(QRegularExpression(
        QStringLiteral("\\b(class|struct|interface|enum|record)\\s+%1\\b").arg(name)));
    if (!found.isNull())
    {
        const auto at = found.selectedText().lastIndexOf(QString::fromStdString(symbol));
        found.setPosition(found.selectionStart() + std::max<qsizetype>(0, at));
    }
    else found = impl.editor->document()->find(QRegularExpression(QStringLiteral("\\b%1\\b").arg(name)));
    if (!found.isNull())
    {
        found.clearSelection();
        impl.editor->setTextCursor(found);
        impl.editor->centerCursor();
    }
    impl.editor->setFocus();
    if (!impl.languageSession || impl.languageSession->State() != LanguageServiceState::Ready)
    {
        impl.SetState(QStringLiteral("Find references waits for code help to start"));
        return false;
    }
    impl.StartLanguageRequest("references", true);
    return true;
}

void CodeBoxPanel::RequestSymbols()
{
    // Full Control's Symbols list answers at once; elsewhere the language
    // service lists them.
    if (!impl_->FocusSymbols()) impl_->StartLanguageRequest("symbols", false);
}

} // namespace SagaEditor
