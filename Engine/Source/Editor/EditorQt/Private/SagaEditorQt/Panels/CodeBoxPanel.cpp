// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Panels/CodeBoxPanel.h"

#include "SagaEditor/Commands/CommandDispatcher.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Documents/SourceDocumentTransaction.h"
#include "SagaEditor/Scripting/ScriptAnalysisCoordinator.h"
#include "SagaEditor/Scripting/ScriptProjectionSession.h"
#include "SagaEditor/Scripting/SagaScriptLanguageServiceSession.h"
#include "SagaEditor/VisualBlocks/BehaviorBlocksController.h"
#include "SagaEditor/VisualBlocks/ControlledBlockEditController.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditorQt/Panels/BehaviorBlocksCanvas.h"
#include "SagaEditorQt/Panels/ReadOnlyBlocksWidget.h"

#include <algorithm>
#include <utility>
#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>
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
#include <QListWidget>
#include <QPlainTextEdit>
#include <QKeyEvent>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QShortcut>
#include <QSyntaxHighlighter>
#include <QStringListModel>
#include <QTextCharFormat>
#include <QApplication>
#include <QButtonGroup>
#include <QTextBlock>
#include <QTabWidget>
#include <QTimer>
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
    explicit LanguageCodeEditor(QWidget* parent = nullptr) : QPlainTextEdit(parent)
    {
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
        if (event->type() == QEvent::PaletteChange && paletteChanged) paletteChanged();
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
    QStringListModel* completionModel_ = nullptr;
    QCompleter* completer_ = nullptr;
};

/// Code colors for the editor's own background. The dark set was the only
/// one, and on Saga's white editor its pale blue names and yellow methods
/// were close to invisible. Each light color reads at 4.5:1 or better.
struct CodeColors
{
    QColor keyword, comment, string, type, method, name;
};

CodeColors CodeColorsFor(const QWidget* editor)
{
    const bool dark = editor && editor->palette().color(QPalette::Base).lightness() < 128;
    if (dark)
        return {QColor("#569cd6"), QColor("#6a9955"), QColor("#ce9178"),
                QColor("#4ec9b0"), QColor("#dcdcaa"), QColor("#9cdcfe")};
    // Plain names keep the theme's text color on a light background.
    return {QColor("#1f5fbf"), QColor("#3d7a3d"), QColor("#a8311e"),
            QColor("#1d7a8c"), QColor("#7a5a12"), QColor()};
}

class CSharpHighlighter final : public QSyntaxHighlighter
{
public:
    CSharpHighlighter(QTextDocument* document, const QWidget* editor)
        : QSyntaxHighlighter(document), editor_(editor) {}
    void SetSemantic(std::vector<std::tuple<int, int, QString>> spans)
    { semantic_ = std::move(spans); semanticCurrent_ = true; rehighlight(); }
    void ClearSemantic() { semantic_.clear(); semanticCurrent_ = false; rehighlight(); }
    /// After a keystroke the old spans no longer line up with the text.
    /// The edited lines lose them as Qt repaints those lines; the rest of
    /// the script keeps its colors until the next semantic pass.
    void ForgetSemantic() { semantic_.clear(); semanticCurrent_ = false; }
protected:
    void highlightBlock(const QString& text) override
    {
        const auto colors = CodeColorsFor(editor_);
        if (semanticCurrent_)
        {
            const auto blockStart = currentBlock().position();
            const auto blockEnd = blockStart + text.size();
            for (const auto& [start, length, kind] : semantic_)
            {
                const auto end = start + length;
                if (end <= blockStart || start >= blockEnd) continue;
                QTextCharFormat format;
                if (kind.contains(QStringLiteral("comment"))) format.setForeground(colors.comment);
                else if (kind.contains(QStringLiteral("string"))) format.setForeground(colors.string);
                else if (kind.contains(QStringLiteral("keyword"))) format.setForeground(colors.keyword);
                else if (kind.contains(QStringLiteral("class")) || kind.contains(QStringLiteral("struct"))) format.setForeground(colors.type);
                else if (kind.contains(QStringLiteral("method"))) format.setForeground(colors.method);
                else if (colors.name.isValid()) format.setForeground(colors.name);
                else continue;
                const auto clippedStart = std::max<qsizetype>(start, blockStart);
                const auto clippedEnd = std::min<qsizetype>(end, blockEnd);
                setFormat(static_cast<int>(clippedStart - blockStart),
                    static_cast<int>(clippedEnd - clippedStart), format);
            }
            return;
        }
        static const QRegularExpression keywords(
            QStringLiteral("\\b(class|namespace|public|private|protected|void|bool|float|double|int|string|return|if|else|new|using|sealed|override)\\b"));
        auto matches = keywords.globalMatch(text);
        while (matches.hasNext())
        {
            const auto match = matches.next();
            setFormat(match.capturedStart(), match.capturedLength(), colors.keyword);
        }
        const auto comment = text.indexOf(QStringLiteral("//"));
        if (comment >= 0) setFormat(comment, text.size() - comment, colors.comment);
        static const QRegularExpression strings(QStringLiteral("\"(?:\\\\.|[^\"\\\\])*\""));
        matches = strings.globalMatch(text);
        while (matches.hasNext())
        {
            const auto match = matches.next();
            setFormat(match.capturedStart(), match.capturedLength(), colors.string);
        }
    }
private:
    const QWidget* editor_ = nullptr;
    std::vector<std::tuple<int, int, QString>> semantic_;
    bool semanticCurrent_ = false;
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
    QLabel* identity = nullptr;
    QLabel* state = nullptr;
    /// One tab per C# script of the project; a dot on the tab marks unsaved changes.
    QTabBar* scriptTabs = nullptr;
    /// Blocks | Split | Code on the right of the strip.
    QWidget* viewSwitch = nullptr;
    QButtonGroup* viewButtons = nullptr;
    /// The view the creator picked last, or the work mode's when it changed.
    std::string chosenView = "code";
    /// Check, Definition, References and Symbols as buttons: Full Control only.
    QWidget* technicalTools = nullptr;
    /// Everything else (and the same tools in the simpler modes) under "⋯".
    QToolButton* moreButton = nullptr;
    QAction* valuesAction = nullptr;
    QAction* saveAction = nullptr;
    QAction* restartAction = nullptr;
    LanguageCodeEditor* editor = nullptr;
    CSharpHighlighter* highlighter = nullptr;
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
        auto* strip = new QWidget(widget);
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
                 std::pair{"code", "Code"}})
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
        highlighter = new CSharpHighlighter(editor->document(), editor);
        editor->paletteChanged = [this] { if (highlighter) highlighter->rehighlight(); };
        scriptingLayout->addWidget(editor, 3);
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
            const bool current = document && result.documentId == document->Snapshot().documentId &&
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
    void PresentWorkMode(const std::string& view, const std::string& blockDepth,
                         bool technicalDetails)
    {
        technical = technicalDetails;
        // Saving is automatic in the simpler modes; Ctrl+S still saves.
        save->setVisible(technicalDetails);
        // Quick shows the blocks alone: no code or value tabs around them.
        const bool blocksOnly = view == "blocks" && !technicalDetails;
        tabs->setTabVisible(tabs->indexOf(scriptingTab), !blocksOnly);
        tabs->setTabVisible(tabs->indexOf(blocks), !blocksOnly);
        viewSwitch->setVisible(!blocksOnly);
        valuesAction->setVisible(!blocksOnly);
        // Full Control keeps the code tools on the strip; the simpler modes
        // find them under "⋯" and in the editor's right-click menu.
        technicalTools->setVisible(technicalDetails);
        saveAction->setVisible(!technicalDetails);
        if (!stateText.isEmpty()) SetState(stateText);
        blockCanvas->SetDepth(blockDepth == "high"  ? BlockDepth::High
                              : blockDepth == "low" ? BlockDepth::Low
                                                    : BlockDepth::Mixed);
        // The view follows a new work mode only, so a view the creator picked stays.
        if (view != presentedView)
        {
            presentedView = view;
            chosenView = view == "blocks" || view == "split" ? view : std::string("code");
        }
        ShowView(blocksOnly ? std::string("blocks") : chosenView);
    }

    /// Blocks: the blocks alone. Split: the blocks with their C# beside them.
    /// Code: the C# editor.
    void ShowView(const std::string& view)
    {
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

    void StartBlocksProjection()
    {
        if (!blocksController || !document || blocksWatcher->isRunning() ||
            languageSession->State() != LanguageServiceState::Ready)
        {
            blocksRefreshPending = blocksController && document;
            return;
        }
        blocksRefreshPending = false;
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
            identity->setText("No C# source open"); SetState(QString()); editor->clear(); editor->setEnabled(false);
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
        if (text == QLatin1String("Analysis passed")) state->setText(QStringLiteral("No problems"));
        else if (text == QLatin1String("Analysis failed")) state->setText(QStringLiteral("Problems found"));
        else if (text.contains(QLatin1String("recovery"))) state->setText(text);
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
        editor->setExtraSelections(diagnosticSelections);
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
            [this, target](const ScriptProjectionSnapshot& snapshot)
            {
                if (!target) return;
                QMetaObject::invokeMethod(target, [this, target, snapshot]
                {
                    if (!target) return;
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

CodeBoxPanel::CodeBoxPanel() : impl_(std::make_unique<Impl>()) {}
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

void CodeBoxPanel::SetBlockLook(const std::string& look)
{
    if (look == "swiss") impl_->blockCanvas->SetTheme(BlockTheme::SwissLabel);
    else if (look == "code") impl_->blockCanvas->SetTheme(BlockTheme::CodeLine);
    else if (look == "puzzle") impl_->blockCanvas->SetTheme(BlockTheme::SoftPuzzle);
    else impl_->blockCanvas->FollowEditorTheme();
}

void CodeBoxPanel::RequestDefinition() { impl_->StartLanguageRequest("definition", true); }
void CodeBoxPanel::RequestReferences() { impl_->StartLanguageRequest("references", true); }
void CodeBoxPanel::RequestSymbols() { impl_->StartLanguageRequest("symbols", false); }

} // namespace SagaEditor
