// SPDX-License-Identifier: MPL-2.0
/// @file QtAuthoringBehaviorTests.cpp
/// @brief Qt authoring panel tests for behaviors: their settings, technical
///        details and new behaviors.

#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "QtAuthoringPanelsTestSupport.h"
#include "SagaEditor/Commands/CommandDispatcher.h"
#include "SagaEditor/Commands/CommandRegistry.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Panels/HierarchyPanel.h"
#include "SagaEditor/Panels/InspectorPanel.h"
#include "SagaEditor/Panels/KitPanel.h"
#include "SagaEditorQt/Panels/KitCardDelegate.h"
#include "SagaEditor/Panels/LocalSessionPanel.h"
#include "SagaEngine/ECS/StandardComponents.h"
#include "SagaEngine/Replay/MultiplayerRecording.h"
#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/Panels/CodeBoxPanel.h"
#include "SagaEditor/Panels/GpuTimingsPanel.h"
#include "SagaEditor/Panels/PackagesPanel.h"
#include "SagaEditor/Panels/PerformanceTransitionPanel.h"
#include "SagaEditor/Panels/ProblemsPanel.h"
#include "SagaEditor/Panels/AssetBrowserPanel.h"
#include "SagaEditor/Diagnostics/EditorDiagnosticsService.h"
#include "SagaEditor/Panels/WorldViewportPanel.h"
#include "SagaEditor/Gizmos/TransformGizmo.h"
#include "SagaEditor/Packages/PackageAuthoring.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/Tilemap.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditorQt/EditorStyle.h"
#include "SagaEditorQt/QtUIMainWindow.h"
#include "SagaEditorQt/CustomizeEditorDialog.h"
#include "SagaEditor/Shell/StudioLayout.h"
#include "SagaEditor/Workspaces/UserWorkspace.h"
#include "SagaEditor/Host/EditorHost.h"
#include "SagaEditor/Preferences/EditorPreferences.h"
#include "SagaEditor/Settings/MemoryEditorSettingsStore.h"
#include "SagaEditor/Shell/EditorShell.h"
#include "SagaEditor/Themes/ThemeRegistry.h"
#include "SagaEditor/Workspace/ProjectViewState.h"
#include "../Private/SagaEditorQt/Panels/ViewportBoxSelection.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <QAbstractButton>
#include <QTimer>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QFocusEvent>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QDialog>
#include <QGroupBox>
#include <QToolButton>
#include <QFrame>
#include <QMenuBar>
#include <QMenu>
#include <QCheckBox>
#include <QRadioButton>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QToolBar>
#include <QKeyEvent>
#include <QListWidget>
#include <QMouseEvent>
#include <QMimeData>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QPointer>
#include <QTextDocument>
#include <QTextBlock>
#include <QTextLayout>
#include <QScrollArea>
#include <QSlider>
#include <QScrollBar>
#include <QFontMetrics>
#include <QPlainTextEdit>
#include <QTextCursor>
#include <QPushButton>
#include <QScreen>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTreeWidget>
#include <QWindow>

#include <map>
#include <algorithm>
#include <set>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "../Private/SagaEditorQt/Panels/SelectionLayoutMenu.h"
using namespace QtAuthoringPanelsTestSupport;


TEST(QtAuthoringPanelsTests, InspectorShowsABehaviorsSettingsForThisObject)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    SagaEditor::CSharpSourceDocument* script = nullptr;
    for (const auto& candidate : fixture.workspace.Scripts())
        if (candidate->Snapshot().canonicalSourcePath.stem() == "DoorOpener") script = candidate.get();
    ASSERT_NE(script, nullptr);
    ASSERT_TRUE(script->ReplaceText(R"cs(using SagaEngine.Scripting;

public sealed class DoorOpener : SagaBehavior
{
    /// <summary>Measured from where the door stands closed.</summary>
    [SagaSetting("m", Min = 0, Max = 10)]
    public float OpeningDistance = 3;
}
)cs"));
    inspector.SetDetail(SagaEditor::InspectorDetail::Standard);
    QApplication::processEvents();
    auto* widget = inspector.Widget();
    auto* distance = widget->findChild<QDoubleSpinBox*>("SagaInspectorSetting.OpeningDistance");
    ASSERT_NE(distance, nullptr) << "the setting shows under its behavior";
    EXPECT_EQ(widget->findChild<QLabel*>("SagaInspectorSetting.OpeningDistanceLabel")->text(),
              QStringLiteral("Opening distance"));
    EXPECT_DOUBLE_EQ(distance->value(), 3.0);
    EXPECT_EQ(distance->suffix(), QStringLiteral(" m"));
    EXPECT_NE(widget->findChild<QSlider*>("SagaInspectorSetting.OpeningDistanceSlider"), nullptr);
    auto* reset = widget->findChild<QToolButton*>("SagaInspectorSetting.OpeningDistanceReset");
    ASSERT_NE(reset, nullptr);
    EXPECT_FALSE(reset->isVisibleTo(widget)) << "nothing to reset while the default is used";
    EXPECT_FALSE(widget->findChild<QLabel*>("SagaInspectorSetting.OpeningDistanceDefault")->isVisibleTo(widget));

    // A changed value is this object's own; the script keeps its default.
    distance->setValue(2.0);
    QApplication::processEvents();
    const auto own = [&]
    {
        const auto& components = fixture.workspace.ActiveScene()->FindEntity("door")->components;
        return std::find_if(components.begin(), components.end(),
            [](const auto& component) { return component.type == "BehaviorAttachment"; })->canonicalProperties;
    };
    EXPECT_NE(own().find("\"OpeningDistance\":2"), std::string::npos) << own();
    EXPECT_NE(script->Text().find("OpeningDistance = 3;"), std::string::npos);
    EXPECT_TRUE(reset->isVisibleTo(widget));
    EXPECT_EQ(widget->findChild<QLabel*>("SagaInspectorSetting.OpeningDistanceDefault")->text(),
              QStringLiteral("Default 3 m"));
    reset->click();
    QApplication::processEvents();
    EXPECT_EQ(own().find("OpeningDistance"), std::string::npos) << own();
    EXPECT_DOUBLE_EQ(distance->value(), 3.0);
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, TwoObjectsWithOneBehaviorShowEachTheirOwnValue)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    SagaEditor::CSharpSourceDocument* script = nullptr;
    for (const auto& candidate : fixture.workspace.Scripts())
        if (candidate->Snapshot().canonicalSourcePath.stem() == "DoorOpener") script = candidate.get();
    ASSERT_NE(script, nullptr);
    ASSERT_TRUE(script->ReplaceText(R"cs(using SagaEngine.Scripting;

public sealed class DoorOpener : SagaBehavior
{
    [SagaSetting("m", Min = 0, Max = 10)]
    public float OpeningDistance = 3;
}
)cs"));
    std::optional<std::string> second;
    {
        SagaEditor::SceneDocumentTransaction edit(*fixture.workspace.ActiveScene(), journal);
        ASSERT_TRUE(edit.RenameEntity("door", "Door A"));
        second = edit.DuplicateEntity("door");
        ASSERT_TRUE(second.has_value());
        ASSERT_TRUE(edit.RenameEntity(*second, "Door B"));
    }
    inspector.SetDetail(SagaEditor::InspectorDetail::Standard);
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    QApplication::processEvents();
    auto* widget = inspector.Widget();
    ASSERT_NE(widget->findChild<QLabel*>("SagaInspectorSettingUsers"), nullptr);
    auto* table = widget->findChild<QWidget*>("SagaInspectorSettingsByObject");
    auto* note = widget->findChild<QLabel*>("SagaInspectorSettingScopeText");
    ASSERT_TRUE(table && note);
    EXPECT_FALSE(table->isVisibleTo(widget)) << "nothing to compare while both keep the default";
    EXPECT_EQ(note->text(), QStringLiteral("The shared behavior stays unchanged."));

    auto* distance = widget->findChild<QDoubleSpinBox*>("SagaInspectorSetting.OpeningDistance");
    ASSERT_NE(distance, nullptr);
    distance->setValue(2.0);
    QApplication::processEvents();
    table = widget->findChild<QWidget*>("SagaInspectorSettingsByObject");
    ASSERT_NE(table, nullptr);
    EXPECT_TRUE(table->isVisibleTo(widget));
    auto* title = table->findChild<QLabel*>("SagaInspectorByObjectTitle.OpeningDistance");
    ASSERT_NE(title, nullptr);
    EXPECT_EQ(title->text(), QStringLiteral("OPENING DISTANCE BY OBJECT"));
    QStringList rows;
    for (auto* row : table->findChildren<QFrame*>("SagaInspectorByObjectRow"))
        rows << row->findChild<QToolButton*>("SagaInspectorByObjectName")->text() + QLatin1Char(' ') +
                    row->findChild<QLabel*>("SagaInspectorByObjectSource")->text() + QLatin1Char(' ') +
                    row->findChild<QLabel*>("SagaInspectorByObjectValue")->text();
    EXPECT_EQ(rows, (QStringList{"Door A Custom 2 m", "Door B Default 3 m"}));

    auto* scope = widget->findChild<QComboBox*>("SagaInspectorSettingScope");
    ASSERT_NE(scope, nullptr);
    scope->setCurrentIndex(1);
    note = widget->findChild<QLabel*>("SagaInspectorSettingScopeText");
    EXPECT_TRUE(note->text().startsWith("Changes go into the script"));

    // A name selects that object.
    for (auto* row : table->findChildren<QFrame*>("SagaInspectorByObjectRow"))
        if (row->property("sagaEntity").toString().toStdString() == *second)
            row->findChild<QToolButton*>("SagaInspectorByObjectName")->click();
    QApplication::processEvents();
    ASSERT_EQ(selection.GetAll().size(), 1u);
    EXPECT_EQ(selection.GetAll().front(), SagaEditor::SceneSelectionId("main", *second));
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ABehaviorsSettingsLinkToTheirLineOfCSharp)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    const SagaEditor::CSharpSourceDocument* opened = nullptr;
    std::uint32_t openedLine = 0;
    inspector.SetOpenScriptHandler([&](SagaEditor::CSharpSourceDocument& script) { opened = &script; openedLine = 0; });
    inspector.SetOpenScriptLineHandler([&](SagaEditor::CSharpSourceDocument& script, std::uint32_t line)
    {
        opened = &script;
        openedLine = line;
    });
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    SagaEditor::CSharpSourceDocument* script = nullptr;
    for (const auto& candidate : fixture.workspace.Scripts())
        if (candidate->Snapshot().canonicalSourcePath.stem() == "DoorOpener") script = candidate.get();
    ASSERT_NE(script, nullptr);
    ASSERT_TRUE(script->ReplaceText(R"cs(using SagaEngine.Scripting;

public sealed class DoorOpener : SagaBehavior
{
    [SagaSetting("m", Min = 0, Max = 10)]
    public float OpeningDistance = 3;
    [SagaSetting("m/s", Min = 0, Max = 10)]
    public float Speed = 3;
}
)cs"));
    inspector.SetDetail(SagaEditor::InspectorDetail::Standard);
    QApplication::processEvents();
    auto* widget = inspector.Widget();
    auto* file = widget->findChild<QToolButton*>("SagaInspectorSourceFile");
    auto* line = widget->findChild<QToolButton*>("SagaInspectorSourceLine");
    ASSERT_NE(file, nullptr);
    ASSERT_NE(line, nullptr);
    EXPECT_EQ(file->text(), QStringLiteral("DoorOpener.cs"));
    EXPECT_EQ(line->text(), QStringLiteral("Line 6")) << "the first setting's field";

    // The line follows the setting being worked on.
    widget->resize(320, 600);
    widget->show();
    widget->activateWindow();
    auto* speed = widget->findChild<QDoubleSpinBox*>("SagaInspectorSetting.Speed");
    ASSERT_NE(speed, nullptr);
    speed->setFocus();
    QApplication::processEvents();
    EXPECT_EQ(line->text(), QStringLiteral("Line 8"));
    line->click();
    EXPECT_EQ(opened, script);
    EXPECT_EQ(openedLine, 8u) << "the line opens the C# there";
    file->click();
    EXPECT_EQ(opened, script);
    EXPECT_EQ(openedLine, 0u) << "the file opens the C# as it is";
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, TechnicalDetailsListTheScriptsSymbolsBesideItsCode)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetOpenScriptHandler([](SagaEditor::CSharpSourceDocument&) {});
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    SagaEditor::CSharpSourceDocument* script = nullptr;
    for (const auto& candidate : fixture.workspace.Scripts())
        if (candidate->Snapshot().canonicalSourcePath.stem() == "DoorOpener") script = candidate.get();
    ASSERT_NE(script, nullptr);
    ASSERT_TRUE(script->ReplaceText(R"cs(using SagaEngine.Scripting;

public sealed class DoorOpener : SagaBehavior
{
    private bool closed = true;

    public void OnStart()
    {
    }

    public override void OnUpdate(float deltaTime)
    {
        Self.Rotate(0, 90 * deltaTime, 0);
    }
}
)cs"));
    SagaEditor::CodeBoxPanel codeBox;
    codeBox.SetUndoRedoStack(&journal);
    codeBox.SetDocumentWorkspace(&fixture.workspace);
    codeBox.OnInit();
    codeBox.OpenScript(*script);
    auto* widget = codeBox.Widget();
    widget->resize(900, 420);
    widget->show();
    widget->activateWindow();
    auto* symbols = widget->findChild<QWidget*>("CodeBoxSymbols");
    auto* list = widget->findChild<QListWidget*>("CodeBoxSymbolList");
    auto* filter = widget->findChild<QLineEdit*>("CodeBoxSymbolFilter");
    auto* editor = widget->findChild<QPlainTextEdit*>("CodeBoxCSharpEditor");
    ASSERT_NE(symbols, nullptr);
    ASSERT_NE(list, nullptr);
    ASSERT_NE(filter, nullptr);
    ASSERT_NE(editor, nullptr);

    codeBox.SetPresentation("code", "low", false);
    QApplication::processEvents();
    EXPECT_TRUE(symbols->isHidden()) << "Saga Studio keeps the code alone";

    codeBox.SetPresentation("code", "low", true);
    QApplication::processEvents();
    ASSERT_FALSE(symbols->isHidden()) << "technical details list the symbols";
    QStringList rows;
    for (int row = 0; row < list->count(); ++row)
        rows << QStringLiteral("%1 %2").arg(list->item(row)->text()).arg(list->item(row)->data(Qt::UserRole + 1).toInt());
    EXPECT_EQ(rows, (QStringList{"DoorOpener 3", "closed 5", "OnStart() 7", "OnUpdate(float) 11"}));

    // A row takes the code to its line.
    list->setFocus();
    list->setCurrentRow(3);
    Q_EMIT list->itemActivated(list->item(3));
    QApplication::processEvents();
    EXPECT_EQ(editor->textCursor().blockNumber() + 1, 11);
    EXPECT_TRUE(editor->hasFocus());
    // The list follows the caret.
    editor->setTextCursor(QTextCursor(editor->document()->findBlockByNumber(6)));
    QApplication::processEvents();
    ASSERT_NE(list->currentItem(), nullptr);
    EXPECT_EQ(list->currentItem()->text(), QStringLiteral("OnStart()"));

    // Ctrl+T (and Go to Symbol in File) puts the keyboard in the filter.
    codeBox.RequestSymbols();
    EXPECT_TRUE(filter->hasFocus());
    filter->setText(QStringLiteral("upd"));
    int shown = 0;
    for (int row = 0; row < list->count(); ++row) shown += list->item(row)->isHidden() ? 0 : 1;
    EXPECT_EQ(shown, 1);
    Q_EMIT filter->returnPressed();
    EXPECT_EQ(editor->textCursor().blockNumber() + 1, 11) << "Enter goes to the first match";

    // Typing reads the list again.
    editor->moveCursor(QTextCursor::End);
    editor->insertPlainText("// end\n");
    auto text = editor->toPlainText();
    text.replace(QStringLiteral("public void OnStart()"), QStringLiteral("public void OnBegin()"));
    editor->setPlainText(text);
    for (int wait = 0; wait < 40; ++wait)
    {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    bool renamed = false;
    for (int row = 0; row < list->count(); ++row) renamed = renamed || list->item(row)->text() == QStringLiteral("OnBegin()");
    EXPECT_TRUE(renamed);
    codeBox.OnShutdown();
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, TechnicalDetailsSayWhereABehaviorsCodeComesFrom)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    SagaEditor::CSharpSourceDocument* asked = nullptr;
    std::string askedSymbol;
    inspector.SetOpenScriptHandler([](SagaEditor::CSharpSourceDocument&) {});
    inspector.SetFindReferencesHandler([&](SagaEditor::CSharpSourceDocument& script, const std::string& symbol)
    {
        asked = &script;
        askedSymbol = symbol;
    });
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    SagaEditor::CSharpSourceDocument* script = nullptr;
    for (const auto& candidate : fixture.workspace.Scripts())
        if (candidate->Snapshot().canonicalSourcePath.stem() == "DoorOpener") script = candidate.get();
    ASSERT_NE(script, nullptr);
    ASSERT_TRUE(script->ReplaceText("using SagaEngine.Scripting;\n\npublic sealed class DoorOpener : SagaBehavior\n{\n}\n"));
    auto* widget = inspector.Widget();

    inspector.SetDetail(SagaEditor::InspectorDetail::Standard);
    QApplication::processEvents();
    EXPECT_EQ(widget->findChild<QWidget*>("SagaInspectorSource"), nullptr) << "Saga Studio keeps its own link";

    inspector.SetDetail(SagaEditor::InspectorDetail::Complete);
    QApplication::processEvents();
    auto* origin = widget->findChild<QLabel*>("SagaInspectorSourceOrigin");
    auto* users = widget->findChild<QLabel*>("SagaInspectorSourceUsers");
    auto* references = widget->findChild<QToolButton*>("SagaInspectorFindReferences");
    ASSERT_TRUE(origin && users && references);
    EXPECT_EQ(origin->text(), QStringLiteral("C#  /  Project"));
    EXPECT_EQ(users->text(), QStringLiteral("Attached to 1 object"));
    references->click();
    EXPECT_EQ(asked, script);
    EXPECT_EQ(askedSymbol, "DoorOpener");
    inspector.OnShutdown();

    // The Code Box puts the caret on the type; without code help it says so.
    SagaEditor::CodeBoxPanel codeBox;
    codeBox.SetUndoRedoStack(&journal);
    codeBox.SetDocumentWorkspace(&fixture.workspace);
    codeBox.OnInit();
    codeBox.OpenScript(*script);
    EXPECT_FALSE(codeBox.FindReferences("DoorOpener"));
    auto* editor = codeBox.Widget()->findChild<QPlainTextEdit*>("CodeBoxCSharpEditor");
    auto* state = codeBox.Widget()->findChild<QLabel*>("CodeBoxState");
    ASSERT_TRUE(editor && state);
    EXPECT_EQ(editor->textCursor().blockNumber() + 1, 3);
    EXPECT_EQ(editor->textCursor().positionInBlock(), static_cast<int>(std::string("public sealed class ").size()));
    EXPECT_EQ(state->text(), QStringLiteral("Find references waits for code help to start"));
    codeBox.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ADistanceSettingShowsItsRangeInTheScene)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    std::string ringEntity;
    std::optional<float> ringMeters;
    inspector.SetShowRangeHandler([&](const std::string& entity, std::optional<float> meters)
    {
        ringEntity = entity;
        ringMeters = meters;
    });
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    SagaEditor::CSharpSourceDocument* script = nullptr;
    for (const auto& candidate : fixture.workspace.Scripts())
        if (candidate->Snapshot().canonicalSourcePath.stem() == "DoorOpener") script = candidate.get();
    ASSERT_NE(script, nullptr);
    ASSERT_TRUE(script->ReplaceText(R"cs(using SagaEngine.Scripting;

public sealed class DoorOpener : SagaBehavior
{
    [SagaSetting("m", Min = 0, Max = 10)]
    public float OpeningDistance = 3;
    [SagaSetting("m/s", Min = 0, Max = 10)]
    public float Speed = 3;
}
)cs"));
    inspector.SetDetail(SagaEditor::InspectorDetail::Standard);
    QApplication::processEvents();
    auto* widget = inspector.Widget();
    auto* shown = widget->findChild<QCheckBox*>("SagaInspectorSetting.OpeningDistanceRange");
    ASSERT_NE(shown, nullptr) << "a distance can be seen in the scene";
    EXPECT_EQ(widget->findChild<QCheckBox*>("SagaInspectorSetting.SpeedRange"), nullptr)
        << "a speed is not a distance";
    EXPECT_TRUE(shown->isChecked()) << "the first distance shows at first";
    EXPECT_EQ(ringEntity, "door");
    ASSERT_TRUE(ringMeters.has_value());
    EXPECT_FLOAT_EQ(*ringMeters, 3.0f);

    widget->findChild<QDoubleSpinBox*>("SagaInspectorSetting.OpeningDistance")->setValue(4.5);
    QApplication::processEvents();
    ASSERT_TRUE(ringMeters.has_value());
    EXPECT_FLOAT_EQ(*ringMeters, 4.5f) << "the ring follows the value";

    shown->click();
    EXPECT_FALSE(ringMeters.has_value()) << "turned off, the ring goes";
    shown->click();
    ASSERT_TRUE(ringMeters.has_value());

    selection.ClearSelection();
    QApplication::processEvents();
    EXPECT_FALSE(ringMeters.has_value()) << "nothing selected, nothing drawn";
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, InspectorReadsAddressesAsWords)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    ASSERT_TRUE(journal.CanUndo());
    {
        SagaEditor::SceneDocumentTransaction transaction(*fixture.workspace.ActiveScene(), journal);
        ASSERT_TRUE(transaction.SetComponentProperty("door", "BehaviorAttachment", "requiredCapabilities",
            R"(["Gameplay.State.ReadWrite","World.Transform.ReadWrite","Gameplay.Input.Read"])"));
    }
    QApplication::processEvents();
    auto* widget = inspector.Widget();

    inspector.SetDetail(SagaEditor::InspectorDetail::Standard);
    auto* script = widget->findChild<QLabel*>("SagaInspectorTitleBehaviorAttachment");
    ASSERT_NE(script, nullptr);
    EXPECT_EQ(script->text(), QStringLiteral("Door Opener"));
    EXPECT_EQ(script->toolTip(), QStringLiteral("behavior://project/door-opener"))
        << "the address stays one hover away";
    EXPECT_EQ(widget->findChild<QWidget*>("SagaInspectorBehaviorAttachment.attachmentId"), nullptr)
        << "the behavior is not named a third time";
    auto* uses = widget->findChild<QLabel*>("SagaInspectorBehaviorAttachment.requiredCapabilities");
    ASSERT_NE(uses, nullptr);
    EXPECT_EQ(uses->text(), QStringLiteral("Changes game state and object positions; reads player input"));
    EXPECT_EQ(widget->findChild<QLabel*>("SagaInspectorBehaviorAttachment.instanceConfigurationLabel"), nullptr)
        << "empty settings show nothing";
    for (auto* label : widget->findChildren<QLabel*>())
        EXPECT_FALSE(label->text().contains(QStringLiteral("://")) || label->text().startsWith(QLatin1Char('[')))
            << label->text().toStdString() << " is engine wording";

    inspector.SetDetail(SagaEditor::InspectorDetail::Complete);
    auto* address = widget->findChild<QLineEdit*>("SagaInspectorBehaviorAttachment.behaviorModuleId");
    ASSERT_NE(address, nullptr) << "technical details edit the address itself";
    EXPECT_EQ(address->text(), QStringLiteral("behavior://project/door-opener"));
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, InspectorAddsEditsAndRemovesComponents)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    auto* widget = inspector.Widget();
    const auto hasLight = [&]
    {
        const auto& components = fixture.workspace.ActiveScene()->FindEntity("door")->components;
        return std::any_of(components.begin(), components.end(),
            [](const auto& component) { return component.type == "DirectionalLight"; });
    };
    auto* add = widget->findChild<QToolButton*>("SagaInspectorAddComponent");
    ASSERT_NE(add, nullptr);
    ASSERT_NE(add->menu(), nullptr);
    auto* addLight = add->menu()->findChild<QAction*>("saga.inspector.add.DirectionalLight");
    ASSERT_NE(addLight, nullptr);
    addLight->trigger();
    QApplication::processEvents();
    ASSERT_TRUE(hasLight());
    EXPECT_EQ(journal.GetUndoLabel(), "Add Component");

    auto* intensity = widget->findChild<QDoubleSpinBox*>("SagaInspectorDirectionalLight.intensity");
    auto* shadows = widget->findChild<QCheckBox*>("SagaInspectorDirectionalLight.castsShadows");
    auto* colorRed = widget->findChild<QDoubleSpinBox*>("SagaInspectorDirectionalLight.color0");
    ASSERT_NE(intensity, nullptr);
    ASSERT_NE(shadows, nullptr);
    ASSERT_NE(colorRed, nullptr);
    EXPECT_DOUBLE_EQ(intensity->value(), 1.0);
    EXPECT_TRUE(shadows->isChecked());

    intensity->setValue(3.0);
    QApplication::processEvents();
    EXPECT_EQ(journal.GetUndoLabel(), "Edit Light") << "Edit menu speaks the creator's words";
    EXPECT_EQ(widget->findChild<QDoubleSpinBox*>("SagaInspectorDirectionalLight.intensity"), intensity)
        << "a value edit keeps the editors in place";
    shadows->setChecked(false);
    colorRed->setValue(0.5);
    QApplication::processEvents();
    const auto light = [&]
    {
        const auto& components = fixture.workspace.ActiveScene()->FindEntity("door")->components;
        return std::find_if(components.begin(), components.end(),
            [](const auto& component) { return component.type == "DirectionalLight"; })->canonicalProperties;
    };
    EXPECT_NE(light().find("\"castsShadows\":false"), std::string::npos) << light();
    EXPECT_NE(light().find("0.5"), std::string::npos) << light();

    journal.Undo();
    QApplication::processEvents();
    EXPECT_DOUBLE_EQ(colorRed->value(), 1.0) << "undo shows the stored value";

    // Remove is in the section's menu, beside its title.
    auto* remove = widget->findChild<QAction*>("saga.inspector.remove.DirectionalLight");
    ASSERT_NE(remove, nullptr);
    remove->trigger();
    QApplication::processEvents();
    EXPECT_FALSE(hasLight());
    EXPECT_EQ(widget->findChild<QDoubleSpinBox*>("SagaInspectorDirectionalLight.intensity"), nullptr);
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, EachBehaviorChoosesHowDeepItIsWorkedOn)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.SetOpenScriptHandler([](SagaEditor::CSharpSourceDocument&) {});
    std::map<std::string, std::string> kept;
    std::vector<std::pair<std::string, bool>> chosen;
    inspector.SetBehaviorDepthHandlers(
        [&kept](const std::string& moduleId) { return kept.contains(moduleId) ? kept[moduleId] : std::string("settings"); },
        [&](SagaEditor::CSharpSourceDocument* script, const std::string& moduleId, const std::string& depth)
        {
            kept[moduleId] = depth;
            chosen.emplace_back(depth, script != nullptr);
        });
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    QApplication::processEvents();
    ASSERT_EQ(inspector.AddBehavior("door opener"), "");
    QApplication::processEvents();

    auto* root = inspector.Widget();
    EXPECT_EQ(root->findChild<QToolButton*>("SagaInspectorEditBehavior"), nullptr)
        << "the depth choice takes the place of Edit";
    const auto depth = [root](const char* id)
    { return root->findChild<QToolButton*>(QStringLiteral("SagaInspectorBehaviorDepth.%1").arg(QString::fromLatin1(id))); };
    ASSERT_TRUE(depth("settings") && depth("blocks") && depth("code"));
    EXPECT_EQ(depth("code")->text(), QStringLiteral("C#"));
    EXPECT_TRUE(depth("settings")->isChecked()) << "a new behavior starts with its settings";
    EXPECT_TRUE(depth("blocks")->isEnabled()) << "its script is there to open";
    depth("blocks")->click();
    ASSERT_EQ(chosen.size(), 1u);
    EXPECT_EQ(chosen[0], (std::pair<std::string, bool>{"blocks", true}));
    EXPECT_EQ(kept["behavior://project/door-opener"], "blocks");

    // The choice belongs to the behavior: the next look shows it again.
    selection.ClearSelection();
    QApplication::processEvents();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    QApplication::processEvents();
    ASSERT_NE(depth("blocks"), nullptr);
    EXPECT_TRUE(depth("blocks")->isChecked());
    depth("settings")->click();
    EXPECT_EQ(chosen.back().first, "settings");
    inspector.OnShutdown();
}

TEST(QtAuthoringPanelsTests, InspectorNewBehaviorWritesAttachesAndOpensTheScript)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::InspectorPanel inspector;
    SagaEditor::CodeBoxPanel codeBox;
    codeBox.SetUndoRedoStack(&journal);
    codeBox.SetDocumentWorkspace(&fixture.workspace);
    codeBox.OnInit();
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    int opened = 0;
    inspector.SetOpenScriptHandler([&](SagaEditor::CSharpSourceDocument& script)
    { ++opened; codeBox.OpenScript(script); });
    inspector.OnInit();
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    QApplication::processEvents();

    auto* add = inspector.Widget()->findChild<QToolButton*>("SagaInspectorAddComponent");
    ASSERT_NE(add, nullptr);
    auto* newBehavior = add->menu()->findChild<QAction*>("saga.inspector.add.behavior");
    ASSERT_NE(newBehavior, nullptr);
    EXPECT_TRUE(newBehavior->isEnabled());

    EXPECT_EQ(inspector.AddBehavior("door opener"), "");
    QApplication::processEvents();
    std::ifstream file(fixture.root / "Scripts/DoorOpener.cs", std::ios::binary);
    const std::string source{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    EXPECT_NE(source.find("public sealed class DoorOpener : SagaBehavior"), std::string::npos) << source;
    const auto& components = fixture.workspace.ActiveScene()->FindEntity("door")->components;
    const auto attachment = std::find_if(components.begin(), components.end(),
        [](const auto& component) { return component.type == "BehaviorAttachment"; });
    ASSERT_NE(attachment, components.end());
    EXPECT_NE(attachment->canonicalProperties.find("behavior://project/door-opener"), std::string::npos);
    EXPECT_NE(attachment->canonicalProperties.find("attachment://door/door-opener"), std::string::npos);
    EXPECT_EQ(journal.GetUndoLabel(), "Add Component");
    EXPECT_EQ(opened, 1);
    auto* selector = codeBox.Widget()->findChild<QTabBar*>(QStringLiteral("CodeBoxScriptTabs"));
    ASSERT_NE(selector, nullptr);
    EXPECT_EQ(selector->tabText(selector->currentIndex()), QStringLiteral("DoorOpener.cs"));

    // An object runs several behaviors: the entry stays on, the same script
    // twice is refused, and a second script gets its own section.
    add = inspector.Widget()->findChild<QToolButton*>("SagaInspectorAddComponent");
    EXPECT_TRUE(add->menu()->findChild<QAction*>("saga.inspector.add.behavior")->isEnabled());
    EXPECT_FALSE(inspector.AddBehavior("door opener").empty());
    EXPECT_FALSE(inspector.AddBehavior("??").empty());
    EXPECT_EQ(inspector.AddBehavior("key holder"), "");
    QApplication::processEvents();
    const auto behaviorCount = [&]
    {
        const auto& now = fixture.workspace.ActiveScene()->FindEntity("door")->components;
        return std::count_if(now.begin(), now.end(),
            [](const auto& component) { return component.type == "BehaviorAttachment"; });
    };
    EXPECT_EQ(behaviorCount(), 2);
    const auto titles = inspector.Widget()->findChildren<QLabel*>("SagaInspectorTitleBehaviorAttachment");
    ASSERT_EQ(titles.size(), 2);
    EXPECT_EQ(titles[0]->text(), QStringLiteral("Door Opener"));
    EXPECT_EQ(titles[1]->text(), QStringLiteral("Key Holder"));

    // Remove takes away that one script and leaves the other.
    const auto removes = inspector.Widget()->findChildren<QAction*>("saga.inspector.remove.BehaviorAttachment");
    ASSERT_EQ(removes.size(), 2);
    removes[1]->trigger();
    QApplication::processEvents();
    EXPECT_EQ(behaviorCount(), 1);
    const auto& left = fixture.workspace.ActiveScene()->FindEntity("door")->components;
    const auto kept = std::find_if(left.begin(), left.end(),
        [](const auto& component) { return component.type == "BehaviorAttachment"; });
    ASSERT_NE(kept, left.end());
    EXPECT_NE(kept->canonicalProperties.find("attachment://door/door-opener"), std::string::npos);
    inspector.OnShutdown();
    codeBox.OnShutdown();
}

TEST(QtAuthoringPanelsTests, HierarchyCardsShowEveryObjectAndFollowTheSelection)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::HierarchyPanel hierarchy;
    hierarchy.SetDocumentWorkspace(&fixture.workspace);
    hierarchy.SetSelectionManager(&selection);
    hierarchy.SetUndoRedoStack(&journal);
    hierarchy.OnInit();
    auto* cards = hierarchy.Widget()->findChild<QListWidget*>("SagaHierarchyCards");
    auto* tree = hierarchy.Widget()->findChild<QTreeWidget*>("SagaHierarchyTree");
    ASSERT_NE(cards, nullptr);
    ASSERT_NE(tree, nullptr);
    EXPECT_FALSE(hierarchy.CardView()) << "the tree is the default";
    EXPECT_FALSE(cards->isVisibleTo(hierarchy.Widget()));

    hierarchy.SetCardView(true);
    EXPECT_TRUE(cards->isVisibleTo(hierarchy.Widget()));
    EXPECT_FALSE(tree->isVisibleTo(hierarchy.Widget()));
    ASSERT_EQ(cards->count(), 2) << "nested objects are cards too";
    // Every card is wide enough for a name such as MainCamera; cards used
    // to take the first card's size and cut the rest to "Grou...".
    EXPECT_FALSE(cards->uniformItemSizes());
    EXPECT_GE(cards->gridSize().width(),
        QFontMetrics(cards->font()).horizontalAdvance(QStringLiteral("MainCamera")));
    EXPECT_GE(cards->iconSize().width(), 40);
    const auto door = cards->findItems(QStringLiteral("Door"), Qt::MatchExactly);
    ASSERT_EQ(door.size(), 1);
    EXPECT_FALSE(door.front()->icon().isNull());
    EXPECT_TRUE(door.front()->toolTip().contains(QStringLiteral("inside Root")));

    // A click on a card selects the object everywhere, and back.
    cards->setCurrentItem(door.front());
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", "door"));
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "root"));
    ASSERT_EQ(cards->selectedItems().size(), 1);
    EXPECT_EQ(cards->selectedItems().front()->text(), QStringLiteral("Root"));

    // The same Duplicate works on the selected card, and the new card appears.
    auto* duplicate = cards->findChild<QAction*>("saga.hierarchy.duplicate");
    if (!duplicate) duplicate = tree->findChild<QAction*>("saga.hierarchy.duplicate");
    ASSERT_NE(duplicate, nullptr);
    EXPECT_TRUE(cards->actions().contains(duplicate)) << "shortcuts work while the cards have focus";
    cards->setCurrentItem(cards->findItems(QStringLiteral("Door"), Qt::MatchExactly).front());
    duplicate->trigger();
    EXPECT_EQ(cards->count(), 3);
    EXPECT_EQ(cards->findItems(QStringLiteral("Door (1)"), Qt::MatchExactly).size(), 1);

    auto* search = hierarchy.Widget()->findChild<QLineEdit*>();
    ASSERT_NE(search, nullptr);
    search->setText(QStringLiteral("root"));
    EXPECT_FALSE(cards->findItems(QStringLiteral("Root"), Qt::MatchExactly).front()->isHidden());
    EXPECT_TRUE(cards->findItems(QStringLiteral("Door"), Qt::MatchExactly).front()->isHidden());
    search->clear();

    hierarchy.SetCardView(false);
    EXPECT_TRUE(tree->isVisibleTo(hierarchy.Widget()));
    EXPECT_FALSE(cards->isVisibleTo(hierarchy.Widget()));
    hierarchy.OnShutdown();
}

TEST(QtAuthoringPanelsTests, TechnicalDetailsSourceCardCountsTheObjectsThatRunTheScript)
{
    (void)Application();
    Fixture fixture;
    // The door runs the script by its class and the root by its file name.
    const std::string behavior = R"(,{"type":"BehaviorAttachment","attachmentId":"attachment://%1","behaviorModuleId":"%2","instanceConfiguration":{},"requiredCapabilities":[],"enabled":true})";
    const auto attach = [&](const std::string& entity, const std::string& module)
    {
        auto text = behavior;
        text.replace(text.find("%1"), 2, entity);
        text.replace(text.find("%2"), 2, module);
        return text;
    };
    const std::string transform = R"({"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]})";
    Write(fixture.root / "Scene.sagascene",
        R"({"schemaVersion":1,"sceneId":"main","entities":[{"entityId":"root","name":"Root","components":[)" + transform +
        attach("root/door", "behavior://project/door") +
        R"(]},{"entityId":"door","parentEntityId":"root","name":"Door","components":[)" + transform +
        attach("door/opening-door", "behavior://project/opening-door") +
        R"(]},{"entityId":"lamp","name":"Lamp","components":[)" + transform + R"(]}]})");
    Write(fixture.root / "Scripts/Door.cs",
        "using SagaEngine.Scripting;\n\npublic sealed class OpeningDoor : SagaBehavior\n{\n}\n");
    ASSERT_TRUE(fixture.workspace.OpenProject(fixture.root));
    ASSERT_NE(fixture.workspace.ActiveScene(), nullptr);
    ASSERT_EQ(fixture.workspace.Scripts().size(), 1U);

    SagaEditor::CodeBoxPanel codeBox;
    codeBox.SetDocumentWorkspace(&fixture.workspace);
    codeBox.OnInit();
    codeBox.SetPresentation("code", "low", true);
    codeBox.OpenScript(*fixture.workspace.Scripts().front());
    auto* widget = codeBox.Widget();
    widget->resize(900, 480);
    widget->show();
    QApplication::processEvents();
    auto* card = widget->findChild<QWidget*>(QStringLiteral("CodeBoxSource"));
    auto* kind = widget->findChild<QLabel*>(QStringLiteral("CodeBoxSourceKind"));
    auto* users = widget->findChild<QLabel*>(QStringLiteral("CodeBoxSourceUsers"));
    auto* references = widget->findChild<QPushButton*>(QStringLiteral("CodeBoxSourceFindReferences"));
    auto* editor = widget->findChild<QPlainTextEdit*>(QStringLiteral("CodeBoxCSharpEditor"));
    ASSERT_TRUE(card && kind && users && references && editor);
    EXPECT_TRUE(card->isVisible()) << "technical details show it under the Symbols";
    EXPECT_EQ(kind->text(), QStringLiteral("C#  /  Project"));
    EXPECT_EQ(users->text(), QStringLiteral("Attached to 2 objects"));
    EXPECT_TRUE(users->toolTip().contains(QStringLiteral("Door")));
    EXPECT_TRUE(users->toolTip().contains(QStringLiteral("Root")));
    EXPECT_FALSE(users->toolTip().contains(QStringLiteral("Lamp")));

    ASSERT_TRUE(references->isEnabled());
    references->click();
    QApplication::processEvents();
    EXPECT_EQ(editor->textCursor().blockNumber(), 2) << "the class it looks for";
    codeBox.OnShutdown();
}

TEST(QtAuthoringPanelsTests, NewBehaviorRightAfterANewPartLandsOnThatPart)
{
    // Making the C# file refreshes the Hierarchy. Its rows were rebuilt with
    // the selection cleared, so the behavior went to no object and Saga said
    // "This object already runs ..." while the new script stayed behind.
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::HierarchyPanel hierarchy;
    hierarchy.SetDocumentWorkspace(&fixture.workspace);
    hierarchy.SetSelectionManager(&selection);
    hierarchy.SetUndoRedoStack(&journal);
    hierarchy.OnInit();
    hierarchy.SetCardView(true);
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.OnInit();
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    const auto items = SagaEditor::SagaKitItems();
    const auto cube = std::find_if(items.begin(), items.end(),
        [](const auto& item) { return item.key == "saga/object.cube"; });
    ASSERT_NE(cube, items.end());
    const auto behaviors = [&](const std::string& id)
    {
        const auto& components = scene->FindEntity(id)->components;
        return std::count_if(components.begin(), components.end(),
            [](const auto& component) { return component.type == "BehaviorAttachment"; });
    };
    for (const char* name : {"hey", "test"})
    {
        const auto placed = SagaEditor::PlaceKitItem(fixture.workspace, journal, *cube, std::nullopt);
        ASSERT_TRUE(placed.entityId.has_value());
        selection.SetSelection(SagaEditor::SceneSelectionId("main", *placed.entityId));
        QApplication::processEvents();
        EXPECT_EQ(inspector.AddBehavior(name), "") << name;
        EXPECT_EQ(behaviors(*placed.entityId), 1) << name;
        EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", *placed.entityId))
            << "the part stays selected";
    }
    // The same name twice is refused before anything is written.
    EXPECT_EQ(inspector.AddBehavior("test"), "This object already runs Test.");
    inspector.OnShutdown();
    hierarchy.OnShutdown();
}
