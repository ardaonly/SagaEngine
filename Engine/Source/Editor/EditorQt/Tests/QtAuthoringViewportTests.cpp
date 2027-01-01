// SPDX-License-Identifier: MPL-2.0
/// @file QtAuthoringViewportTests.cpp
/// @brief Qt authoring panel tests for the scene viewport, its canvas and tiles.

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


TEST(QtAuthoringPanelsTests, ViewportDistinguishesModifiedMissesDragsAndPlainClicks)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::WorldViewportPanel viewport;
    const std::vector<SagaEditor::SelectableId> group{
        SagaEditor::SceneSelectionId("main", "door"), SagaEditor::SceneSelectionId("main", "root")};
    selection.SetSelection(group);
    viewport.SetDocumentWorkspace(&fixture.workspace);
    viewport.SetSelectionManager(&selection);
    viewport.OnInit();
    auto* surface = viewport.Widget();
    surface->resize(800, 600);
    const QPointF start(20, 20);
    const auto send = [&](QEvent::Type type, QPointF at, Qt::KeyboardModifiers modifiers)
    {
        const auto button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
        const auto buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
        QMouseEvent event(type, at, surface->mapToGlobal(at), button, buttons, modifiers);
        QApplication::sendEvent(surface, &event);
    };

    // The fixture has no renderable meshes. Modifiers belong to the press.
    for (auto modifier : {Qt::ShiftModifier, Qt::ControlModifier, Qt::MetaModifier})
    {
        send(QEvent::MouseButtonPress, start, modifier);
        send(QEvent::MouseButtonRelease, start, Qt::NoModifier);
        EXPECT_EQ(selection.GetAll(), group);
    }
    send(QEvent::MouseButtonPress, start, Qt::NoModifier);
    send(QEvent::MouseMove, start + QPointF(12, 0), Qt::NoModifier);
    send(QEvent::MouseMove, start, Qt::NoModifier);
    send(QEvent::MouseButtonRelease, start, Qt::NoModifier);
    EXPECT_EQ(selection.GetAll(), group);
    send(QEvent::MouseButtonPress, start, Qt::NoModifier);
    send(QEvent::MouseButtonRelease, start, Qt::NoModifier);
    EXPECT_TRUE(selection.IsEmpty());

    selection.SetSelection(group);
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(surface, &escape);
    EXPECT_TRUE(selection.IsEmpty());
    EXPECT_FALSE(fixture.workspace.ActiveScene()->Snapshot().dirty);
    viewport.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ViewportFlightAndToolKeysStayLocal)
{
    (void)Application();
    SagaEditor::WorldViewportPanel viewport;
    viewport.OnInit();
    auto* surface = viewport.Widget();
    const auto key = [&](QEvent::Type type, Qt::Key value)
    {
        QKeyEvent event(type, value, Qt::NoModifier);
        event.ignore();
        QApplication::sendEvent(surface, &event);
        return event.isAccepted();
    };
    for (const auto value : {Qt::Key_W, Qt::Key_A, Qt::Key_S, Qt::Key_D, Qt::Key_Q, Qt::Key_E})
    {
        EXPECT_TRUE(key(QEvent::KeyPress, value));
        EXPECT_TRUE(key(QEvent::KeyRelease, value));
    }
    for (const auto value : {Qt::Key_1, Qt::Key_2, Qt::Key_3})
        EXPECT_TRUE(key(QEvent::KeyPress, value));
    EXPECT_TRUE(key(QEvent::KeyPress, Qt::Key_W));
    QFocusEvent focusOut(QEvent::FocusOut);
    QApplication::sendEvent(surface, &focusOut);
    EXPECT_FALSE(key(QEvent::KeyRelease, Qt::Key_W));
    viewport.SetViewportMode(SagaEditor::ViewportMode::Front);
    EXPECT_FALSE(key(QEvent::KeyPress, Qt::Key_D));
    viewport.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ViewportFlightStartsUnderPointerAndStopsOnFocusLoss)
{
    (void)Application();
    QWidget owner;
    owner.resize(640, 460);
    QPushButton sidebar(&owner);
    QLineEdit search(&owner);
    search.move(180, 0);
    SagaEditor::WorldViewportPanel viewport;
    viewport.OnInit();
    auto* surface = viewport.Widget();
    auto* frame = viewport.DockWidget();
    frame->setParent(&owner);
    frame->setGeometry(0, 50, 640, 400);
    owner.show();
    owner.activateWindow();
    const auto pump = [](int milliseconds)
    {
        QElapsedTimer clock;
        clock.start();
        do
        {
            QApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        } while (clock.elapsed() < milliseconds);
    };
    pump(30);
    const auto sendKey = [](QObject* target, QEvent::Type type, Qt::Key code,
                            Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        QKeyEvent event(type, code, modifiers, code == Qt::Key_W ? QStringLiteral("w") : QString());
        QApplication::sendEvent(target, &event);
    };
    const auto initial = viewport.GetCameraPose().pivot;
    // Simulate hover without moving the test machine's cursor.
    search.setFocus();
    ASSERT_TRUE(search.hasFocus());
    surface->setAttribute(Qt::WA_UnderMouse, true);
    sendKey(&search, QEvent::KeyPress, Qt::Key_W);
    sendKey(&search, QEvent::KeyRelease, Qt::Key_W);
    EXPECT_EQ(search.text(), QStringLiteral("w"));
    EXPECT_TRUE(search.hasFocus());
    sidebar.setFocus();
    surface->setAttribute(Qt::WA_UnderMouse, false);
    sendKey(&sidebar, QEvent::KeyPress, Qt::Key_W);
    sendKey(&sidebar, QEvent::KeyRelease, Qt::Key_W);
    EXPECT_TRUE(sidebar.hasFocus());
    surface->setAttribute(Qt::WA_UnderMouse, true);
    sendKey(&sidebar, QEvent::KeyPress, Qt::Key_S, Qt::ControlModifier);
    sendKey(&sidebar, QEvent::KeyRelease, Qt::Key_S, Qt::ControlModifier);
    EXPECT_TRUE(sidebar.hasFocus());
    EXPECT_EQ(viewport.GetCameraPose().pivot, initial);

    sendKey(&sidebar, QEvent::KeyPress, Qt::Key_W);
    ASSERT_TRUE(surface->hasFocus());
    pump(80);
    EXPECT_LT(viewport.GetCameraPose().pivot[2], initial[2]);
    sendKey(surface, QEvent::KeyRelease, Qt::Key_W);
    const auto stopped = viewport.GetCameraPose().pivot;
    pump(45);
    EXPECT_EQ(viewport.GetCameraPose().pivot, stopped);

    sendKey(surface, QEvent::KeyPress, Qt::Key_D);
    pump(80);
    EXPECT_GT(viewport.GetCameraPose().pivot[0], stopped[0]);
    search.setFocus();
    const auto blurred = viewport.GetCameraPose().pivot;
    pump(45);
    EXPECT_EQ(viewport.GetCameraPose().pivot, blurred);
    sendKey(&search, QEvent::KeyRelease, Qt::Key_D);

    frame->setFocus();
    ASSERT_TRUE(surface->hasFocus());
    search.setFocus();
    const QPointF at(40, 40);
    for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
    {
        QMouseEvent mouse(type, at, surface->mapToGlobal(at), Qt::LeftButton,
            type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(surface, &mouse);
    }
    ASSERT_TRUE(surface->hasFocus());
    auto* window = owner.windowHandle();
    ASSERT_NE(window, nullptr);
    for (auto key : {Qt::Key_W, Qt::Key_A, Qt::Key_S, Qt::Key_D})
    {
        const auto before = viewport.GetCameraPose().pivot;
        sendKey(window, QEvent::KeyPress, key);
        pump(80);
        sendKey(window, QEvent::KeyRelease, key);
        const auto after = viewport.GetCameraPose().pivot;
        const int axis = key == Qt::Key_A || key == Qt::Key_D ? 0 : 2;
        const float sign = key == Qt::Key_W || key == Qt::Key_A ? -1.f : 1.f;
        EXPECT_GT(sign * (after[axis] - before[axis]), 0.f);
        pump(45);
        EXPECT_EQ(viewport.GetCameraPose().pivot, after);
    }

    viewport.SetViewportMode(SagaEditor::ViewportMode::Front);
    sidebar.setFocus();
    surface->setAttribute(Qt::WA_UnderMouse, true);
    sendKey(&sidebar, QEvent::KeyPress, Qt::Key_D);
    sendKey(&sidebar, QEvent::KeyRelease, Qt::Key_D);
    EXPECT_TRUE(sidebar.hasFocus());
    owner.hide();
    viewport.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ViewportFramesSelectionAndSceneWithoutEditing)
{
    (void)Application();
    Fixture fixture;
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    SagaEditor::SceneTransformReadModel local;
    local.position[0] = 10;
    ASSERT_TRUE(scene->SetTransform("root", local));
    local.position[0] = 6;
    ASSERT_TRUE(scene->SetTransform("door", local));
    const auto revision = scene->Snapshot().inMemoryRevision;
    SagaEditor::SelectionManager selection;
    SagaEditor::WorldViewportPanel viewport;
    viewport.SetDocumentWorkspace(&fixture.workspace);
    viewport.SetSelectionManager(&selection);
    viewport.OnInit();
    auto* surface = viewport.Widget();
    surface->resize(360, 720);
    const auto key = [&](Qt::Key code, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        QKeyEvent event(QEvent::KeyPress, code, modifiers);
        QApplication::sendEvent(surface, &event);
        return viewport.GetCameraPose().pivot[0];
    };
    const auto initial = viewport.GetCameraPose().pivot[0];
    EXPECT_FLOAT_EQ(key(Qt::Key_F), initial);
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    EXPECT_FLOAT_EQ(key(Qt::Key_F, Qt::ControlModifier), initial);
    EXPECT_FLOAT_EQ(key(Qt::Key_F), 16.f);
    selection.AddToSelection(SagaEditor::SceneSelectionId("main", "root"));
    EXPECT_FLOAT_EQ(key(Qt::Key_F), 13.f);
    EXPECT_EQ(selection.Count(), 2u);
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "root"));
    EXPECT_FLOAT_EQ(key(Qt::Key_F), 13.f);
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));
    EXPECT_FLOAT_EQ(key(Qt::Key_F), 16.f);
    EXPECT_FLOAT_EQ(key(Qt::Key_Home), 13.f);
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", "door"));
    EXPECT_EQ(scene->Snapshot().inMemoryRevision, revision);
    viewport.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ViewportBookmarksRestoreTheCameraAcrossReopeningWithoutSceneEdits)
{
    (void)Application();
    Fixture fixture;
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    const auto revision = scene->Snapshot().inMemoryRevision;
    SagaEditor::SelectionManager selection;
    const auto door = SagaEditor::SceneSelectionId("main", "door");
    const auto send = [](SagaEditor::WorldViewportPanel& viewport, Qt::Key key,
                         Qt::KeyboardModifiers modifiers = Qt::NoModifier, bool repeat = false)
    {
        QKeyEvent event(QEvent::KeyPress, key, modifiers, QString{}, repeat);
        QApplication::sendEvent(viewport.Widget(), &event);
    };
    SagaEditor::ViewportCameraPose saved;
    {
        SagaEditor::WorldViewportPanel viewport;
        viewport.SetDocumentWorkspace(&fixture.workspace);
        viewport.SetSelectionManager(&selection);
        viewport.OnInit();
        selection.SetSelection(door);
        viewport.SetViewportMode(SagaEditor::ViewportMode::Right);
        saved = viewport.GetCameraPose();
        send(viewport, Qt::Key_4, Qt::ControlModifier);
        viewport.SetViewportMode(SagaEditor::ViewportMode::Front);
        send(viewport, Qt::Key_4, Qt::ControlModifier, true);
        send(viewport, Qt::Key_5);
        EXPECT_EQ(viewport.GetViewportMode(), SagaEditor::ViewportMode::Front);
        send(viewport, Qt::Key_4);
        EXPECT_EQ(viewport.GetViewportMode(), SagaEditor::ViewportMode::Right);
        EXPECT_EQ(viewport.GetCameraPose(), saved);
        EXPECT_EQ(selection.GetPrimary(), door);
        viewport.SetViewportMode(SagaEditor::ViewportMode::Front);
        viewport.OnShutdown();
    }
    const auto disk = SagaEditor::LoadCameraBookmarks(fixture.root, scene->SceneId(), false);
    ASSERT_EQ(disk.size(), 1u);
    EXPECT_EQ(disk.at(4).pose, saved);
    SagaEditor::WorldViewportPanel reopened;
    reopened.SetDocumentWorkspace(&fixture.workspace);
    reopened.SetSelectionManager(&selection);
    reopened.OnInit();
    reopened.SetViewportMode(SagaEditor::ViewportMode::Front);
    send(reopened, Qt::Key_4, Qt::AltModifier);
    EXPECT_EQ(reopened.GetViewportMode(), SagaEditor::ViewportMode::Front);
    send(reopened, Qt::Key_4);
    EXPECT_EQ(reopened.GetViewportMode(), SagaEditor::ViewportMode::Right);
    EXPECT_EQ(reopened.GetCameraPose(), saved);
    EXPECT_EQ(scene->Snapshot().inMemoryRevision, revision);
    reopened.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ViewportBoxUsesPhysicalPixelsAndCameraClipPlanes)
{
    using Box = SagaEditor::ViewportBoxSelection;
    using SagaEngine::Math::Aabb3;
    SagaEditor::ViewportCamera camera;
    camera.pivot = {};
    camera.orbitRadius = 5.f;
    camera.orthoHalfHeight = 5.f;
    camera.nearPlane = .1f;
    camera.farPlane = 10.f;
    const Box inside({150, 100}, {250, 200}, 2, 800, 600);
    const Box crossing({250, 200}, {150, 100}, 2, 800, 600);
    EXPECT_EQ(inside.pixels, crossing.pixels);
    const auto lines = inside.Overlay(2);
    ASSERT_EQ(lines.size(), 8u);
    EXPECT_FLOAT_EQ(lines.front().from[0], 300.f);
    EXPECT_FLOAT_EQ(lines.front().from[1], 200.f);
    EXPECT_FLOAT_EQ(lines.front().to[0], 500.f);
    EXPECT_NE(lines.back().colorRgba8, crossing.Overlay(2).back().colorRgba8);
    for (const auto projection : {SagaEditor::ProjectionMode::Perspective,
                                  SagaEditor::ProjectionMode::Orthographic})
    {
        camera.mode = projection;
        const Box::Query full(inside, camera, 800, 600);
        const Box::Query touch(crossing, camera, 800, 600);
        const Aabb3 centre{{-.1f,-.1f,-.1f}, {.1f,.1f,.1f}};
        const Aabb3 partial{{.5f,0,0}, {3,1,1}};
        EXPECT_TRUE(full.Matches(centre));
        EXPECT_TRUE(touch.Matches(centre));
        EXPECT_FALSE(full.Matches(partial));
        EXPECT_TRUE(touch.Matches(partial));
        EXPECT_FALSE(touch.Matches({{-4,0,0}, {-3,1,1}}));
        EXPECT_FALSE(touch.Matches({{0,3,0}, {1,4,1}}));
        EXPECT_FALSE(touch.Matches({{0,0,6}, {1,1,7}}));
        EXPECT_FALSE(touch.Matches({{0,0,-9}, {1,1,-8}}));
        EXPECT_FALSE(full.Matches({{0,0,4}, {1,1,6}}));
        EXPECT_TRUE(touch.Matches({{0,0,4}, {1,1,6}}));
    }
    camera.mode = SagaEditor::ProjectionMode::Perspective;
    camera.yawRadians = .8;
    camera.pitchRadians = -.35;
    const Box offCentre({40, 30}, {140, 130}, 1, 800, 600);
    const Box::Query rotated(offCentre, camera, 800, 600);
    const auto sample = SagaEditor::ScreenToWorldRay(camera, 90, 80, 800, 600).PointAt(3.f);
    EXPECT_TRUE(rotated.Matches({sample, sample}));
    EXPECT_FALSE(rotated.Matches({camera.pivot, camera.pivot}));
    const Box clipped({20, 40}, {-60, -40}, 2, 800, 600);
    EXPECT_EQ(clipped.pixels, QRectF(0, 0, 40, 80));
    const Box empty({25, 25}, {25, 90}, 1, 800, 600);
    EXPECT_TRUE(empty.Overlay(1).empty());
    EXPECT_FALSE(Box::Query(empty, camera, 800, 600).Matches({{0,0,0}, {1,1,1}}));
}

TEST(QtAuthoringPanelsTests, ViewportBoxPublishesOneOrderedSelection)
{
    using Box = SagaEditor::ViewportBoxSelection;
    using Op = Box::Operation;
    using Ids = std::vector<SagaEditor::SelectableId>;
    SagaEditor::SelectionManager selection;
    int changes = 0;
    const auto subscription = selection.Subscribe([&](const auto&) { ++changes; });
    Box::Apply(selection, Op::Replace, {8, 2, 8, SagaEditor::kInvalidSelectableId});
    EXPECT_EQ(selection.GetAll(), (Ids{8, 2}));
    EXPECT_EQ(changes, 1);
    Box::Apply(selection, Op::Add, {2, 6, 4});
    EXPECT_EQ(selection.GetAll(), (Ids{8, 2, 6, 4}));
    EXPECT_EQ(selection.GetPrimary(), 8u);
    EXPECT_EQ(changes, 2);
    Box::Apply(selection, Op::Remove, {2, 8});
    EXPECT_EQ(selection.GetAll(), (Ids{6, 4}));
    EXPECT_EQ(changes, 3);
    Box::Apply(selection, Op::Add, {4});
    Box::Apply(selection, Op::Remove, {});
    EXPECT_EQ(changes, 3);
    Box::Apply(selection, Op::Replace, {});
    EXPECT_TRUE(selection.IsEmpty());
    EXPECT_EQ(changes, 4);
    selection.Unsubscribe(subscription);
}

TEST(QtAuthoringPanelsTests, ViewportBoxCancelsWithoutChangingSelectionOrScene)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::WorldViewportPanel viewport;
    viewport.SetDocumentWorkspace(&fixture.workspace);
    viewport.SetSelectionManager(&selection);
    viewport.OnInit();
    auto* surface = viewport.Widget();
    surface->resize(800, 600);
    const auto door = SagaEditor::SceneSelectionId("main", "door");
    selection.SetSelection(door);
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    const auto revision = scene->Snapshot().inMemoryRevision;
    const auto before = viewport.GetCameraPose().pivot;
    const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButtons buttons)
    {
        QMouseEvent event(type, at, surface->mapToGlobal(at),
            type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
            buttons, Qt::ControlModifier);
        QApplication::sendEvent(surface, &event);
    };
    send(QEvent::MouseButtonPress, {20, 20}, Qt::LeftButton);
    send(QEvent::MouseMove, {600, 400}, Qt::LeftButton);
    QKeyEvent cancel(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(surface, &cancel);
    send(QEvent::MouseMove, {700, 500}, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, {20, 20}, Qt::NoButton);
    EXPECT_EQ(selection.GetPrimary(), door);
    send(QEvent::MouseButtonPress, {20, 20}, Qt::LeftButton);
    send(QEvent::MouseMove, {500, 200}, Qt::LeftButton);
    QFocusEvent lost(QEvent::FocusOut);
    QApplication::sendEvent(surface, &lost);
    send(QEvent::MouseButtonRelease, {500, 200}, Qt::NoButton);
    EXPECT_EQ(selection.GetPrimary(), door);
    EXPECT_EQ(viewport.GetCameraPose().pivot, before);
    EXPECT_EQ(scene->Snapshot().inMemoryRevision, revision);
    QKeyEvent clear(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(surface, &clear);
    EXPECT_TRUE(selection.IsEmpty());
    viewport.OnShutdown();
}

TEST(QtAuthoringPanelsTests, ViewportGizmoDragIsOneUndoableMove)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::WorldViewportPanel viewport;
    viewport.SetDocumentWorkspace(&fixture.workspace);
    viewport.SetSelectionManager(&selection);
    viewport.SetUndoRedoStack(&journal);
    viewport.OnInit();
    auto* surface = viewport.Widget();
    surface->resize(800, 600);
    selection.SetSelection(SagaEditor::SceneSelectionId("main", "door"));

    // The viewport's starting camera.
    SagaEditor::ViewportCamera camera;
    camera.pivot = {0.0f, 1.0f, 0.0f};
    camera.orbitRadius = 10.0f;
    camera.yawRadians = 0.0;
    camera.pitchRadians = -0.25;
    const auto config = SagaEditor::TransformGizmo::ConfigFor(camera, {}, 600.0f);
    const auto pixel = [&](float x)
    {
        const auto at = SagaEditor::WorldToScreen(camera, {x, 0.0f, 0.0f}, 800.0f, 600.0f);
        EXPECT_TRUE(at.has_value());
        return QPointF((*at)[0], (*at)[1]);
    };
    const float grab = config.axisLength * 0.7f;
    const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButtons buttons)
    {
        QMouseEvent event(type, at, surface->mapToGlobal(at), Qt::LeftButton, buttons, Qt::NoModifier);
        QApplication::sendEvent(surface, &event);
    };
    send(QEvent::MouseButtonPress, pixel(grab), Qt::LeftButton);
    send(QEvent::MouseMove, pixel(grab + 1.0f), Qt::LeftButton);
    // A hierarchy refresh may temporarily lose the highlighted row. The
    // captured drag must keep following the original entity until release.
    selection.ClearSelection();
    send(QEvent::MouseMove, pixel(grab + 2.0f), Qt::LeftButton);
    send(QEvent::MouseButtonRelease, pixel(grab + 2.0f), Qt::NoButton);

    const auto* door = fixture.workspace.ActiveScene()->FindEntity("door");
    EXPECT_NEAR(door->transform->position[0], 2.0, 0.01);
    EXPECT_NEAR(door->transform->position[1], 0.0, 1.0e-4);
    EXPECT_EQ(journal.GetUndoLabel(), "Edit Transform");
    journal.Undo();
    EXPECT_DOUBLE_EQ(fixture.workspace.ActiveScene()->FindEntity("door")->transform->position[0], 0.0);
    EXPECT_FALSE(journal.CanUndo()) << "the drag was a single step";
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", "door"))
        << "releasing a drag does not pick another entity";

    send(QEvent::MouseButtonPress, pixel(grab), Qt::LeftButton);
    send(QEvent::MouseMove, pixel(grab + 1.0f), Qt::LeftButton);
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(surface, &escape);
    send(QEvent::MouseButtonRelease, pixel(grab), Qt::NoButton);
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", "door"));
    EXPECT_DOUBLE_EQ(fixture.workspace.ActiveScene()->FindEntity("door")->transform->position[0], 0.0);
    EXPECT_FALSE(journal.CanUndo());

    selection.AddToSelection(SagaEditor::SceneSelectionId("main", "root"));
    send(QEvent::MouseButtonPress, pixel(grab), Qt::LeftButton);
    send(QEvent::MouseMove, pixel(grab + 1.0f), Qt::LeftButton);
    send(QEvent::MouseButtonRelease, pixel(grab + 1.0f), Qt::NoButton);
    EXPECT_EQ(selection.Count(), 2U);
    EXPECT_DOUBLE_EQ(fixture.workspace.ActiveScene()->FindEntity("door")->transform->position[0], 0.0);
    auto& scene = *fixture.workspace.ActiveScene();
    EXPECT_NEAR(scene.FindEntity("root")->transform->position[0], 1.0, 0.01);
    ASSERT_TRUE(journal.CanUndo());
    journal.Undo();
    EXPECT_DOUBLE_EQ(scene.FindEntity("root")->transform->position[0], 0.0);
    EXPECT_FALSE(journal.CanUndo());

    // A document change during the preview invalidates the captured values.
    send(QEvent::MouseButtonPress, pixel(grab), Qt::LeftButton);
    send(QEvent::MouseMove, pixel(grab + 1.0f), Qt::LeftButton);
    EXPECT_DOUBLE_EQ(scene.FindEntity("root")->transform->position[0], 0.0);
    SagaEditor::SceneDocumentTransaction edit(scene, journal);
    ASSERT_TRUE(edit.RenameEntity("door", "Changed"));
    send(QEvent::MouseButtonRelease, pixel(grab + 1.0f), Qt::NoButton);
    EXPECT_DOUBLE_EQ(scene.FindEntity("root")->transform->position[0], 0.0);
    EXPECT_EQ(journal.GetUndoLabel(), "Rename Entity");
    journal.Undo();
    EXPECT_FALSE(journal.CanUndo());
    viewport.OnShutdown();
}

TEST(QtAuthoringPanelsTests, CanvasEditsOnlyTheVisibleChildAndKeepsTheParentSelected)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    SagaEditor::KitPanel kit;
    kit.SetDocumentWorkspace(&fixture.workspace);
    kit.SetUndoRedoStack(&journal);
    kit.SetSelectionManager(&selection);
    kit.SetBackpackFolder(fixture.root / "Backpack");
    kit.OnInit();
    SagaEditor::InspectorPanel inspector;
    inspector.SetDocumentWorkspace(&fixture.workspace);
    inspector.SetSelectionManager(&selection);
    inspector.SetUndoRedoStack(&journal);
    inspector.SetEditAppearanceHandler([&](const std::string& id) { kit.EditAppearance(id); });
    inspector.OnInit();

    // Exercise the actual Kit action. Never leave a modal loop open on failure.
    auto* create = kit.Widget()->findChild<QAction*>("SagaKitBuild3D");
    ASSERT_TRUE(create);
    const auto respond = [](bool cancel, bool edit)
    {
        QTimer::singleShot(0, [cancel, edit]
        {
            auto* window = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            ASSERT_TRUE(window);
            auto* save = window->findChild<QPushButton*>(edit ? "DrawingSave" : "AssemblySave");
            if (!save) { window->done(0); FAIL() << "Expected Canvas"; }
            if (cancel) { window->reject(); return; }
            if (!edit)
            {
                auto* cube = window->findChild<QToolButton*>("CanvasCube");
                if (!cube) { window->done(0); FAIL() << "Expected Cube"; }
                cube->click();
            }
            else
            {
                EXPECT_FALSE(save->isEnabled());
                auto* inset = window->findChild<QPushButton*>("FaceInset");
                auto* apply = window->findChild<QPushButton*>("FaceApply");
                if (!inset || !apply) { window->done(0); FAIL() << "Expected face editing controls"; }
                inset->click();
                apply->click();
            }
            save->click();
            if (window->isVisible())
            {
                window->done(0);
                FAIL() << "The drawing was not applied";
            }
        });
    };
    respond(false, false);
    create->trigger();
    ASSERT_TRUE(journal.CanUndo());
    journal.Undo(); // Keep the reusable model, remove the placement before editing the door.
    const auto box = fixture.workspace.OpenDrawing("drawing.box");
    ASSERT_TRUE(box);
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_TRUE(scene->SetAppearance("door", "drawing.box.mesh", "drawing.box.material"));
    const auto selected = SagaEditor::SceneSelectionId(scene->SceneId(), "root");
    selection.SetSelection(selected);
    QApplication::processEvents();
    auto* edit = inspector.Widget()->findChild<QToolButton*>("SagaInspectorEditAppearance");
    ASSERT_TRUE(edit && edit->isEnabled() && !edit->isHidden());
    respond(true, true);
    edit->click();
    EXPECT_FALSE(fixture.workspace.OpenDrawing("drawing.box-copy"));
    EXPECT_FALSE(journal.CanUndo());
    respond(false, true);
    edit->click();
    ASSERT_TRUE(fixture.workspace.OpenDrawing("drawing.box-copy"));
    EXPECT_EQ(scene->FindEntity("root")->components.size(), 1u);
    EXPECT_EQ(selection.GetPrimary(), selected);
    EXPECT_NE(scene->FindEntity("door")->components.back().canonicalProperties.find("drawing.box-copy.mesh"),
              std::string::npos);
    journal.Undo();
    EXPECT_FALSE(fixture.workspace.OpenDrawing("drawing.box-copy"));
    EXPECT_EQ(fixture.workspace.OpenDrawing("drawing.box")->source, box->source);
    journal.Redo();
    EXPECT_TRUE(fixture.workspace.OpenDrawing("drawing.box-copy"));
    EXPECT_EQ(selection.GetPrimary(), selected);
    inspector.OnShutdown();
    kit.OnShutdown();
}

TEST(QtAuthoringPanelsTests, TheSceneBarPaintsAndErasesTilesInA2DScene)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    SagaEditor::WorldViewportPanel viewport;
    QWidget* frame = viewport.DockWidget();
    viewport.SetDocumentWorkspace(&fixture.workspace);
    viewport.SetSelectionManager(&selection);
    viewport.SetUndoRedoStack(&journal);
    viewport.OnInit();
    auto* surface = viewport.Widget();
    surface->resize(800, 600);
    auto* select = frame->findChild<QToolButton*>(QStringLiteral("SagaSceneSelect"));
    auto* paint = frame->findChild<QToolButton*>(QStringLiteral("SagaScenePaint"));
    auto* erase = frame->findChild<QToolButton*>(QStringLiteral("SagaSceneErase"));
    ASSERT_NE(select, nullptr);
    ASSERT_NE(paint, nullptr);
    ASSERT_NE(erase, nullptr);
    EXPECT_FALSE(paint->isVisibleTo(frame)) << "tiles are painted in a 2D scene";
    EXPECT_FALSE(erase->isVisibleTo(frame));
    ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::TwoD));
    QApplication::processEvents();
    EXPECT_TRUE(paint->isVisibleTo(frame));
    EXPECT_TRUE(erase->isVisibleTo(frame));

    const auto mouse = [&](QEvent::Type type, Qt::MouseButton button, Qt::MouseButtons buttons, const QPointF& at)
    {
        QMouseEvent event(type, at, surface->mapToGlobal(at), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(surface, &event);
    };
    const auto stroke = [&](const QPointF& from, const QPointF& to)
    {
        mouse(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton, from);
        mouse(QEvent::MouseMove, Qt::NoButton, Qt::LeftButton, to);
        mouse(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton, to);
    };
    const auto tilemap = [&]() -> std::optional<SagaEditor::Tilemap>
    {
        for (const auto& entity : scene->Entities())
            for (const auto& component : entity.components)
                if (component.type == "Tilemap") return SagaEditor::ReadTilemap(component.canonicalProperties);
        return std::nullopt;
    };
    const auto count = scene->Entities().size();
    const QPointF middle(400, 300);

    // The first stroke makes the tiles, as one step, and chooses them.
    paint->click();
    EXPECT_TRUE(paint->isChecked());
    EXPECT_TRUE(paint->toolTip().contains(QStringLiteral("Floor"))) << paint->toolTip().toStdString();
    stroke(middle, middle + QPointF(160, 0));
    ASSERT_EQ(scene->Entities().size(), count + 1);
    const auto tiles = scene->Entities().back();
    EXPECT_EQ(tiles.name, "Tiles");
    EXPECT_EQ(selection.GetPrimary(), SagaEditor::SceneSelectionId("main", tiles.entityId));
    ASSERT_TRUE(tilemap());
    const auto row = tilemap()->cells;
    ASSERT_GE(row.size(), 2U) << "a drag paints every cell it passes";
    for (const auto& cell : row)
    {
        EXPECT_EQ(cell.tileId, "floor");
        EXPECT_EQ(cell.y, row.front().y) << "one row";
    }
    EXPECT_TRUE(paint->isChecked()) << "Paint stays on for the next stroke";

    // The arrow picks another tile; the next stroke paints on the same tiles.
    ASSERT_NE(paint->menu(), nullptr);
    Q_EMIT paint->menu()->aboutToShow();
    QAction* wall = nullptr;
    for (QAction* action : paint->menu()->actions())
        if (action->text() == QStringLiteral("Wall")) wall = action;
    ASSERT_NE(wall, nullptr);
    wall->trigger();
    EXPECT_TRUE(paint->toolTip().contains(QStringLiteral("Wall")));
    stroke(middle + QPointF(0, -120), middle + QPointF(0, -120));
    EXPECT_EQ(scene->Entities().size(), count + 1);
    EXPECT_EQ(tilemap()->cells.size(), row.size() + 1);

    // Erase takes a cell away; Esc goes back to Select.
    erase->click();
    EXPECT_TRUE(erase->isChecked());
    stroke(middle, middle);
    EXPECT_EQ(tilemap()->cells.size(), row.size());
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(surface, &escape);
    EXPECT_TRUE(select->isChecked());

    // Each stroke is one step back, the first takes the tiles away.
    journal.Undo();
    EXPECT_EQ(tilemap()->cells.size(), row.size() + 1);
    journal.Undo();
    journal.Undo();
    EXPECT_EQ(scene->Entities().size(), count);

    ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::ThreeD));
    QApplication::processEvents();
    EXPECT_FALSE(paint->isVisibleTo(frame));
}

TEST(QtAuthoringPanelsTests, TheKitsTilesTabPaintsWithTheTileClickedInA2DScene)
{
    (void)Application();
    Fixture fixture;
    SagaEditor::SelectionManager selection;
    SagaEditor::UndoRedoStack journal;
    auto* scene = fixture.workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    SagaEditor::WorldViewportPanel viewport;
    QWidget* frame = viewport.DockWidget();
    viewport.SetDocumentWorkspace(&fixture.workspace);
    viewport.SetSelectionManager(&selection);
    viewport.SetUndoRedoStack(&journal);
    viewport.OnInit();
    auto* surface = viewport.Widget();
    surface->resize(800, 600);
    SagaEditor::KitPanel kit;
    kit.SetDocumentWorkspace(&fixture.workspace);
    kit.SetUndoRedoStack(&journal);
    kit.SetSelectionManager(&selection);
    kit.SetBackpackFolder(fs::path(fixture.root.string() + "-kit"));
    kit.SetTilePainter([&](const std::string& tileId, const std::string& name) { viewport.PaintTiles(tileId, name); });
    kit.OnInit();
    auto* tabs = kit.Widget()->findChild<QTabBar*>(QStringLiteral("SagaKitSections"));
    auto* cards = kit.Widget()->findChild<QListWidget*>(QStringLiteral("SagaKitCards"));
    ASSERT_NE(tabs, nullptr);
    ASSERT_NE(cards, nullptr);
    const auto tabNames = [&]
    {
        QStringList names;
        for (int index = 0; index < tabs->count(); ++index) names << tabs->tabText(index);
        return names;
    };
    EXPECT_FALSE(tabNames().contains(QStringLiteral("Tiles"))) << "a 3D scene has no tiles to paint";

    ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::TwoD));
    QApplication::processEvents();
    const auto names = tabNames();
    ASSERT_TRUE(names.contains(QStringLiteral("Tiles"))) << names.join(", ").toStdString();
    EXPECT_EQ(names.indexOf(QStringLiteral("Tiles")), names.indexOf(QStringLiteral("Library")) + 1)
        << "Library, Tiles, My Kit";
    tabs->setCurrentIndex(names.indexOf(QStringLiteral("Tiles")));
    QStringList shown;
    for (int row = 0; row < cards->count(); ++row) shown << cards->item(row)->text();
    // Saga's terrains follow, one card each, then Erase.
    EXPECT_EQ(shown, (QStringList{"Floor", "Wall", "Barrier", "Metal", "Grid", "Grass", "Ground", "Water", "Erase"}));

    const auto mouse = [&](QEvent::Type type, Qt::MouseButton button, Qt::MouseButtons buttons, const QPointF& at)
    {
        QMouseEvent event(type, at, surface->mapToGlobal(at), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(surface, &event);
    };
    const auto click = [&](const QPointF& at)
    {
        mouse(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton, at);
        mouse(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton, at);
    };
    const auto tilemap = [&]() -> std::optional<SagaEditor::Tilemap>
    {
        for (const auto& entity : scene->Entities())
            for (const auto& component : entity.components)
                if (component.type == "Tilemap") return SagaEditor::ReadTilemap(component.canonicalProperties);
        return std::nullopt;
    };

    // A click on Wall paints walls in the scene, with Paint on in the scene bar.
    Q_EMIT cards->itemClicked(cards->findItems(QStringLiteral("Wall"), Qt::MatchExactly).front());
    EXPECT_EQ(viewport.TileBrush(), std::optional<std::string>("wall"));
    auto* paint = frame->findChild<QToolButton*>(QStringLiteral("SagaScenePaint"));
    ASSERT_NE(paint, nullptr);
    EXPECT_TRUE(paint->isChecked());
    EXPECT_TRUE(paint->toolTip().contains(QStringLiteral("Wall")));
    click({400, 300});
    ASSERT_TRUE(tilemap());
    ASSERT_EQ(tilemap()->cells.size(), 1U);
    EXPECT_EQ(tilemap()->cells.front().tileId, "wall");
    ASSERT_NE(cards->currentItem(), nullptr);
    EXPECT_EQ(cards->currentItem()->text(), QStringLiteral("Wall")) << "the card stays chosen";

    Q_EMIT cards->itemClicked(cards->findItems(QStringLiteral("Erase"), Qt::MatchExactly).front());
    EXPECT_EQ(viewport.TileBrush(), std::optional<std::string>(""));
    click({400, 300});
    EXPECT_TRUE(tilemap()->cells.empty());

    ASSERT_TRUE(scene->SetDimension(SagaEditor::SceneDimension::ThreeD));
    QApplication::processEvents();
    EXPECT_FALSE(tabNames().contains(QStringLiteral("Tiles")));
    EXPECT_FALSE(viewport.TileBrush().has_value()) << "a 3D scene ends painting";
}
