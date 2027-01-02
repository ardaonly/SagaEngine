// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Panels/CodeBoxPanel.h"
#include "SagaEditorQt/Style/CSharpHighlighter.h"

#include "SagaEditor/Commands/CommandDispatcher.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Kit/CharacterPicture.h"
#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/Kit/KitLibrary.h"
#include "SagaEditor/Kit/PartPicture.h"
#include "SagaEditor/Kit/ProjectSounds.h"
#include "SagaEditor/Documents/SourceDocumentTransaction.h"
#include "SagaEditor/Scripting/CSharpOutline.h"
#include "SagaEditor/Scripting/NewBehavior.h"
#include "SagaEditor/Scripting/ScriptAnalysisCoordinator.h"
#include "SagaEditor/Scripting/ScriptProjectionSession.h"
#include "SagaEditor/Scripting/SagaScriptLanguageServiceSession.h"
#include "SagaEditor/VisualBlocks/BehaviorBlocksController.h"
#include "SagaEditor/VisualBlocks/ValuesPanel.h"
#include "SagaEditor/VisualBlocks/ControlledBlockEditController.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"
#include "SagaEditorQt/Panels/BehaviorBlocksCanvas.h"
#include "SagaEditorQt/Panels/CodeMinimap.h"
#include "SagaEditorQt/Panels/ModelPng.h"
#include "SagaEditorQt/Panels/PanelStage.h"
#include "SagaEditorQt/Panels/ReadOnlyBlocksWidget.h"

#include <algorithm>
#include <regex>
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
#include <QMessageBox>
#include <QGuiApplication>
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
/// The script of the Kit's Game object, where the game numbers every player shares start.
constexpr const char* kGameRulesScript = "GameRules";

class LanguageCodeEditor final : public QPlainTextEdit
{
public:
    explicit LanguageCodeEditor(QWidget* parent = nullptr) : QPlainTextEdit(parent), gutter_(new Gutter(this))
    {
        // Line numbers down the left and the caret's line marked, as the
        // C# beside the blocks and the C# view show them.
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
    /// What the dock shows: the resize strip and the Code Box itself, which
    /// can leave for the whole editor window or the screen for a while.
    QWidget* holder = nullptr;
    PanelResizeGrip* grip = nullptr;
    PanelStage* stage = nullptr;
    QToolButton* expandButton = nullptr;
    QToolButton* fullScreenButton = nullptr;
    QAction* expandAction = nullptr;
    QAction* fullScreenAction = nullptr;
    QIcon expandIcon, collapseIcon, fullScreenIcon, exitFullScreenIcon;
    /// With the room, the Code Box reads like a code editor: the file in
    /// miniature beside the code, the Symbols as its outline and a status
    /// line with the caret's place.
    bool staged = false;
    CodeMinimap* minimap = nullptr;
    QWidget* statusBar = nullptr;
    QLabel* statusFile = nullptr;
    QLabel* statusPosition = nullptr;
    /// Delete Script: the question first, then taking it off the objects and
    /// out of the project; both come from the editor.
    std::function<bool(const std::string&)> confirmDelete;
    std::function<std::string(CSharpSourceDocument&)> deleteScript;
    QAction* deleteAction = nullptr;
    /// The blocks' "+ New script", also on the bar over the Code Box.
    std::function<std::string()> newScript;
    QWidget* widget = nullptr;
    QWidget* strip = nullptr;
    /// Blocks first, as in Saga Studio: the blocks with their list always
    /// open beside them, and C# one switch away.
    bool presentedBlocksOnly = false;
    QLabel* identity = nullptr;
    QLabel* state = nullptr;
    /// One tab per C# script of the project; a dot on the tab marks unsaved changes.
    QTabBar* scriptTabs = nullptr;
    /// Blocks | Split | C# on the right of the strip; blocks first shows
    /// only Blocks | C#.
    QWidget* viewSwitch = nullptr;
    QButtonGroup* viewButtons = nullptr;
    /// The view the creator picked last, or Saga Studio's when it changed.
    std::string chosenView = "code";
    /// High | Mixed | Low: which blocks show, a personal choice.
    QWidget* levelSwitch = nullptr;
    QButtonGroup* levelButtons = nullptr;
    std::string blockDepth = "mixed";
    std::function<void(const std::string&)> depthChosen;
    /// The same levels under "⋯", where blocks first keeps them.
    QActionGroup* levelActions = nullptr;
    /// Check, Definition, References and Symbols as buttons: technical details only.
    QWidget* technicalTools = nullptr;
    /// Everything else (and the same tools without technical details) under "⋯".
    QToolButton* moreButton = nullptr;
    QAction* valuesAction = nullptr;
    QAction* saveAction = nullptr;
    QAction* restartAction = nullptr;
    LanguageCodeEditor* editor = nullptr;
    CSharpCodeHighlighter* highlighter = nullptr;
    /// With technical details, the Symbols list beside the C#: the file's types and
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
    /// The script, its revision and the project snapshot the blocks shown
    /// were made from; empty when they show why there are none.
    std::string blocksShownFor;
    std::string BlocksSource() const
    {
        if (!document || !languageSession) return {};
        return document->Snapshot().documentId + '@' + std::to_string(document->Snapshot().inMemoryRevision) + '@' +
            languageSession->Snapshot().projectSnapshotIdentity;
    }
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
    std::function<std::string(CSharpSourceDocument&)> removeScript;
    /// The object the open scripts belong to, for the values it shows.
    std::string selectedObject;

    CSharpSourceDocument* FindScript(std::string_view stem) const
    {
        if (!workspace) return nullptr;
        for (const auto& script : workspace->Scripts())
            if (script->Snapshot().canonicalSourcePath.stem().string() == stem) return script.get();
        return nullptr;
    }

    /// The game numbers the Game object starts, for every behavior's list.
    void ShareGameNumbers()
    {
        std::vector<std::string> names;
        if (const auto* rules = FindScript(kGameRulesScript))
        {
            static const std::regex set(R"re(Shared\.Set\(\s*"([^"\\]+)")re");
            const auto text = rules->Text();
            for (auto match = std::sregex_iterator(text.begin(), text.end(), set); match != std::sregex_iterator();
                 ++match)
                if (std::find(names.begin(), names.end(), (*match)[1].str()) == names.end())
                    names.push_back((*match)[1].str());
        }
        blockCanvas->SetGameNumbers(std::move(names));
    }

    /// A number every player shares starts in the Game object's rules; the
    /// Game object comes from the Kit when the scene has none.
    /// The object in the open scene that runs the Game object's rules, if any.
    std::string GameObjectId() const
    {
        const auto* scene = workspace ? workspace->ActiveScene() : nullptr;
        if (!scene) return {};
        const auto id = "\"" + BehaviorIdFromClassName(kGameRulesScript) + "\"";
        for (const auto& entity : scene->Entities())
            for (const auto& component : entity.components)
                if (component.type == "BehaviorAttachment" && component.canonicalProperties.find(id) != std::string::npos)
                    return entity.entityId;
        return {};
    }

    /// The Game object's rules, with the object added from the Kit when the
    /// open scene has none; `failure` says why not when it is null.
    CSharpSourceDocument* EnsureGameRules(std::string& failure)
    {
        if (!workspace || !journal || !blocksController)
        {
            failure = "Open a project first.";
            return nullptr;
        }
        auto* rules = FindScript(kGameRulesScript);
        if (rules && !GameObjectId().empty()) return rules;
        if (!workspace->ActiveScene())
        {
            failure = "Open a scene first: the Game object goes in it.";
            return nullptr;
        }
        const auto& parts = KitLibraryParts();
        const auto game = std::find_if(parts.begin(), parts.end(),
            [](const KitItem& part) { return part.key == "saga/game"; });
        if (game == parts.end())
        {
            failure = "The Kit has no Game object.";
            return nullptr;
        }
        const auto placed = PlaceKitItem(*workspace, *journal, *game, std::nullopt);
        if (!placed.failure.empty())
        {
            failure = placed.failure;
            return nullptr;
        }
        rules = FindScript(kGameRulesScript);
        if (!rules) failure = "The Game object was added, but its rules could not be opened.";
        return rules;
    }

    /// The say block and the UI package's blocks show on the game screen:
    /// the scene gets the Kit's Screen object the first time a behavior uses one.
    void ShowSayingOnScreen()
    {
        if (!workspace || !journal || !document) return;
        auto calls = GameScreenCalls(document->Text());
        if (calls.empty()) return;
        KitItem saying;
        saying.key = "saga/say-block";
        saying.scripts.push_back({"Say.cs", std::move(calls)});
        std::string failure;
        (void)ShowOnGameScreen(*workspace, *journal, saying, &failure);
    }

    /// What the boxes that name a scene, a sound, an object or an animation
    /// offer, and how each is shown before it is picked.
    BlockNameSource NameSource()
    {
        BlockNameSource source;
        source.names = [this](BlockNameKind kind) -> std::vector<BlockName>
        {
            if (!workspace || !workspace->Project()) return {};
            // A drawing may have changed since its pictures were read.
            if (kind == BlockNameKind::Animation)
            {
                characters.reset();
                pictures.reset();
            }
            return ProjectBlockNames(*workspace, kind, selectedObject, SagaSoundsFolder());
        };
        source.soundBank = [this](const std::string& sound) -> std::optional<std::filesystem::path>
        {
            if (!workspace || !workspace->Project()) return std::nullopt;
            if (auto bank = ProjectSoundBankWith(workspace->Project()->rootPath, sound)) return bank;
            // Saga's own sounds come into the project once a block plays one.
            return SagaSoundsFolder() / kSagaSoundBankFile;
        };
        source.pointAt = [this](const std::string& id) { if (pointAtObject) pointAtObject(id); };
        source.picture = [this](const std::string& frame, int size) -> QPixmap
        {
            if (!workspace || !workspace->Project()) return {};
            if (!pictures)
                pictures = std::make_unique<PictureMeshes>(nullptr, workspace->Project()->rootPath, DecodeModelPng);
            if (!characters)
                characters = std::make_unique<CharacterPictures>(workspace->Project()->rootPath, *pictures);
            const auto pose = ParseCharacterFrame(frame);
            const auto picture = pose ? characters->Render(*pose, size) : RenderModelPicture(frame, *pictures, size);
            if (!picture) return {};
            const QImage image(picture->rgba8.data(), static_cast<int>(picture->width),
                static_cast<int>(picture->height), static_cast<int>(picture->width) * 4, QImage::Format_RGBA8888);
            return QPixmap::fromImage(image.copy());
        };
        return source;
    }
    std::function<void(const std::string&)> pointAtObject;
    std::unique_ptr<PictureMeshes> pictures; ///< The pictures of the animations last listed.
    std::unique_ptr<CharacterPictures> characters; ///< Draws from `pictures`, so it goes first.
    QPointer<QTimer> namesRest;              ///< Looks at the names again once the project rests.

    static std::filesystem::path SagaSoundsFolder() { return EditorSagaAssetsFolder() / "Saga" / "Sounds"; }

    /// A block that plays one of Saga's own sounds brings them into the project.
    void BringSagaSounds()
    {
        if (!workspace || !workspace->Project() || !document || !PlaysSagaSound(document->Text())) return;
        if (AddSagaSounds(workspace->Project()->rootPath, SagaSoundsFolder()).empty())
            if (auto* project = workspace->ProjectSource(); project && !project->Snapshot().dirty)
                (void)project->Reload();
    }

    /// Adds C# statements at the end of an event of the behavior, adding the event when it has none.
    std::string AddToEvent(CSharpSourceDocument& script, const std::string& type, const std::string& event,
                           const std::string& code)
    {
        if (!blocksController) return "Open a C# behavior first.";
        const BehaviorBlockOperation paste{.kind = "paste", .parentId = type + "/" + event, .value = code};
        auto failure = blocksController->Apply(script, paste);
        if (failure.empty()) return {};
        if (!blocksController->Apply(script, {.kind = "addEvent", .typeName = type, .event = event}).empty())
            return failure;
        return blocksController->Apply(script, paste);
    }

    /// The behavior id the runtime knows a class of the script by.
    static std::string BehaviorIdOf(const CSharpSourceDocument& script, const std::string& type)
    {
        const auto text = script.Text();
        static const std::regex attribute(R"re(SagaBehaviorModule\(\s*"([^"]+)")re");
        std::smatch found;
        if (std::regex_search(text, found, attribute)) return found[1].str();
        const auto plain = BehaviorIdFromClassName(type);
        const auto tail = plain.substr(plain.rfind('/') + 1);
        for (const auto& id : BehaviorIdsDeclaredIn(text))
            if (id.size() >= tail.size() && id.compare(id.size() - tail.size(), tail.size(), tail) == 0 &&
                (id.size() == tail.size() || id[id.size() - tail.size() - 1] == '/' ||
                 id[id.size() - tail.size() - 1] == '.'))
                return id;
        return plain;
    }

    std::filesystem::path ProjectRoot() const
    {
        return workspace && workspace->Project() ? std::filesystem::path(workspace->Project()->rootPath)
                                                 : std::filesystem::path{};
    }

    /// The eye beside a number: shows it on the values panel while playing.
    std::string Watch(const BehaviorBlocksCanvas::Watch& watch)
    {
        const auto root = ProjectRoot();
        if (root.empty() || !document) return "Open a project first.";
        std::string failure;
        auto* rules = EnsureGameRules(failure);
        if (!rules) return failure;
        const auto gameId = GameObjectId();
        const auto rulesId = BehaviorIdOf(*rules, kGameRulesScript);
        WatchedValue value{watch.gameNumber ? rulesId : BehaviorIdOf(*document, watch.type),
                           watch.gameNumber ? gameId : selectedObject, watch.name, watch.name,
                           watch.whole ? "Int32" : "Double"};
        if (value.entityId.empty()) return "Select the object that runs this script first.";
        if (!watch.show)
        {
            failure = UnwatchValue(root, value);
            if (failure.empty()) ShareWatched();
            return failure;
        }
        // The panel shows once the Game object says so, when the game starts.
        const std::string shown = "Screen.Text(\"" + std::string(kValuesPanelKey) + "\", \"" + kValuesPanelShown + "\");";
        if (rules->Text().find(shown) == std::string::npos)
            if (failure = AddToEvent(*rules, kGameRulesScript, "OnStart", shown); !failure.empty()) return failure;
        // The behavior writes the value to the screen every frame.
        auto& writer = watch.gameNumber ? *rules : *document;
        const auto writes = "Screen.Number(\"" + watch.name + "\", " +
            (watch.gameNumber ? "Shared.Get(\"" + watch.name + "\")" : watch.name) + ");";
        if (writer.Text().find("Screen.Number(\"" + watch.name + "\"") == std::string::npos)
            if (failure = AddToEvent(writer, watch.gameNumber ? std::string(kGameRulesScript) : watch.type,
                    "OnUpdate", writes); !failure.empty()) return failure;
        failure = WatchValue(root, value, {rulesId, gameId});
        if (failure.empty()) ShareWatched();
        return failure;
    }

    /// Opens the eyes of the values the panel shows, for the open script and the game numbers.
    void ShareWatched()
    {
        std::vector<std::string> keys;
        const auto root = ProjectRoot();
        if (!root.empty())
        {
            if (const auto* rules = FindScript(kGameRulesScript))
                for (const auto& key : WatchedKeys(root, BehaviorIdOf(*rules, kGameRulesScript), GameObjectId()))
                    keys.push_back("@game/" + key);
            if (document && !selectedObject.empty())
            {
                static const std::regex classes(R"re(\bclass\s+(\w+))re");
                const auto text = document->Text();
                for (auto match = std::sregex_iterator(text.begin(), text.end(), classes);
                     match != std::sregex_iterator(); ++match)
                {
                    const auto type = (*match)[1].str();
                    for (const auto& key : WatchedKeys(root, BehaviorIdOf(*document, type), selectedObject))
                        keys.push_back(type + "/" + key);
                }
            }
        }
        blockCanvas->SetWatched(std::move(keys));
    }

    std::string MakeGameNumber(const std::string& name)
    {
        std::string problem;
        auto* rules = EnsureGameRules(problem);
        if (!rules) return problem;
        auto failure = blocksController->Apply(*rules,
            {.kind = "addGameNumber", .value = "0", .typeName = kGameRulesScript, .name = name});
        if (failure.empty()) ShareGameNumbers();
        return failure;
    }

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
        }, !removeScript ? std::function<std::string(std::size_t)>{} : [this](std::size_t index) -> std::string
        {
            if (index >= objectScripts.size() || !removeScript) return {};
            return removeScript(*objectScripts[index]);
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
        // More room for writing: over the whole editor window, or the
        // whole screen. Esc or the same button brings the Code Box back.
        const auto roomButton = [this](const char* objectName)
        {
            auto* button = new QToolButton(strip);
            button->setObjectName(QString::fromLatin1(objectName));
            button->setAutoRaise(true);
            button->setCheckable(true);
            button->setFocusPolicy(Qt::NoFocus);
            return button;
        };
        expandButton = roomButton("CodeBoxExpandButton");
        fullScreenButton = roomButton("CodeBoxFullScreenButton");
        toolbar->addWidget(expandButton); toolbar->addWidget(fullScreenButton);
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
        minimap = new CodeMinimap(editor, codeRow);
        minimap->setVisible(false);
        codeRowLayout->addWidget(minimap);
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
            if (failure.empty())
            {
                ShowSayingOnScreen();
                BringSagaSounds();
            }
            return failure;
        });
        blockCanvas->SetGameNumberMaker([this](const std::string& name) { return MakeGameNumber(name); });
        blockCanvas->SetWatcher([this](const BehaviorBlocksCanvas::Watch& watch) { return Watch(watch); });
        blockCanvas->SetNameSource(NameSource());
        namesRest = new QTimer(blockCanvas);
        namesRest->setSingleShot(true);
        namesRest->setInterval(300);
        QObject::connect(namesRest, &QTimer::timeout, blockCanvas, [this] { blockCanvas->RefreshNames(); });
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
        BuildRoom();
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
        deleteAction = new QAction(QStringLiteral("Delete Script…"), widget);
        deleteAction->setObjectName(QStringLiteral("CodeBoxDeleteScriptAction"));
        deleteAction->setVisible(false);
        QObject::connect(deleteAction, &QAction::triggered, widget, [this] { DeleteOpenScript(); });
        more->addSeparator();
        more->addAction(deleteAction);
        // A right-click on a script's tab offers to delete that script.
        scriptTabs->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(scriptTabs, &QWidget::customContextMenuRequested, scriptTabs, [this](const QPoint& at)
        {
            const int tab = scriptTabs->tabAt(at);
            if (tab < 0 || !deleteScript) return;
            scriptTabs->setCurrentIndex(tab);
            QMenu menu(scriptTabs);
            menu.addAction(deleteAction);
            menu.exec(scriptTabs->mapToGlobal(at));
        });
        // How much room the Code Box takes comes first in the menu.
        if (QAction* first = more->actions().isEmpty() ? nullptr : more->actions().front())
        {
            more->insertAction(first, expandAction);
            more->insertAction(first, fullScreenAction);
            more->insertSeparator(first);
        }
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
                ShareGameNumbers();
                ShareWatched();
                blocksShownFor = result.Succeeded() ? BlocksSource() : std::string{};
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

    /// High, Mixed and Low as one row of buttons; a press shows that level
    /// at once and keeps it as the person's choice.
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
            // The level is a personal choice, never a change to the script.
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
        if (levelButtons)
        {
            const QSignalBlocker blocker(levelButtons);
            for (auto* button : levelButtons->buttons())
                button->setChecked(button->property("depth").toString().toStdString() == depth);
        }
        if (levelActions)
        {
            const QSignalBlocker blocker(levelActions);
            for (QAction* action : levelActions->actions())
                action->setChecked(action->property("depth").toString().toStdString() == depth);
        }
    }

    /// The view to show: blocks first never opens on Split.
    [[nodiscard]] std::string PresentedView() const
    {
        return presentedBlocksOnly && chosenView == "split" ? std::string("blocks") : chosenView;
    }

    /// The holder the dock shows, the strip that makes the zone taller, and
    /// the two ways to give the Code Box the room: over the editor window
    /// (Ctrl+F11) or full screen (F11).
    void BuildRoom()
    {
        holder = new QWidget();
        holder->setObjectName(QStringLiteral("CodeBoxHolder"));
        auto* holderLayout = new QVBoxLayout(holder);
        holderLayout->setContentsMargins(0, 0, 0, 0);
        holderLayout->setSpacing(0);
        grip = new PanelResizeGrip(holder);
        grip->setObjectName(QStringLiteral("CodeBoxResizeGrip"));
        grip->setAccessibleName(QStringLiteral("Code Box height"));
        holderLayout->addWidget(grip);
        holderLayout->addWidget(widget, 1);
        stage = new PanelStage(holder, holderLayout, widget, QStringLiteral("Code Box"));
        grip->onDoubleClick = [this] { stage->Toggle(PanelStage::Mode::Expanded); };
        // Esc first clears the symbol filter or the chosen block, as it does
        // in the dock; the next Esc brings the Code Box back.
        stage->keepsEscape = [this](QWidget* focus)
        {
            if (focus == symbolFilter && !symbolFilter->text().isEmpty()) return true;
            if (blockCanvas && (focus == blockCanvas || blockCanvas->isAncestorOf(focus)) &&
                !blockCanvas->Selected().empty())
                return true;
            return false;
        };
        stage->onChanged = [this](PanelStage::Mode) { ShowRoom(); };
        stage->addBarTools = [this](QWidget* bar, QHBoxLayout* row) { AddBarTools(bar, row); };
        BuildStatusBar();

        const auto roomAction = [this](const char* objectName, const QString& text, const QKeySequence& keys,
                                       PanelStage::Mode mode)
        {
            auto* action = new QAction(text, widget);
            action->setObjectName(QString::fromLatin1(objectName));
            action->setCheckable(true);
            action->setShortcut(keys);
            action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
            QObject::connect(action, &QAction::triggered, widget, [this, mode] { stage->Toggle(mode); });
            widget->addAction(action);
            return action;
        };
        expandAction = roomAction("CodeBoxExpandAction", QStringLiteral("Fill the Editor Window"),
                                  QKeySequence(Qt::CTRL | Qt::Key_F11), PanelStage::Mode::Expanded);
        fullScreenAction = roomAction("CodeBoxFullScreenAction", QStringLiteral("Full Screen"),
                                      QKeySequence(Qt::Key_F11), PanelStage::Mode::FullScreen);
        QObject::connect(expandButton, &QToolButton::clicked, widget,
                         [this] { stage->Toggle(PanelStage::Mode::Expanded); });
        QObject::connect(fullScreenButton, &QToolButton::clicked, widget,
                         [this] { stage->Toggle(PanelStage::Mode::FullScreen); });
        const auto keep = [this](QIcon* slot)
        {
            return [this, slot](const QIcon& icon) { *slot = icon; ShowRoom(); };
        };
        BindThemedIcon(expandButton, keep(&expandIcon), EditorIcon::Expand,
                       EditorIconSurface::Theme, EditorIconColor::Mono, 16);
        BindThemedIcon(expandButton, keep(&collapseIcon), EditorIcon::Collapse,
                       EditorIconSurface::Theme, EditorIconColor::Mono, 16);
        BindThemedIcon(fullScreenButton, keep(&fullScreenIcon), EditorIcon::FullScreen,
                       EditorIconSurface::Theme, EditorIconColor::Mono, 16);
        BindThemedIcon(fullScreenButton, keep(&exitFullScreenIcon), EditorIcon::ExitFullScreen,
                       EditorIconSurface::Theme, EditorIconColor::Mono, 16);
        ShowRoom();
    }

    /// The bar over the Code Box while it has the room: the game's Play, and
    /// a new script or deleting this one, so writing and trying the code
    /// need no trip back to the editor.
    void AddBarTools(QWidget* bar, QHBoxLayout* row)
    {
        auto* play = new QToolButton(bar);
        play->setObjectName(QStringLiteral("CodeBoxStagePlay"));
        play->setFocusPolicy(Qt::NoFocus);
        play->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        SetButtonKind(play, "primary");
        // The editor's own Play: the same shortcut, the same Stop while the
        // game runs, greyed out for the same reasons.
        QAction* editorPlay = nullptr;
        if (QWidget* editorWindow = holder ? holder->window() : nullptr)
            if (auto* button = editorWindow->findChild<QToolButton*>(QStringLiteral("SagaPlayButton")))
                editorPlay = button->defaultAction();
        if (editorPlay)
        {
            play->setDefaultAction(editorPlay);
            bar->window()->addAction(editorPlay);
        }
        else
        {
            play->setText(QStringLiteral("Play"));
            play->setToolTip(QStringLiteral("Play the game"));
            QObject::connect(play, &QToolButton::clicked, play, [this]
            { if (dispatcher) (void)dispatcher->Dispatch("saga.command.world.play"); });
            BindThemedIcon(play, [play](const QIcon& drawn) { play->setIcon(drawn); }, EditorIcon::Play,
                           EditorIconSurface::Inverse, EditorIconColor::Mono, 16);
        }
        row->addWidget(play);
        row->addSpacing(6);
        const auto tool = [bar, row](const char* objectName, const QString& text, const QString& tip, EditorIcon icon)
        {
            auto* button = new QToolButton(bar);
            button->setObjectName(QString::fromLatin1(objectName));
            button->setText(text);
            button->setToolTip(tip);
            button->setAutoRaise(true);
            button->setFocusPolicy(Qt::NoFocus);
            button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            BindThemedIcon(button, [button](const QIcon& drawn) { button->setIcon(drawn); }, icon,
                           EditorIconSurface::Theme, EditorIconColor::Mono, 16);
            row->addWidget(button);
            return button;
        };
        if (newScript)
        {
            auto* add = tool("CodeBoxStageNewScript", QStringLiteral("New script"),
                             QStringLiteral("Give the selected object another script"), EditorIcon::ScriptNew);
            QObject::connect(add, &QToolButton::clicked, add, [this]
            {
                const auto failure = newScript ? newScript() : std::string{};
                if (!failure.empty()) SetState(QStringLiteral("Not added: ") + QString::fromStdString(failure));
            });
        }
        if (deleteScript)
        {
            auto* remove = tool("CodeBoxStageDeleteScript", QStringLiteral("Delete"),
                                QStringLiteral("Delete this script"), EditorIcon::ScriptDelete);
            remove->setEnabled(document != nullptr);
            QObject::connect(remove, &QToolButton::clicked, remove, [this] { DeleteOpenScript(); });
        }
    }

    /// Asks, then takes the open script off the objects that run it and out
    /// of the project. The Code Box moves on to the next script.
    void DeleteOpenScript()
    {
        if (!document || !deleteScript) return;
        CSharpSourceDocument* target = document;
        const auto file = QString::fromStdString(target->Snapshot().canonicalSourcePath.filename().string());
        const std::string question = "Delete " + file.toStdString() +
            "? The objects that run it stop running it, and the file moves to "
            ".saga/user/deleted-scripts in the project, where you can fetch it back.";
        if (confirmDelete ? !confirmDelete(question) : !AskHere(QStringLiteral("Delete Script"), question)) return;
        const auto failure = deleteScript(*target);
        RefreshWorkspace();
        if (!failure.empty()) SetState(QStringLiteral("Not deleted: ") + QString::fromStdString(failure));
        else SetState(QStringLiteral("Deleted ") + file);
        ShowDeleteState();
    }

    /// A yes-or-no question over the Code Box wherever it is, so it never
    /// opens behind the full-screen window.
    bool AskHere(const QString& title, const std::string& question)
    {
        if (QGuiApplication::platformName() == QStringLiteral("offscreen")) return false;
        return QMessageBox::question(widget->window(), title, QString::fromStdString(question),
                   QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
    }

    void ShowDeleteState()
    {
        if (deleteAction)
        {
            deleteAction->setVisible(static_cast<bool>(deleteScript));
            deleteAction->setEnabled(document != nullptr);
        }
        if (stage && stage->Stage())
            if (auto* remove = stage->Stage()->findChild<QToolButton*>(QStringLiteral("CodeBoxStageDeleteScript")))
                remove->setEnabled(document != nullptr);
    }

    /// The status line under the code while the Code Box has the room: the
    /// file on the left, the caret's line and column and the file's kind on
    /// the right.
    void BuildStatusBar()
    {
        statusBar = new QWidget(widget);
        statusBar->setObjectName(QStringLiteral("CodeBoxStatusBar"));
        statusBar->setAttribute(Qt::WA_StyledBackground, true);
        statusBar->setFixedHeight(24);
        auto* row = new QHBoxLayout(statusBar);
        row->setContentsMargins(12, 0, 12, 0);
        row->setSpacing(18);
        const auto part = [this, row](const char* objectName, const QString& text)
        {
            auto* label = new QLabel(text, statusBar);
            label->setObjectName(QString::fromLatin1(objectName));
            row->addWidget(label);
            return label;
        };
        statusFile = part("CodeBoxStatusFile", QString());
        row->addStretch(1);
        statusPosition = part("CodeBoxStatusPosition", QString());
        (void)part("CodeBoxStatusIndent", QStringLiteral("Spaces: 4"));
        (void)part("CodeBoxStatusEncoding", QStringLiteral("UTF-8"));
        (void)part("CodeBoxStatusLanguage", QStringLiteral("C#"));
        statusBar->setVisible(false);
        if (auto* column = qobject_cast<QVBoxLayout*>(widget->layout())) column->addWidget(statusBar);
        QObject::connect(editor, &QPlainTextEdit::cursorPositionChanged, statusBar, [this] { ShowCaretPlace(); });
        QObject::connect(editor, &QPlainTextEdit::selectionChanged, statusBar, [this] { ShowCaretPlace(); });
        ShowFileName();
        ShowCaretPlace();
    }

    void ShowCaretPlace()
    {
        if (!statusPosition) return;
        const QTextCursor cursor = editor->textCursor();
        QString text = QStringLiteral("Ln %1, Col %2").arg(cursor.blockNumber() + 1).arg(cursor.positionInBlock() + 1);
        if (cursor.hasSelection())
            text += QStringLiteral(" (%1 selected)").arg(cursor.selectionEnd() - cursor.selectionStart());
        statusPosition->setText(text);
    }

    /// The open file, as a path from the project, in the status line and
    /// in the bar over the Code Box while it has the room.
    void ShowFileName()
    {
        QString path;
        if (document)
        {
            const auto source = document->Snapshot().canonicalSourcePath;
            path = QString::fromStdString(source.is_absolute() ? source.filename().generic_string()
                                                               : source.generic_string());
        }
        const QString shown = path.isEmpty() ? QStringLiteral("No C# source open")
                                             : QString(path).replace(QLatin1Char('/'), QStringLiteral("  \u203A  "));
        if (statusFile) statusFile->setText(shown);
        if (stage) stage->SetDetail(path.isEmpty() ? QString() : shown);
        ShowDeleteState();
    }

    /// The room buttons show where the Code Box is and how to bring it back.
    void ShowRoom()
    {
        if (!stage || !expandButton || !fullScreenButton) return;
        const PanelStage::Mode mode = stage->CurrentMode();
        staged = mode != PanelStage::Mode::Docked;
        // The bar over the Code Box has the same two ways then, with words.
        expandButton->setVisible(!staged);
        fullScreenButton->setVisible(!staged);
        if (minimap) minimap->setVisible(staged);
        if (statusBar) statusBar->setVisible(staged);
        ShowSymbolColumn();
        ShowFileName();
        const bool expanded = mode == PanelStage::Mode::Expanded;
        const bool fullScreen = mode == PanelStage::Mode::FullScreen;
        expandButton->setChecked(expanded);
        expandButton->setIcon(expanded ? collapseIcon : expandIcon);
        if (expandButton->icon().isNull()) expandButton->setText(expanded ? QStringLiteral("Back") : QStringLiteral("Expand"));
        const QString expandTip = expanded ? QStringLiteral("Back under the scene (Esc)")
                                           : QStringLiteral("Fill the editor window (Ctrl+F11)");
        expandButton->setToolTip(expandTip);
        expandButton->setAccessibleName(expandTip);
        fullScreenButton->setChecked(fullScreen);
        fullScreenButton->setIcon(fullScreen ? exitFullScreenIcon : fullScreenIcon);
        if (fullScreenButton->icon().isNull())
            fullScreenButton->setText(fullScreen ? QStringLiteral("Exit") : QStringLiteral("Full"));
        const QString fullTip = fullScreen ? QStringLiteral("Leave full screen (Esc)")
                                           : QStringLiteral("Full screen (F11)");
        fullScreenButton->setToolTip(fullTip);
        fullScreenButton->setAccessibleName(fullTip);
        if (expandAction) expandAction->setChecked(expanded);
        if (fullScreenAction) fullScreenAction->setChecked(fullScreen);
    }

    void Present(const std::string& view, const std::string& blockDepth,
                 bool technicalDetails)
    {
        technical = technicalDetails;
        // Saving is automatic; Ctrl+S still saves, and technical details
        // put a Save button on the strip.
        save->setVisible(technicalDetails);
        // Blocks first, as in Saga Studio: the blocks with their list always
        // open beside them, and their C# one switch away. Split, the values
        // and the block level on the strip come with technical details.
        const bool blocksOnly = view == "blocks" && !technicalDetails;
        presentedBlocksOnly = blocksOnly;
        tabs->setTabVisible(tabs->indexOf(blocks), !blocksOnly);
        for (auto* button : viewButtons->buttons())
            if (button->property("view").toString() == QLatin1String("split"))
                button->setVisible(!blocksOnly);
        valuesAction->setVisible(!blocksOnly);
        blockCanvas->SetPaletteSideList(blocksOnly);
        // Technical details keep the code tools on the strip; otherwise they
        // are under "⋯" and in the editor's right-click menu.
        technicalTools->setVisible(technicalDetails);
        saveAction->setVisible(!technicalDetails);
        if (!stateText.isEmpty()) SetState(stateText);
        ShowSymbolColumn();
        ShowDepth(blockDepth);
        // The view follows a new default only, so a view the creator picked stays.
        if (view != presentedView)
        {
            presentedView = view;
            chosenView = view == "blocks" || view == "split" ? view : std::string("code");
        }
        ShowView(PresentedView());
    }

    /// Technical details show the Symbols list beside an open script's C#.
    void ShowSymbolColumn()
    {
        const bool shown = (technical || staged) && document != nullptr;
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
        if (!(technical || staged) || !document) { symbolList->clear(); return; }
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
        if (!(technical || staged) || !document) return false;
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
        // The scene keeps most of the room: under it the Code Box takes up
        // to two fifths of the window, beside it up to two fifths too.
        const int want = std::min(vertical ? 480 : 760, whole * 2 / 5);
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
            blocksShownFor.clear();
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
            blocksShownFor.clear();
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
            ShowFileName();
            ShowSymbolColumn();
            highlighter->ClearSemantic();
            recover->setVisible(false); discardRecovery->setVisible(false);
            ScriptProjectionSnapshot snapshot;
            snapshot.state = ScriptProjectionState::NoDocument;
            blocks->PresentSnapshot(snapshot);
            blocksShownFor.clear();
            blockCanvas->Present({.diagnostic = "Open a C# behavior to see its blocks."});
            if (projectionSession) projectionSession->NoDocument();
        }
        else
        {
            identity->setText(QString::fromStdString(document->Snapshot().canonicalSourcePath.filename().string()));
            ShowFileName();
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
            // A change elsewhere, such as an object moved in the scene, leaves
            // this script as it was: its blocks are already shown.
            if (BlocksSource().empty() || BlocksSource() != blocksShownFor) StartBlocksProjection();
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

    /// The strip reads what a state means for the creator; technical details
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
        else if (text.startsWith(QLatin1String("Deleted ")) || text.startsWith(QLatin1String("Not deleted")) ||
                 text.startsWith(QLatin1String("Not added")))
            state->setText(text);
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
        // An object, a scene or a sound may have another name now.
        if (namesRest) namesRest->start();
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
        // The Code Box first, wherever it is, then the holder the dock shows.
        QPointer<QWidget> kept = holder;
        if (QPointer<QWidget> screen = widget) delete screen.data();
        if (kept) delete kept.data();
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
QWidget* CodeBoxPanel::Widget() const noexcept { return impl_->holder; }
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
void CodeBoxPanel::SetPresentation(const std::string& view,
                                   const std::string& blockDepth,
                                   bool technicalDetails)
{
    impl_->Present(view, blockDepth, technicalDetails);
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
    // The holder stays in the dock while the Code Box itself is away, so
    // filling the screen is not closing the panel.
    if (!impl_->holder || !changed) return;
    impl_->holder->installEventFilter(new Watcher(impl_->holder, std::move(changed)));
}

void CodeBoxPanel::ChooseView(const std::string& view)
{
    if (view != "blocks" && view != "split" && view != "code") return;
    impl_->chosenView = view;
    impl_->ShowView(impl_->PresentedView());
}

void CodeBoxPanel::SetBlockLook(const std::string& look)
{
    if (look == "swiss") impl_->blockCanvas->SetTheme(BlockTheme::SwissLabel);
    else if (look == "code") impl_->blockCanvas->SetTheme(BlockTheme::CodeLine);
    else if (look == "puzzle") impl_->blockCanvas->SetTheme(BlockTheme::SoftPuzzle);
    else impl_->blockCanvas->FollowEditorTheme();
}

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
void CodeBoxPanel::SetOnDeleteScript(std::function<bool(const std::string& question)> confirm,
                                     std::function<std::string(CSharpSourceDocument&)> remove)
{
    impl_->confirmDelete = std::move(confirm);
    impl_->deleteScript = std::move(remove);
    impl_->ShowDeleteState();
}

void CodeBoxPanel::SetOnNewScript(std::function<std::string()> newScript)
{
    impl_->newScript = newScript;
    impl_->blockCanvas->SetNewScriptHandler(std::move(newScript));
}
void CodeBoxPanel::SetOnStackLetGo(
    std::function<std::string(int, int, const std::string&, const std::string&)> copy)
{
    if (!copy)
    {
        impl_->blockCanvas->SetStackLetGoOutside({});
        return;
    }
    impl_->blockCanvas->SetStackLetGoOutside(
        [copy = std::move(copy)](QPoint global, const std::string& event, const std::string& code)
        { return copy(global.x(), global.y(), event, code); });
}

void CodeBoxPanel::SetSelectedObject(std::string entityId)
{
    impl_->selectedObject = std::move(entityId);
}

std::string CodeBoxPanel::CopyBlocksInto(CSharpSourceDocument& script, const std::string& event,
                                         const std::string& code)
{
    if (!impl_->blocksController) return "Open a C# behavior first.";
    // The behavior class: one derived from SagaBehavior, else the first class.
    static const std::regex behavior(R"re(\bclass\s+(\w+)\s*:\s*SagaBehavior\b)re");
    static const std::regex anyClass(R"re(\bclass\s+(\w+)\s*:)re");
    const auto text = script.Text();
    std::smatch found;
    if (!std::regex_search(text, found, behavior) && !std::regex_search(text, found, anyClass))
        return "That object's script has no behavior to copy blocks into.";
    const auto type = found[1].str();
    const BehaviorBlockOperation paste{.kind = "paste", .parentId = type + "/" + event, .value = code};
    auto failure = impl_->blocksController->Apply(script, paste);
    if (failure.empty()) return {};
    // Its behavior has no such event yet: add it, then the blocks.
    if (!impl_->blocksController->Apply(script, {.kind = "addEvent", .typeName = type, .event = event}).empty())
        return failure;
    return impl_->blocksController->Apply(script, paste);
}

void CodeBoxPanel::SetOnRemoveScript(std::function<std::string(CSharpSourceDocument&)> remove)
{
    impl_->removeScript = std::move(remove);
    impl_->ShowObjectScripts();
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

void CodeBoxPanel::SetOnPointAtObject(std::function<void(const std::string&)> pointAt)
{
    impl_->pointAtObject = std::move(pointAt);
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
    // The Symbols list answers at once; elsewhere the language
    // service lists them.
    if (!impl_->FocusSymbols()) impl_->StartLanguageRequest("symbols", false);
}

} // namespace SagaEditor
