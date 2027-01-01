// SPDX-License-Identifier: MPL-2.0
/// @file DrawingLayerTests.cpp
/// @brief Drawing tests for layers: handles, rotation, selection, guides and
///        moving layers together.

#include "SagaEditorQt/Panels/DrawingDialog.h"
#include "DrawingDialogTestsSupport.h"
#include "SagaEditorQt/Panels/DrawingPreview.h"
#include "SagaEditorQt/Panels/AssemblyDialog.h"
#include "SagaEditorQt/Panels/AssemblyGizmo.h"
#include "SagaEditor/Kit/PartPicture.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/Project/SagaProjectKitClient.h"
#include <gtest/gtest.h>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QMouseEvent>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QWheelEvent>

#include <cmath>
using namespace DrawingDialogTestsSupport;

namespace
{

SagaEditor::PictureMesh LayerSquare()
{
    SagaEditor::PictureMesh mesh;
    mesh.vertices = {{{-1,-1,0,0,0,1}}, {{1,-1,0,0,0,1}}, {{1,1,0,0,0,1}}, {{-1,1,0,0,0,1}}};
    mesh.indices = {0,1,2,0,2,3};
    return mesh;
}

TEST_F(DrawingTest, LayerHandlesUseTheHeldCameraAndNeverPickAnEmptyInterior)
{
    using namespace SagaEditor;
    const auto mesh = LayerSquare();
    SceneTransformReadModel start;
    start.position = {5, 3, 0.07};
    PicturePicking camera;
    camera.holdFrame = true;
    camera.eye = {5, 3, 9};
    camera.scale = 0.25f;
    camera.offsetX = camera.offsetY = 0.5f;
    const QRectF frame(10, 20, 400, 400);
    const auto box = LayerHandles::Project(TransformedPicture(mesh, start), camera, frame);
    ASSERT_TRUE(box);
    EXPECT_EQ(box->pivot, QPointF(210, 220));
    EXPECT_EQ(box->corners[1], QPointF(310, 120));
    EXPECT_EQ(box->Hit({308, 118}).kind, LayerHandles::Kind::Corner);
    EXPECT_EQ(box->Hit({310, 220}).kind, LayerHandles::Kind::Width);
    EXPECT_EQ(box->Hit({210, 120}).kind, LayerHandles::Kind::Height);
    EXPECT_EQ(box->Hit({210, 96}).kind, LayerHandles::Kind::Turn);
    EXPECT_EQ(box->Hit({210, 220}).kind, LayerHandles::Kind::None);
    const auto move = LayerHandles::Grip{LayerHandles::Kind::Move, box->pivot};
    const auto result = box->Drag(start, move, box->pivot, {222, 237}, true);
    EXPECT_NEAR(result.position[0], 5.1, 1e-8);
    EXPECT_NEAR(result.position[1], 2.8, 1e-8);
    EXPECT_EQ(result.position[2], start.position[2]);
    EXPECT_EQ(result.rotation, start.rotation);
    EXPECT_EQ(result.scale, start.scale);
    EXPECT_FALSE(LayerHandles::Project({}, camera, frame));
    camera.scale = 0;
    EXPECT_FALSE(LayerHandles::Project(TransformedPicture(mesh, start), camera, frame));
}

TEST_F(DrawingTest, SideHandlesStretchAlongRotatedLocalAxesAndCornersKeepProportions)
{
    using namespace SagaEditor;
    const auto mesh = LayerSquare();
    SceneTransformReadModel start;
    start.rotation = EulerDegreesToRotation({0, 0, 90});
    start.scale = {2, 0.5, 7};
    PicturePicking camera;
    camera.scale = 0.125f;
    camera.offsetX = camera.offsetY = 0.5f;
    const auto box = LayerHandles::Project(TransformedPicture(mesh, start), camera, {0, 0, 400, 400});
    ASSERT_TRUE(box);
    const auto width = box->Hit({200, 100});
    const auto height = box->Hit({175, 200});
    ASSERT_EQ(width.kind, LayerHandles::Kind::Width);
    ASSERT_EQ(height.kind, LayerHandles::Kind::Height);
    // Click off-centre and move obliquely. Only displacement on local X counts.
    const auto wider = box->Drag(start, width, {203, 99}, {243, 49}, false);
    EXPECT_NEAR(wider.scale[0], 3, 1e-5);
    EXPECT_EQ(wider.scale[1], start.scale[1]);
    EXPECT_EQ(wider.position, start.position);
    EXPECT_EQ(wider.rotation, start.rotation);
    const auto taller = box->Drag(start, height, {175, 200}, {150, 200}, false);
    EXPECT_EQ(taller.scale[0], start.scale[0]);
    EXPECT_NEAR(taller.scale[1], 1, 1e-5);
    const auto corner = box->Hit({175, 100});
    ASSERT_EQ(corner.kind, LayerHandles::Kind::Corner);
    const auto resize = [&](double ratio)
    {
        return box->Drag(start, corner, corner.point, box->pivot + (corner.point - box->pivot) * ratio, false);
    };
    const auto bigger = resize(2);
    EXPECT_NEAR(bigger.scale[0], 4, 1e-5);
    EXPECT_NEAR(bigger.scale[1], 1, 1e-5);
    EXPECT_EQ(bigger.scale[2], 7);
    const auto limit = resize(2000);
    EXPECT_DOUBLE_EQ(limit.scale[0], 1000);
    EXPECT_DOUBLE_EQ(limit.scale[1], 250);
    const auto crossed = resize(-1);
    EXPECT_DOUBLE_EQ(crossed.scale[0], 0.004);
    EXPECT_DOUBLE_EQ(crossed.scale[1], 0.001);
}

TEST_F(DrawingTest, LayerRotationSnapsAroundAnOffCenterPivotWithoutZeroLengthHandles)
{
    using namespace SagaEditor;
    auto mesh = LayerSquare();
    for (auto& point : mesh.vertices) { point[0] += 1; point[1] += 1; }
    SceneTransformReadModel start;
    start.position[2] = 0.02;
    PicturePicking camera;
    camera.scale = 0.125f;
    camera.offsetX = camera.offsetY = 0.5f;
    const auto box = LayerHandles::Project(TransformedPicture(mesh, start), camera, {0, 0, 400, 400});
    ASSERT_TRUE(box);
    EXPECT_EQ(box->Hit({200, 200}).kind, LayerHandles::Kind::None);
    EXPECT_EQ(box->Hit({200, 150}).kind, LayerHandles::Kind::None);
    EXPECT_EQ(box->Hit({250, 200}).kind, LayerHandles::Kind::None);
    EXPECT_EQ(box->Hit({300, 150}).kind, LayerHandles::Kind::Width);
    const auto turn = box->Hit({250, 76});
    ASSERT_EQ(turn.kind, LayerHandles::Kind::Turn);
    const auto arm = turn.point - box->pivot;
    const auto at = box->pivot + QPointF(arm.y(), -arm.x()) + arm * 0.08;
    const auto rotated = box->Drag(start, turn, turn.point, at, true);
    EXPECT_NEAR(RotationToEulerDegrees(rotated.rotation)[2], 90, 0.001);
    EXPECT_EQ(rotated.position, start.position);
    EXPECT_EQ(rotated.scale, start.scale);
    const auto free = box->Drag(start, turn, turn.point, at, false);
    EXPECT_NEAR(RotationToEulerDegrees(free.rotation)[2], 85.426, 0.01);
    EXPECT_EQ(box->Drag(start, turn, turn.point, box->pivot, false).rotation, start.rotation);
}

TEST_F(DrawingTest, SelectionBoxUsesOnePivotAndOnlyOffersProportionalScaling)
{
    using namespace SagaEditor;
    PicturePicking camera;
    camera.scale = 0.125f;
    camera.offsetX = camera.offsetY = 0.5f;
    const QRectF frame(0, 0, 400, 400);
    const auto box = LayerHandles::Group({-2, -1, 4, 2}, camera, frame);
    ASSERT_TRUE(box);
    EXPECT_EQ(box->pivot, QPointF(200, 200));
    EXPECT_EQ(box->Hit({300, 150}).kind, LayerHandles::Kind::Corner);
    EXPECT_EQ(box->Hit({300, 200}).kind, LayerHandles::Kind::None);
    EXPECT_EQ(box->Hit({200, 150}).kind, LayerHandles::Kind::None);
    EXPECT_EQ(box->Hit({200, 126}).kind, LayerHandles::Kind::Turn);
    const auto turned = LayerHandles::Group({-2, -1, 4, 2}, camera, frame, 90);
    ASSERT_TRUE(turned);
    EXPECT_EQ(turned->pivot, box->pivot);
    EXPECT_EQ(turned->Hit({150, 100}).kind, LayerHandles::Kind::Corner);
    EXPECT_FALSE(LayerHandles::Group({}, camera, frame));
}

TEST_F(DrawingTest, LayerGuidesUseTheNearestEdgeOrCenterWithinSixScreenPixels)
{
    using namespace SagaEditor;
    const QRectF bounds(0, 0, 2, 2);
    const std::vector<QRectF> others{{4.012, 10, 3, 1}, {4, -2, 3, 6}};
    LayerMotion move;
    move.delta = {1.96, 0.02};
    move.Snap(bounds, others, 100);
    ASSERT_TRUE(move.guides[0] && move.guides[1]);
    EXPECT_DOUBLE_EQ(*move.guides[0], 4);
    EXPECT_DOUBLE_EQ(*move.guides[1], 1);
    EXPECT_NEAR(move.delta.x(), 2, 1e-8);
    EXPECT_NEAR(move.delta.y(), 0, 1e-8);
    move.delta = {1.96, 0.02};
    move.Snap(bounds, others, 400);
    EXPECT_FALSE(move.guides[0] || move.guides[1]);
    EXPECT_EQ(move.delta, QPointF(1.96, 0.02));
    move.delta = {};
    move.Snap(bounds, others, 100);
    EXPECT_FALSE(move.guides[0] || move.guides[1]);
}

TEST_F(DrawingTest, GroupMotionPreservesUnselectedLayersDepthAndIndividualAngles)
{
    using namespace SagaEditor;
    std::vector<AssemblyPart> parts(3);
    parts[0].transform.position = {4, 2, 0.23};
    parts[0].transform.rotation = EulerDegreesToRotation({0, 0, 30});
    parts[0].transform.scale = {2, 0.5, 3};
    parts[1].transform.position = {5, -3, 0.11};
    parts[2].transform.position = {0, 2, -0.6};
    parts[2].transform.rotation = EulerDegreesToRotation({0, 0, -20});
    const auto original = parts;
    LayerMotion change;
    change.factor = 1.5;
    change.degrees = 90;
    change.delta = {-1, 3};
    ASSERT_TRUE(change.Apply(parts, {0, 2}, {2, 2}));
    const auto& top = parts[0].transform;
    const auto& bottom = parts[2].transform;
    EXPECT_NEAR(top.position[0], 1, 1e-8);
    EXPECT_NEAR(top.position[1], 8, 1e-8);
    EXPECT_NEAR(bottom.position[0], 1, 1e-8);
    EXPECT_NEAR(bottom.position[1], 2, 1e-8);
    EXPECT_NEAR(RotationToEulerDegrees(top.rotation)[2], 120, 0.001);
    EXPECT_NEAR(RotationToEulerDegrees(bottom.rotation)[2], 70, 0.001);
    EXPECT_DOUBLE_EQ(top.scale[0], 3);
    EXPECT_DOUBLE_EQ(top.scale[1], 0.75);
    EXPECT_DOUBLE_EQ(top.scale[2], 3);
    EXPECT_EQ(parts[1].transform.position, original[1].transform.position);
    EXPECT_EQ(parts[1].transform.rotation, original[1].transform.rotation);
    EXPECT_EQ(parts[1].transform.scale, original[1].transform.scale);
    for (int i = 0; i < 3; ++i)
        EXPECT_EQ(parts[i].transform.position[2], original[i].transform.position[2]);
}

TEST_F(DrawingTest, SelectionLimitsKeepSpacingAndRejectPartialEdits)
{
    using namespace SagaEditor;
    std::vector<AssemblyPart> parts(2);
    parts[0].transform.position[0] = 99996;
    parts[1].transform.position[0] = 99999;
    parts[0].transform.scale[1] = 800;
    LayerMotion shift;
    shift.delta = {8, 0};
    shift.guides[0] = 100007;
    ASSERT_TRUE(shift.Apply(parts, {0, 1}, {}));
    EXPECT_FALSE(shift.guides[0]);
    EXPECT_DOUBLE_EQ(parts[0].transform.position[0], 99997);
    EXPECT_DOUBLE_EQ(parts[1].transform.position[0], 100000);
    LayerMotion grow;
    grow.factor = 2;
    EXPECT_FALSE(grow.Apply(parts, {0, 1}, {99997, 0}));
    EXPECT_DOUBLE_EQ(parts[0].transform.scale[1], 800);
    EXPECT_DOUBLE_EQ(parts[1].transform.position[0], 100000);
    EXPECT_FALSE(grow.Apply(parts, {0, 2}, {}));
    ASSERT_TRUE(grow.Apply(parts, {0, 1}, {100000, 0}));
    EXPECT_DOUBLE_EQ(parts[0].transform.scale[1], 1000);
    EXPECT_DOUBLE_EQ(parts[1].transform.scale[0], 1.25);
    EXPECT_DOUBLE_EQ(parts[0].transform.position[0], 99996.25);
}

TEST_F(DrawingTest, LayerPreviewPicksTheTopShapeWithoutPerspectiveScaling)
{
    using namespace SagaEditor;
    PictureMesh mesh;
    mesh.vertices = {{{-1, -1, 0, 0, 0, 1}}, {{1, -1, 0, 0, 0, 1}}, {{0, 1, 0, 0, 0, 1}}};
    mesh.indices = {0, 1, 2};
    PictureObject top{&mesh}, bottom{&mesh};
    top.world[14] = 0.01f;
    top.world[0] = top.world[5] = 0.5f;
    PictureView view{100, 0, 0, false};
    view.flatLayers = true;
    PicturePicking picking;
    const auto image = RenderPicture({top, bottom}, view, &picking);
    ASSERT_EQ(picking.hits.size(), 10000u);
    EXPECT_EQ(picking.hits[5050].object, 0);
    EXPECT_EQ(picking.hits[8050].object, 1);
    const float units = picking.hits[5050].unitsPerFrame;
    EXPECT_GT(units, 0);
    EXPECT_FLOAT_EQ(units, picking.hits[8050].unitsPerFrame);
    top.world[14] = 100;
    const auto spaced = RenderPicture({top, bottom}, view, &picking);
    EXPECT_EQ(image.rgba8, spaced.rgba8);
    EXPECT_FLOAT_EQ(units, picking.hits[5050].unitsPerFrame);
    EXPECT_EQ(picking.hits[8050].object, 1);
}

TEST_F(DrawingTest, LayerModeDrawsDuplicatesReordersAndUndoesWithoutChangingTheSource)
{
    using namespace SagaEditor;
    const ManagedToolRuntime tools(ResolveEditorToolchain().managedRuntime);
    if (!tools.Inspect(ManagedToolId::Packager).diagnostics.empty())
        GTEST_SKIP() << "SagaPackager is not staged for this editor build.";
    const auto wait = [](QPushButton* button)
    {
        QElapsedTimer timer;
        timer.start();
        while (!button->isEnabled() && timer.elapsed() < 16000)
        {
            QApplication::processEvents();
            QThread::msleep(3);
        }
        return button->isEnabled();
    };
    DrawingDialog editor(nullptr, "shield", {}, false, save, DrawingDialog::Start::Layer);
    auto* surface = Show(editor);
    ASSERT_NE(surface, nullptr);
    EXPECT_FALSE(editor.findChild<QDoubleSpinBox*>("DrawingThickness")->isVisible());
    Point(surface, -1, 1);
    Point(surface, 1, 1);
    Point(surface, 0, -1);
    editor.findChild<QPushButton*>("DrawingClose")->click();
    editor.findChild<QAction*>("DrawingPivotBottom")->trigger();
    auto* commit = editor.findChild<QPushButton*>("DrawingSave");
    ASSERT_TRUE(wait(commit));
    commit->click();
    ASSERT_TRUE(IsFlatDrawing(id, saved));
    DrawingAssembly draft, result;
    draft.layers = true;
    draft.name = "Badge";
    AssemblyDialog dialog(nullptr, draft, {id},
        [&](const std::string& key) { return key == id ? saved : std::string{}; },
        [&](const DrawingAssembly& group) { result = group; return std::string{}; });
    dialog.show();
    const auto button = [&](const QString& key) { return dialog.findChild<QPushButton*>("Assembly" + key); };
    const auto input = [&](const QString& key) { return dialog.findChild<QDoubleSpinBox*>("Assembly" + key); };
    auto* list = dialog.findChild<QListWidget*>("AssemblyParts");
    ASSERT_TRUE(list && button("DrawLayer") && button("LayerDown") && input("PositionZ"));
    EXPECT_FALSE(input("PositionZ")->isVisible());
    EXPECT_EQ(button("ThreeD"), nullptr);
    EXPECT_EQ(button("Focus"), nullptr);
    EXPECT_EQ(button("Top"), nullptr);
    button("Add")->click();
    ASSERT_TRUE(wait(button("Add")));
    ASSERT_EQ(list->count(), 1);
    button("Duplicate")->click();
    ASSERT_EQ(list->count(), 2);
    ASSERT_EQ(list->currentRow(), 0);
    EXPECT_FALSE(button("LayerUp")->isEnabled());
    EXPECT_TRUE(button("LayerDown")->isEnabled());
    const auto selected = list->currentItem()->text();
    ASSERT_TRUE(list->currentItem()->flags().testFlag(Qt::ItemIsEditable));
    list->currentItem()->setText("  Foreground  ");
    EXPECT_EQ(list->currentItem()->text(),"Foreground");
    list->currentItem()->setText(list->item(1)->text());
    EXPECT_EQ(list->currentItem()->text(),"Foreground");
    button("Undo")->click();
    EXPECT_EQ(list->currentItem()->text(),selected);
    input("PositionX")->setValue(0.5);
    input("ScaleY")->setValue(0.5);
    EXPECT_DOUBLE_EQ(input("PositionY")->value(), -0.1);
    input("RotationZ")->setValue(90);
    EXPECT_DOUBLE_EQ(input("PositionX")->value(), 0.5);
    EXPECT_DOUBLE_EQ(input("PositionY")->value(), -0.1);

    // Change just the duplicate's pivot. A unit up in the profile now
    // corresponds to half a unit left in the group.
    QTimer::singleShot(0, &dialog, [&]
    {
        auto* shape = dialog.findChild<QDialog*>("SagaDrawingDialog");
        if (!shape) { ADD_FAILURE() << "Missing layer editor"; return; }
        auto* center = shape->findChild<QAction*>("DrawingPivotCenter");
        auto* replace = shape->findChild<QPushButton*>("DrawingSave");
        if (center && replace)
        {
            center->trigger();
            if (wait(replace)) replace->click();
        }
        if (shape->result() != QDialog::Accepted)
        {
            ADD_FAILURE() << "Could not replace the layer";
            shape->done(QDialog::Rejected);
        }
    });
    button("EditLayer")->click();
    ASSERT_TRUE(wait(button("EditLayer")));
    ASSERT_NE(list->currentItem()->text(), selected);
    EXPECT_NEAR(input("PositionX")->value(), 0, 0.001);
    EXPECT_NEAR(input("PositionY")->value(), -0.1, 0.001);
    button("Undo")->click();
    EXPECT_EQ(list->currentItem()->text(), selected);
    EXPECT_DOUBLE_EQ(input("PositionX")->value(), 0.5);
    button("LayerDown")->click();
    EXPECT_EQ(list->currentRow(), 1);
    EXPECT_EQ(list->currentItem()->text(), selected);
    button("Undo")->click();
    EXPECT_EQ(list->currentRow(), 0);
    button("Redo")->click();
    EXPECT_EQ(list->currentRow(), 1);
    button("Save")->click();
    ASSERT_EQ(result.parts.size(), 2u);
    EXPECT_EQ(result.sources.at(id), saved);
    EXPECT_GT(result.parts[0].transform.position[2], result.parts[1].transform.position[2]);
    EXPECT_DOUBLE_EQ(result.parts[1].transform.position[0], 0.5);
}

TEST_F(DrawingTest, LayerHandleGestureCommitsOnceAndEscapeKeepsRedo)
{
    using namespace SagaEditor;
    const ManagedToolRuntime tools(ResolveEditorToolchain().managedRuntime);
    if (!tools.Inspect(ManagedToolId::Packager).diagnostics.empty())
        GTEST_SKIP() << "SagaPackager is not staged for this editor build.";
    DrawingDialog editor(nullptr, "tile", {}, false, save);
    auto* surface = Show(editor);
    ASSERT_NE(surface, nullptr);
    editor.findChild<QToolButton*>("DrawingRectangle")->click();
    Drag(surface, -1, -1, 1, 1);
    editor.findChild<QPushButton*>("DrawingSave")->click();
    ASSERT_TRUE(IsFlatDrawing(id, saved));

    DrawingAssembly draft, result;
    draft.layers = true;
    draft.name = "Tiles";
    AssemblyDialog dialog(nullptr, draft, {id}, [&](const std::string&) { return saved; },
        [&](const DrawingAssembly& value) { result = value; return std::string{}; });
    dialog.show();
    const auto button = [&](const QString& key) { return dialog.findChild<QPushButton*>("Assembly" + key); };
    const auto value = [&](const QString& key)
    { return dialog.findChild<QDoubleSpinBox*>("Assembly" + key)->value(); };
    auto* preview = dialog.findChild<QWidget*>("AssemblyPreview");
    ASSERT_NE(preview, nullptr);
    button("Add")->click();
    QElapsedTimer timer;
    timer.start();
    while (!button("Add")->isEnabled() && timer.elapsed() < 16000)
    {
        QApplication::processEvents();
        QThread::msleep(3);
    }
    ASSERT_EQ(dialog.findChild<QListWidget*>("AssemblyParts")->count(), 1);
    QApplication::processEvents();
    (void)preview->grab();
    const auto send = [&](QEvent::Type type, QPointF p, Qt::KeyboardModifiers mods = Qt::NoModifier)
    {
        QMouseEvent event(type, p, preview->mapToGlobal(p),
            type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
            type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, mods);
        QApplication::sendEvent(preview, &event);
    };
    const int side = std::min(preview->width(), preview->height()) - 64;
    const QRectF frame((preview->width()-side)/2, (preview->height()-side)/2, side, side);
    const auto mesh = LayerSquare();
    PicturePicking camera;
    PictureView view;
    view.flatLayers = true;
    view.shadow = false;
    (void)RenderPicture({PictureObject{&mesh}}, view, &camera);
    const auto box = LayerHandles::Project(PictureObject{&mesh}, camera, frame);
    ASSERT_TRUE(box);
    const auto corner = box->corners[1];
    const auto arm = corner - box->pivot;
    send(QEvent::MouseButtonPress, corner);
    send(QEvent::MouseMove, corner - arm * 0.1);
    EXPECT_FALSE(button("Undo")->isEnabled());
    send(QEvent::MouseMove, corner - arm * 0.2);
    (void)preview->grab();
    send(QEvent::MouseButtonRelease, corner - arm * 0.25);
    EXPECT_NEAR(value("ScaleX"), 0.75, 0.001);
    EXPECT_NEAR(value("ScaleY"), 0.75, 0.001);
    button("Undo")->click();
    EXPECT_DOUBLE_EQ(value("ScaleX"), 1);
    EXPECT_DOUBLE_EQ(value("ScaleY"), 1);
    send(QEvent::MouseButtonPress, box->pivot);
    send(QEvent::MouseButtonRelease, box->pivot);
    EXPECT_TRUE(button("Redo")->isEnabled());

    const auto turn = box->stem - QPointF(0, 24);
    send(QEvent::MouseButtonPress, turn);
    send(QEvent::MouseMove, box->pivot + QPointF(80, -6), Qt::ShiftModifier);
    EXPECT_NEAR(value("RotationZ"), -90, 0.1);
    Key(preview, Qt::Key_Escape);
    send(QEvent::MouseButtonRelease, box->pivot);
    EXPECT_TRUE(dialog.isVisible());
    EXPECT_DOUBLE_EQ(value("RotationZ"), 0);
    EXPECT_TRUE(button("Redo")->isEnabled());
    button("Redo")->click();
    EXPECT_NEAR(value("ScaleX"), 0.75, 0.001);
    button("Duplicate")->click();
    dialog.findChild<QDoubleSpinBox*>("AssemblyScaleX")->setValue(0.375);
    dialog.findChild<QDoubleSpinBox*>("AssemblyScaleY")->setValue(0.375);
    auto* list = dialog.findChild<QListWidget*>("AssemblyParts");
    ASSERT_EQ(list->currentRow(), 0);
    // The smaller duplicate covers the centre. Select a visible pixel
    // of the layer behind it, then click back through the original's box.
    const auto left = box->pivot - QPointF(arm.x() * 0.8, 0);
    send(QEvent::MouseButtonPress, left);
    send(QEvent::MouseButtonRelease, left);
    EXPECT_EQ(list->currentRow(), 1);
    send(QEvent::MouseButtonPress, box->pivot);
    send(QEvent::MouseButtonRelease, box->pivot);
    EXPECT_EQ(list->currentRow(), 0);
    button("Save")->click();
    ASSERT_EQ(result.parts.size(), 2u);
    EXPECT_NEAR(result.parts[0].transform.scale[0], 0.375, 0.001);
    EXPECT_NEAR(result.parts[1].transform.scale[0], 0.75, 0.001);
    EXPECT_EQ(result.sources.at(id), saved);
}

TEST_F(DrawingTest, MultiSelectionTransformsCopiesAndUndoesAsOneUnit)
{
    using namespace SagaEditor;
    const ManagedToolRuntime tools(ResolveEditorToolchain().managedRuntime);
    if (!tools.Inspect(ManagedToolId::Packager).diagnostics.empty())
        GTEST_SKIP() << "SagaPackager is not staged for this editor build.";
    DrawingDialog editor(nullptr, "tile", {}, false, save);
    auto* surface = Show(editor);
    ASSERT_NE(surface, nullptr);
    editor.findChild<QToolButton*>("DrawingRectangle")->click();
    Drag(surface, -1, -1, 1, 1);
    editor.findChild<QPushButton*>("DrawingSave")->click();
    ASSERT_TRUE(IsFlatDrawing(id, saved));
    DrawingAssembly draft, result;
    draft.layers = true;
    draft.name = "Pair";
    AssemblyDialog dialog(nullptr, draft, {id}, [&](const std::string&) { return saved; },
        [&](const DrawingAssembly& next) { result = next; return std::string{}; });
    dialog.show();
    const auto button = [&](const QString& key) { return dialog.findChild<QPushButton*>("Assembly" + key); };
    const auto input = [&](const QString& key) { return dialog.findChild<QDoubleSpinBox*>("Assembly" + key); };
    auto* list = dialog.findChild<QListWidget*>("AssemblyParts");
    auto* preview = dialog.findChild<QWidget*>("AssemblyPreview");
    ASSERT_TRUE(list && preview);
    button("Add")->click();
    QElapsedTimer timer;
    timer.start();
    while (!button("Add")->isEnabled() && timer.elapsed() < 16000)
    {
        QApplication::processEvents();
        QThread::msleep(3);
    }
    ASSERT_EQ(list->count(), 1);
    button("Duplicate")->click();
    input("PositionX")->setValue(4);
    input("PositionY")->setValue(0);
    QApplication::processEvents();
    (void)preview->grab();
    ASSERT_EQ(list->selectedItems().size(), 1);

    const auto send = [&](QEvent::Type type, QPointF p, Qt::KeyboardModifiers mods = Qt::NoModifier)
    {
        QMouseEvent event(type, p, preview->mapToGlobal(p),
            type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
            type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, mods);
        QApplication::sendEvent(preview, &event);
    };
    const int side = std::min(preview->width(), preview->height()) - 64;
    const QRectF frame((preview->width()-side)/2, (preview->height()-side)/2, side, side);
    const auto mesh = LayerSquare();
    PictureObject right{&mesh}, left{&mesh};
    right.world[12] = 4;
    PicturePicking camera;
    PictureView view;
    view.flatLayers = true;
    view.shadow = false;
    (void)RenderPicture({right, left}, view, &camera);
    const auto box = LayerHandles::Group({-1, -1, 6, 2}, camera, frame);
    ASSERT_TRUE(box);
    const auto tile = box->pivot - QPointF(2 * box->pixelsPerUnit, 0);
    send(QEvent::MouseButtonPress, tile, Qt::ControlModifier);
    send(QEvent::MouseButtonRelease, tile, Qt::ControlModifier);
    ASSERT_EQ(list->selectedItems().size(), 2);
    EXPECT_FALSE(input("ScaleX")->isEnabled());
    EXPECT_FALSE(button("EditLayer")->isEnabled());
    EXPECT_DOUBLE_EQ(input("PositionX")->value(), 2);
    send(QEvent::MouseButtonPress, tile);
    send(QEvent::MouseMove, tile + QPointF(box->pixelsPerUnit, 0));
    EXPECT_NEAR(input("PositionX")->value(), 3, 0.001);
    Key(preview, Qt::Key_Escape);
    send(QEvent::MouseButtonRelease, tile);
    EXPECT_DOUBLE_EQ(input("PositionX")->value(), 2);
    ASSERT_EQ(list->selectedItems().size(), 2);

    const auto corner = box->corners[1];
    send(QEvent::MouseButtonPress, corner);
    send(QEvent::MouseButtonRelease, (corner + box->pivot) / 2);
    const auto turn = box->stem - QPointF(0, 24);
    send(QEvent::MouseButtonPress, turn);
    send(QEvent::MouseButtonRelease, box->pivot - QPointF(80, 0), Qt::ShiftModifier);
    button("Duplicate")->click();
    ASSERT_EQ(list->count(), 4);
    EXPECT_EQ(list->selectedItems().size(), 2);
    button("LayerDown")->click();
    EXPECT_TRUE(list->item(1)->isSelected() && list->item(2)->isSelected());
    button("Remove")->click();
    EXPECT_EQ(list->count(), 2);
    button("Undo")->click();
    ASSERT_EQ(list->count(), 4);
    EXPECT_TRUE(list->item(1)->isSelected() && list->item(2)->isSelected());
    button("Undo")->click();
    button("Undo")->click();
    ASSERT_EQ(list->count(), 2);
    EXPECT_EQ(list->selectedItems().size(), 2);
    list->setCurrentRow(0, QItemSelectionModel::ClearAndSelect);
    EXPECT_TRUE(input("ScaleX")->isEnabled());
    list->selectAll();
    ASSERT_EQ(list->selectedItems().size(), 2);
    input("PositionX")->setValue(5);
    button("Save")->click();
    ASSERT_EQ(result.parts.size(), 2u);
    for (int i = 0; i < 2; ++i)
    {
        const auto& t = result.parts[i].transform;
        EXPECT_NEAR(t.position[0], 5, 0.001);
        EXPECT_NEAR(t.position[1], i == 0 ? 1 : -1, 0.001);
        EXPECT_NEAR(RotationToEulerDegrees(t.rotation)[2], 90, 0.001);
        EXPECT_NEAR(t.scale[0], 0.5, 0.001);
        EXPECT_NEAR(t.scale[1], 0.5, 0.001);
    }
    EXPECT_GT(result.parts[0].transform.position[2], result.parts[1].transform.position[2]);
    EXPECT_EQ(result.parts[0].modelId, id);
    EXPECT_EQ(result.parts[1].modelId, id);
    EXPECT_EQ(result.sources.at(id), saved);
    EXPECT_TRUE(result.pendingDrawings.empty());
}

} // namespace
