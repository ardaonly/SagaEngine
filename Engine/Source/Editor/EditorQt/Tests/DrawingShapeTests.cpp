// SPDX-License-Identifier: MPL-2.0
/// @file DrawingShapeTests.cpp
/// @brief Drawing tests for shapes and the workspace: depth, cylinders, boxes,
///        curves, the pencil, zooming, pivots and references.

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

TEST_F(DrawingTest, CompiledPreviewTracksDepthWithoutRecompilingAndDropsInvalidOutlines)
{
    using namespace SagaEditor;
    const ManagedToolRuntime tools(ResolveEditorToolchain().managedRuntime);
    if (!tools.Inspect(ManagedToolId::Packager).diagnostics.empty())
        GTEST_SKIP() << "SagaPackager is not staged for this editor build.";

    DrawingDialog dialog(nullptr, "preview", {}, false, save);
    auto* surface = Show(dialog);
    auto* view = dialog.findChild<QWidget*>("DrawingPreview");
    ASSERT_TRUE(surface && view);
    Point(surface, -1, 1);
    Point(surface, 1, 1);
    Point(surface, 0, -1);
    Point(surface, -1, 1);
    QElapsedTimer wait;
    wait.start();
    while (view->cursor().shape() != Qt::OpenHandCursor && wait.elapsed() < 16000)
    {
        QApplication::processEvents();
        QThread::msleep(5);
    }
    ASSERT_EQ(view->cursor().shape(), Qt::OpenHandCursor);
    const auto flat = view->grab().toImage();
    auto* handle = dialog.findChild<QSlider*>("DrawingThicknessHandle");
    handle->setValue(22);
    const auto thin = view->grab().toImage();
    EXPECT_NE(flat, thin);
    handle->setValue(70);
    EXPECT_NE(thin, view->grab().toImage());
    EXPECT_EQ(view->cursor().shape(), Qt::OpenHandCursor);
    dialog.findChild<QPushButton*>("DrawingFlat")->click();
    EXPECT_EQ(flat, view->grab().toImage());
    Point(surface, 0, -1);
    dialog.findChild<QPushButton*>("DrawingDelete")->click();
    EXPECT_EQ(view->cursor().shape(), Qt::ArrowCursor);
    EXPECT_NE(flat, view->grab().toImage());
    EXPECT_TRUE(saved.empty());
}

TEST_F(DrawingTest, MovingPointInTexturedCopyKeepsDepthPivotUvAndMaterial)
{
    const std::string source = R"({
        "schemaVersion":2, "kind":"static-model", "assetId":"arrow.solid",
        "geometry":{"profile":{"layerId":"face","closed":true,"pivot":[3,4],"thickness":0.22,
            "uvRect":[0,0,0.5,1],"bodyUv":[0.875,0.5],
            "points":[{"id":"left","position":[2,5]},{"id":"right","position":[4,5]},
                      {"id":"tip","position":[3,3]}]}},
        "material":{"baseColor":[1,0.123456,1,1],"roughness":0.25,"shaderDependency":"renderer.solid",
                    "albedo":{"width":2,"height":1,"rgba8":"/wAA/wAA//8="}},
        "provenance":{"license":"LicenseRef-Project","origin":"Sign example","author":"Artist"}
    })";
    const auto before = QJsonDocument::fromJson(QByteArray::fromStdString(source)).object();
    DrawingDialog dialog(nullptr, "local-arrow", source, true, save);
    auto* surface = Show(dialog);
    ASSERT_NE(surface, nullptr);
    auto pixel = surface->grab().toImage().pixelColor(surface->rect().center());
    EXPECT_GT(pixel.red(), 240);
    EXPECT_LT(pixel.blue(), 10);
    Mouse(surface, QEvent::MouseButtonPress, 0, -1);
    Mouse(surface, QEvent::MouseMove, 0.5, -1);
    Mouse(surface, QEvent::MouseButtonRelease, 0.5, -1);
    dialog.findChild<QPushButton*>("DrawingSave")->click();
    ASSERT_EQ(id, "drawing.local-arrow");
    ASSERT_EQ(Points().size(), 3);
    EXPECT_EQ(Points()[2].toObject()["id"], "tip");
    EXPECT_DOUBLE_EQ(Points()[2].toObject()["position"].toArray()[0].toDouble(), 3.5);
    const auto original = before["geometry"].toObject()["profile"].toObject();
    const auto profile = Model()["geometry"].toObject()["profile"].toObject();
    for (const auto key : {"layerId", "thickness", "pivot", "uvRect", "bodyUv"})
        EXPECT_EQ(profile[key], original[key]) << key;
    EXPECT_EQ(Model()["material"], before["material"]);
    EXPECT_EQ(Model()["provenance"], before["provenance"]);

    DrawingDialog moved(nullptr, "arrow-hinge", source, true, save);
    auto* canvas = Show(moved);
    ASSERT_NE(canvas, nullptr);
    moved.findChild<QToolButton*>("DrawingPivot")->click();
    Point(canvas, -1, 1);
    moved.findChild<QPushButton*>("DrawingSave")->click();
    auto expected = original;
    expected["pivot"] = QJsonArray{2, 5};
    EXPECT_EQ(Model()["geometry"].toObject()["profile"].toObject(), expected);
    EXPECT_EQ(Model()["material"], before["material"]);
    for (const auto bad : {"-1", "0.000001", "16385", "null"})
    {
        auto invalid = source;
        invalid.replace(invalid.find("0.22"), 4, bad);
        DrawingDialog broken(nullptr, "bad", invalid, true, save);
        EXPECT_EQ(Show(broken), nullptr) << bad;
    }
}

TEST_F(DrawingTest, CylinderDimensionsSurviveSavingAndDraggingIsOneStep)
{
    DrawingDialog dialog(nullptr, "post", {}, false, save, DrawingDialog::Start::Cylinder);
    ASSERT_NE(Show(dialog), nullptr);
    auto* x = dialog.findChild<QDoubleSpinBox*>("DrawingWidth");
    auto* y = dialog.findChild<QDoubleSpinBox*>("DrawingHeight");
    auto* z = dialog.findChild<QDoubleSpinBox*>("DrawingThickness");
    auto* drag = dialog.findChild<QLabel*>("DrawingWidthHandle");
    ASSERT_TRUE(x && y && z && drag);
    EXPECT_DOUBLE_EQ(x->value(), 1.3);
    EXPECT_DOUBLE_EQ(y->value(), 1.3);
    EXPECT_DOUBLE_EQ(z->value(), 1);
    Mouse(drag, QEvent::MouseButtonPress, 0, 0);
    Mouse(drag, QEvent::MouseMove, 4, 0);
    Mouse(drag, QEvent::MouseMove, 8, 0);
    Mouse(drag, QEvent::MouseButtonRelease, 8, 0);
    EXPECT_GT(x->value(), 1.3);
    dialog.findChild<QPushButton*>("DrawingUndo")->click();
    EXPECT_DOUBLE_EQ(x->value(), 1.3);
    EXPECT_FALSE(dialog.findChild<QPushButton*>("DrawingUndo")->isEnabled());
    x->setValue(0.25);
    y->setValue(0.25);
    z->setValue(3);
    dialog.findChild<QPushButton*>("DrawingSave")->click();
    ASSERT_EQ(Points().size(), 32);
    const auto before = Points();
    DrawingDialog reopen(nullptr, "post", saved, false, save);
    ASSERT_NE(Show(reopen), nullptr);
    EXPECT_DOUBLE_EQ(reopen.findChild<QDoubleSpinBox*>("DrawingWidth")->value(), 0.25);
    EXPECT_DOUBLE_EQ(reopen.findChild<QDoubleSpinBox*>("DrawingHeight")->value(), 0.25);
    EXPECT_DOUBLE_EQ(reopen.findChild<QDoubleSpinBox*>("DrawingThickness")->value(), 3);
    reopen.findChild<QPushButton*>("DrawingFlat")->click();
    reopen.findChild<QPushButton*>("DrawingSave")->click();
    EXPECT_EQ(Points(), before);
    EXPECT_FALSE(Model()["geometry"].toObject()["profile"].toObject().contains("thickness"));
}

TEST_F(DrawingTest, NewBoxUsesFaceToolsAndApplyingRequiresAnActualChange)
{
    DrawingDialog box(nullptr, "block", {}, false, save, DrawingDialog::Start::Box);
    Show(box);
    auto* view = box.findChild<QWidget*>("FaceViewport");
    ASSERT_TRUE(view && view->isVisible());
    box.findChild<QPushButton*>("DrawingSave")->click();
    ASSERT_TRUE(Model()["geometry"].toObject().contains("quadMesh"));
    DrawingDialog edit(nullptr, "block-copy", saved, true, save, DrawingDialog::Start::Drawing, "DoorMesh");
    Show(edit);
    auto* apply = edit.findChild<QPushButton*>("DrawingSave");
    EXPECT_FALSE(apply->isEnabled());
    EXPECT_TRUE(edit.findChild<QLabel*>("DrawingStatus")->text().contains("DoorMesh"));
    edit.findChild<QPushButton*>("FaceInset")->click();
    edit.findChild<QPushButton*>("FaceApply")->click();
    EXPECT_TRUE(apply->isEnabled());
    edit.findChild<QPushButton*>("DrawingUndo")->click();
    EXPECT_FALSE(apply->isEnabled());
    edit.findChild<QPushButton*>("DrawingRedo")->click();
    apply->click();
    EXPECT_EQ(id, "drawing.block-copy");
}

TEST_F(DrawingTest, RectangleBendsAndSubdividesWithoutLosingTheCurve)
{
    DrawingDialog dialog(nullptr, "badge", {}, false, save);
    auto* surface = Show(dialog);
    ASSERT_NE(surface, nullptr);
    const auto tool = [&](const char* name) { return dialog.findChild<QToolButton*>(name); };
    auto* commit = dialog.findChild<QPushButton*>("DrawingSave");
    ASSERT_TRUE(commit && tool("DrawingRectangle") && tool("DrawingCurve"));
    tool("DrawingRectangle")->click();
    Drag(surface, -1, -0.5, 1, 0.5);
    EXPECT_TRUE(commit->isEnabled());
    EXPECT_FALSE(tool("DrawingRectangle")->isEnabled());
    tool("DrawingCurve")->click();
    Drag(surface, 0, -0.5, 0, -1.1);
    dialog.findChild<QPushButton*>("DrawingUndo")->click();
    EXPECT_DOUBLE_EQ(dialog.findChild<QDoubleSpinBox*>("DrawingHeight")->value(), 1);
    dialog.findChild<QPushButton*>("DrawingRedo")->click();
    EXPECT_NEAR(dialog.findChild<QDoubleSpinBox*>("DrawingHeight")->value(), 1.6, 0.001);
    commit->click();
    const auto curved = Points();
    ASSERT_EQ(curved.size(), 4);
    EXPECT_TRUE(curved[0].toObject().contains("outHandle"));
    EXPECT_TRUE(curved[1].toObject().contains("inHandle"));
    EXPECT_FALSE(curved[2].toObject().contains("inHandle"));

    const auto bytes = saved;
    DrawingDialog reopened(nullptr, "badge", bytes, false, save);
    auto* canvas = Show(reopened);
    ASSERT_NE(canvas, nullptr);
    Point(canvas, 0, -1.1);
    reopened.findChild<QPushButton*>("DrawingSave")->click();
    const auto split = Points();
    ASSERT_EQ(split.size(), 5);
    EXPECT_EQ(split[0].toObject()["id"], curved[0].toObject()["id"]);
    EXPECT_EQ(split[2].toObject()["id"], curved[1].toObject()["id"]);
    EXPECT_TRUE(split[1].toObject().contains("inHandle"));
    EXPECT_TRUE(split[1].toObject().contains("outHandle"));
    EXPECT_NEAR(split[1].toObject()["position"].toArray()[1].toDouble(), -1.1, 0.001);
}

TEST_F(DrawingTest, EllipseKeepsFourAnchorsWhenResizedAndRejectsBrokenHandles)
{
    DrawingDialog dialog(nullptr, "oval", {}, false, save);
    auto* surface = Show(dialog);
    ASSERT_NE(surface, nullptr);
    dialog.findChild<QToolButton*>("DrawingEllipse")->click();
    Drag(surface, 1, 0.5, -1, -0.5);
    dialog.findChild<QDoubleSpinBox*>("DrawingWidth")->setValue(4);
    dialog.findChild<QPushButton*>("DrawingSave")->click();
    const auto points = Points();
    ASSERT_EQ(points.size(), 4);
    for (const auto& p : points)
    {
        EXPECT_EQ(p.toObject()["inHandle"].toArray().size(), 2);
        EXPECT_EQ(p.toObject()["outHandle"].toArray().size(), 2);
    }
    EXPECT_DOUBLE_EQ(points[0].toObject()["position"].toArray()[0].toDouble(), 2);
    EXPECT_NEAR(points[1].toObject()["inHandle"].toArray()[0].toDouble(), 1.10457, 0.0001);
    const auto bytes = saved;
    DrawingDialog again(nullptr, "oval", bytes, false, save);
    ASSERT_NE(Show(again), nullptr);
    again.findChild<QPushButton*>("DrawingSave")->click();
    EXPECT_EQ(Points(), points);
    auto broken = bytes;
    const auto key = broken.find("\"outHandle\"");
    ASSERT_NE(key, std::string::npos);
    const auto left = broken.find('[', key);
    const auto right = broken.find(']', left);
    ASSERT_NE(right, std::string::npos);
    broken.replace(left, right - left + 1, "[2]");
    DrawingDialog foreign(nullptr, "broken", broken, false, save);
    EXPECT_EQ(Show(foreign), nullptr);
}

TEST_F(DrawingTest, MirroringAnOpenPenStrokeSharesTheSeamAndReversesHandles)
{
    DrawingDialog dialog(nullptr, "leaf", {}, false, save);
    auto* surface = Show(dialog);
    ASSERT_NE(surface, nullptr);
    Point(surface, 0, 1);
    Drag(surface, 1, 0, 1, -0.5);
    Point(surface, 0, -1);
    auto* mirror = dialog.findChild<QAction*>("DrawingMirrorLR");
    ASSERT_NE(mirror, nullptr);
    mirror->trigger();
    auto* commit = dialog.findChild<QPushButton*>("DrawingSave");
    EXPECT_TRUE(commit->isEnabled());
    dialog.findChild<QPushButton*>("DrawingUndo")->click();
    EXPECT_FALSE(commit->isEnabled());
    dialog.findChild<QPushButton*>("DrawingRedo")->click();
    commit->click();
    const auto result = Points();
    ASSERT_EQ(result.size(), 4);
    EXPECT_NE(result[1].toObject()["id"], result[3].toObject()["id"]);
    EXPECT_EQ(result[3].toObject()["position"].toArray(), (QJsonArray{-1, 0}));
    EXPECT_EQ(result[3].toObject()["inHandle"].toArray(), (QJsonArray{-1, -0.5}));
    EXPECT_EQ(result[3].toObject()["outHandle"].toArray(), (QJsonArray{-1, 0.5}));
}

TEST_F(DrawingTest, PencilSimplifiesAndClosesTheWholeStrokeAsOneEdit)
{
    DrawingDialog dialog(nullptr, "patch", {}, false, save);
    auto* surface = Show(dialog);
    ASSERT_NE(surface, nullptr);
    dialog.findChild<QToolButton*>("DrawingPencil")->click();
    Mouse(surface, QEvent::MouseButtonPress, -1, -1);
    for (int i = 1; i <= 20; ++i) Mouse(surface, QEvent::MouseMove, i / 10.0 - 1, -1);
    Mouse(surface, QEvent::MouseMove, 1, 1);
    Mouse(surface, QEvent::MouseMove, -1, 1);
    Mouse(surface, QEvent::MouseButtonRelease, -1, -1);
    auto* undo = dialog.findChild<QPushButton*>("DrawingUndo");
    undo->click();
    EXPECT_FALSE(undo->isEnabled());
    EXPECT_TRUE(dialog.findChild<QToolButton*>("DrawingEllipse")->isEnabled());
    dialog.findChild<QPushButton*>("DrawingRedo")->click();
    dialog.findChild<QPushButton*>("DrawingSave")->click();
    ASSERT_EQ(Points().size(), 4);
    EXPECT_TRUE(Model()["geometry"].toObject()["profile"].toObject()["closed"].toBool());
}

TEST_F(DrawingTest, CurvedLayerWaitsForThePackagerAndKeepsEditableHandles)
{
    using namespace SagaEditor;
    const ManagedToolRuntime tools(ResolveEditorToolchain().managedRuntime);
    if (!tools.Inspect(ManagedToolId::Packager).diagnostics.empty())
        GTEST_SKIP() << "SagaPackager is not staged for this editor build.";
    DrawingDialog dialog(nullptr, "seal", {}, false, save, DrawingDialog::Start::Layer);
    auto* canvas = Show(dialog);
    ASSERT_NE(canvas, nullptr);
    dialog.findChild<QToolButton*>("DrawingEllipse")->click();
    Drag(canvas, -1, -1, 1, 1);
    auto* add = dialog.findChild<QPushButton*>("DrawingSave");
    QElapsedTimer wait;
    wait.start();
    while (!add->isEnabled() && wait.elapsed() < 16000)
    {
        QApplication::processEvents();
        QThread::msleep(5);
    }
    ASSERT_TRUE(add->isEnabled()) << dialog.findChild<QLabel*>("DrawingStatus")->text().toStdString();
    add->click();
    EXPECT_TRUE(IsFlatDrawing(id, saved));
    ASSERT_EQ(Points().size(), 4);
    EXPECT_TRUE(Points()[2].toObject().contains("outHandle"));
}

TEST_F(DrawingTest, WheelAnchorsAtTheCursorAndBothPanGesturesLeaveHistoryAlone)
{
    DrawingDialog dialog(nullptr, "map", {}, false, save);
    auto* canvas = Show(dialog);
    ASSERT_NE(canvas, nullptr);
    auto* zoom = dialog.findChild<QToolButton*>("DrawingZoomReset");
    auto* undo = dialog.findChild<QPushButton*>("DrawingUndo");
    ASSERT_TRUE(zoom && undo);
    const auto scale = std::min(canvas->width(), canvas->height()) / 4.0;
    const QPointF at(canvas->width()/2.0 + scale/2, canvas->height()/2.0 - scale/2);
    QWheelEvent wheel(at, canvas->mapToGlobal(at), QPoint{}, QPoint(0, 120),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(canvas, &wheel);
    EXPECT_EQ(zoom->text(), "125%");
    EXPECT_FALSE(undo->isEnabled());
    Point(canvas, 0.5, 0.5);
    Mouse(canvas, QEvent::MouseButtonPress, 0, 0, Qt::MiddleButton);
    Mouse(canvas, QEvent::MouseMove, 0.5, -0.5, Qt::MiddleButton);
    Mouse(canvas, QEvent::MouseButtonRelease, 0.5, -0.5, Qt::MiddleButton);
    Point(canvas, -0.25, 0);
    Key(canvas, Qt::Key_Space);
    Drag(canvas, 0, 0, -0.25, 0.25);
    Key(canvas, Qt::Key_Space, QEvent::KeyRelease);
    Point(canvas, 0.75, -1);
    dialog.findChild<QPushButton*>("DrawingClose")->click();
    Key(canvas, Qt::Key_F);
    undo->click();
    EXPECT_TRUE(dialog.findChild<QPushButton*>("DrawingClose")->isEnabled());
    zoom->click();
    EXPECT_EQ(zoom->text(), "100%");
    dialog.findChild<QPushButton*>("DrawingRedo")->click();
    dialog.findChild<QPushButton*>("DrawingSave")->click();
    const auto points = Points();
    ASSERT_EQ(points.size(), 3);
    EXPECT_EQ(points[0].toObject()["position"].toArray(), (QJsonArray{0.5, 0.5}));
    EXPECT_EQ(points[1].toObject()["position"].toArray(), (QJsonArray{-0.5, 0.5}));
    EXPECT_EQ(points[2].toObject()["position"].toArray(), (QJsonArray{0.5, -0.5}));
}

TEST_F(DrawingTest, EscapeRestoresTheViewAndZoomNeverInterruptsADrag)
{
    DrawingDialog dialog(nullptr, "tile", {}, false, save);
    auto* canvas = Show(dialog);
    ASSERT_NE(canvas, nullptr);
    auto* zoom = dialog.findChild<QToolButton*>("DrawingZoomReset");
    ASSERT_NE(zoom, nullptr);
    Mouse(canvas, QEvent::MouseButtonPress, 0, 0, Qt::MiddleButton);
    Mouse(canvas, QEvent::MouseMove, 1, 1, Qt::MiddleButton);
    Key(canvas, Qt::Key_Escape);
    Mouse(canvas, QEvent::MouseButtonRelease, 1, 1, Qt::MiddleButton);
    EXPECT_TRUE(dialog.isVisible());
    EXPECT_FALSE(dialog.findChild<QPushButton*>("DrawingUndo")->isEnabled());
    dialog.findChild<QToolButton*>("DrawingRectangle")->click();
    Mouse(canvas, QEvent::MouseButtonPress, -1, -1);
    Key(canvas, Qt::Key_Plus);
    Mouse(canvas, QEvent::MouseButtonRelease, 1, 1);
    EXPECT_EQ(zoom->text(), "100%");
    for (int i = 0; i < 24; ++i) Key(canvas, Qt::Key_Plus);
    EXPECT_EQ(zoom->text(), "6400%");
    for (int i = 0; i < 36; ++i) Key(canvas, Qt::Key_Minus);
    EXPECT_EQ(zoom->text(), "5%");
    Key(canvas, Qt::Key_0);
    EXPECT_EQ(zoom->text(), "100%");
    dialog.findChild<QPushButton*>("DrawingSave")->click();
    ASSERT_EQ(Points().size(), 4);
    EXPECT_EQ(Points()[0].toObject()["position"].toArray(), (QJsonArray{-1, -1}));
}

TEST_F(DrawingTest, PivotDragSnapsCancelsAndUndoesWithoutMovingTheOutline)
{
    DrawingDialog dialog(nullptr, "hinge", {}, false, save);
    auto* canvas = Show(dialog);
    ASSERT_NE(canvas, nullptr);
    auto* pivot = dialog.findChild<QToolButton*>("DrawingPivot");
    auto* x = dialog.findChild<QDoubleSpinBox*>("DrawingPivotX");
    auto* y = dialog.findChild<QDoubleSpinBox*>("DrawingPivotY");
    ASSERT_TRUE(pivot && x && y);
    EXPECT_FALSE(pivot->isEnabled());
    dialog.findChild<QToolButton*>("DrawingRectangle")->click();
    Drag(canvas, -1, -0.5, 1, 0.5);
    Point(canvas, -1, -0.5);
    dialog.findChild<QAction*>("DrawingPivotSelected")->trigger();
    EXPECT_TRUE(pivot->isChecked());
    EXPECT_DOUBLE_EQ(x->value(), -1);
    EXPECT_DOUBLE_EQ(y->value(), -0.5);
    Key(canvas, Qt::Key_Delete);
    dialog.findChild<QCheckBox*>("DrawingSnap")->setChecked(false);
    Drag(canvas, 0.2, 0.3, 0.99, 0.49);
    EXPECT_DOUBLE_EQ(x->value(), 1);
    EXPECT_DOUBLE_EQ(y->value(), 0.5);
    dialog.findChild<QPushButton*>("DrawingUndo")->click();
    EXPECT_DOUBLE_EQ(x->value(), -1);
    dialog.findChild<QPushButton*>("DrawingRedo")->click();
    EXPECT_DOUBLE_EQ(x->value(), 1);
    Mouse(canvas, QEvent::MouseButtonPress, 0, 0);
    Mouse(canvas, QEvent::MouseMove, -0.5, 0.25);
    Key(canvas, Qt::Key_Escape);
    Mouse(canvas, QEvent::MouseButtonRelease, -0.5, 0.25);
    EXPECT_DOUBLE_EQ(x->value(), 1);
    EXPECT_DOUBLE_EQ(y->value(), 0.5);
    dialog.findChild<QCheckBox*>("DrawingSnap")->setChecked(true);
    Mouse(canvas, QEvent::MouseButtonPress, 0.99, 0.49, Qt::LeftButton, Qt::AltModifier);
    Mouse(canvas, QEvent::MouseButtonRelease, 0.99, 0.49, Qt::LeftButton, Qt::AltModifier);
    EXPECT_NEAR(x->value(), 0.99, 1e-5);
    EXPECT_NEAR(y->value(), 0.49, 1e-5);
    dialog.findChild<QAction*>("DrawingPivotBottom")->trigger();
    EXPECT_DOUBLE_EQ(x->value(), 0);
    EXPECT_DOUBLE_EQ(y->value(), -0.5);
    Key(canvas, Qt::Key_Right);
    EXPECT_NEAR(x->value(), 0.1, 1e-5);
    Key(canvas, Qt::Key_P);
    EXPECT_FALSE(pivot->isChecked());
    dialog.findChild<QPushButton*>("DrawingSave")->click();
    ASSERT_EQ(Points().size(), 4);
    EXPECT_EQ(Points()[0].toObject()["position"].toArray(), (QJsonArray{-1, -0.5}));
    const auto origin = Model()["geometry"].toObject()["profile"].toObject()["pivot"].toArray();
    ASSERT_EQ(origin.size(), 2);
    EXPECT_NEAR(origin[0].toDouble(), 0.1, 1e-5);
    EXPECT_DOUBLE_EQ(origin[1].toDouble(), -0.5);
}

TEST_F(DrawingTest, NumericPivotSurvivesReopeningWithoutRewritingBezierPoints)
{
    DrawingDialog dialog(nullptr, "wheel", {}, false, save);
    auto* canvas = Show(dialog);
    ASSERT_NE(canvas, nullptr);
    dialog.findChild<QToolButton*>("DrawingEllipse")->click();
    Drag(canvas, -1, -1, 1, 1);
    dialog.findChild<QPushButton*>("DrawingSave")->click();
    const auto before = Points();
    ASSERT_EQ(before.size(), 4);
    const auto original = saved;
    DrawingDialog edit(nullptr, "wheel", original, false, save);
    auto* surface = Show(edit);
    ASSERT_NE(surface, nullptr);
    Key(surface, Qt::Key_P);
    edit.findChild<QDoubleSpinBox*>("DrawingPivotX")->setValue(-0.125);
    edit.findChild<QDoubleSpinBox*>("DrawingPivotY")->setValue(0.3125);
    edit.findChild<QPushButton*>("DrawingSave")->click();
    EXPECT_EQ(Points(), before);
    const auto revised = saved;
    DrawingDialog reopened(nullptr, "wheel", revised, false, save);
    ASSERT_NE(Show(reopened), nullptr);
    reopened.findChild<QToolButton*>("DrawingPivot")->click();
    auto* x = reopened.findChild<QDoubleSpinBox*>("DrawingPivotX");
    auto* y = reopened.findChild<QDoubleSpinBox*>("DrawingPivotY");
    EXPECT_DOUBLE_EQ(x->value(), -0.125);
    EXPECT_DOUBLE_EQ(y->value(), 0.3125);
    reopened.findChild<QAction*>("DrawingPivotCenter")->trigger();
    EXPECT_DOUBLE_EQ(x->value(), 0);
    EXPECT_DOUBLE_EQ(y->value(), 0);
    reopened.findChild<QAction*>("DrawingPivotOriginal")->trigger();
    EXPECT_DOUBLE_EQ(x->value(), -0.125);
    EXPECT_DOUBLE_EQ(y->value(), 0.3125);
}

TEST_F(DrawingTest, WorkspaceOpensMaximizedAndFocusKeepsBothPagesAndHistory)
{
    DrawingDialog dialog(nullptr,"switch",{},false,save);
    auto* surface = Show(dialog);
    ASSERT_TRUE(dialog.isMaximized());
    EXPECT_TRUE(dialog.windowFlags().testFlag(Qt::WindowMaximizeButtonHint));
    auto* focus = dialog.findChild<QToolButton*>("CanvasFocus");
    auto* full = dialog.findChild<QToolButton*>("CanvasFullScreen");
    ASSERT_TRUE(focus && full && surface);
    const auto normal = surface->width();
    focus->click();
    QApplication::processEvents();
    EXPECT_GT(surface->width(),normal);
    dialog.findChild<QPushButton*>("DrawingModel3D")->click();
    QApplication::processEvents();
    for (auto* pane : dialog.findChildren<QScrollArea*>("CanvasInspector"))
        EXPECT_FALSE(pane->isVisible());
    full->click();
    EXPECT_TRUE(dialog.isFullScreen());
    Key(&dialog,Qt::Key_Escape);
    EXPECT_TRUE(dialog.isMaximized());
    EXPECT_FALSE(dialog.isFullScreen());
    EXPECT_TRUE(focus->isChecked());
    Key(&dialog,Qt::Key_Escape);
    EXPECT_FALSE(focus->isChecked());
    EXPECT_TRUE(dialog.isVisible());
    EXPECT_FALSE(dialog.findChild<QPushButton*>("DrawingUndo")->isEnabled());
    dialog.showNormal();
    full->click();
    full->click();
    EXPECT_FALSE(dialog.isMaximized());
    EXPECT_FALSE(dialog.isFullScreen());
}

TEST_F(DrawingTest, LayersAndPartsShareTheLargeWorkspace)
{
    for (bool layers : {true,false})
    {
        SagaEditor::DrawingAssembly draft;
        draft.layers = layers;
        SagaEditor::AssemblyDialog dialog(nullptr,draft,{},[](const auto&) { return std::string{}; },
                                         [](const auto&) { return std::string{}; });
        dialog.show();
        QApplication::processEvents();
        EXPECT_TRUE(dialog.isMaximized());
        auto* view = dialog.findChild<QWidget*>("AssemblyPreview");
        ASSERT_NE(view,nullptr);
        auto* focus = dialog.findChild<QToolButton*>("CanvasFocus");
        ASSERT_NE(focus,nullptr);
        const auto width = view->width();
        focus->click();
        QApplication::processEvents();
        EXPECT_GT(view->width(),width);
        focus->click();
        QApplication::processEvents();
        EXPECT_EQ(view->width(),width);
    }
}

TEST_F(DrawingTest, ShapeStartersBecomeNormalPointsAndUndoAsOneEdit)
{
    for (auto [name,n] : {std::pair{"Star",10}, {"Bolt",7}, {"Shield",8}})
    {
        DrawingDialog dialog(nullptr,name,{},false,save);
        ASSERT_TRUE(Show(dialog));
        auto* start = dialog.findChild<QToolButton*>("CanvasStart"+QString(name));
        ASSERT_TRUE(start && start->isVisible());
        start->click();
        EXPECT_FALSE(start->isVisible());
        auto* back = dialog.findChild<QPushButton*>("DrawingUndo");
        back->click();
        EXPECT_FALSE(back->isEnabled());
        EXPECT_TRUE(start->isVisible());
        dialog.findChild<QPushButton*>("DrawingRedo")->click();
        auto* commit = dialog.findChild<QPushButton*>("DrawingSave");
        ASSERT_TRUE(commit->isEnabled());
        commit->click();
        EXPECT_EQ(Points().size(),n);
        DrawingDialog reopened(nullptr,name,saved,false,save);
        ASSERT_TRUE(Show(reopened));
        EXPECT_FALSE(reopened.findChild<QToolButton*>("CanvasStartStar")->isVisible());
    }
}

TEST_F(DrawingTest, DroppedReferenceStaysOutOfTheSavedDrawingAndUndoStack)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto path = dir.filePath("tracing.png");
    QImage guide(96,48,QImage::Format_RGB32);
    guide.fill(Qt::red);
    ASSERT_TRUE(guide.save(path));
    DrawingDialog dialog(nullptr,"trace",{},false,save);
    auto* surface = Show(dialog);
    ASSERT_TRUE(surface);
    QMimeData mime;
    const auto drop = [&](const QString& file)
    {
        mime.setUrls({QUrl::fromLocalFile(file)});
        const auto pos = surface->rect().center();
        QDragEnterEvent enter(pos,Qt::CopyAction,&mime,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(surface,&enter);
        QDropEvent event(pos,Qt::CopyAction,&mime,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(surface,&event);
        EXPECT_TRUE(event.isAccepted());
    };
    drop(path);
    auto* fade = dialog.findChild<QSlider*>("DrawingReferenceOpacity");
    ASSERT_TRUE(fade && fade->isVisible());
    fade->setValue(100);
    const auto sample = [surface]
    {
        const auto image = surface->grab().toImage();
        return image.pixelColor(image.width()*45/100,image.height()*45/100);
    };
    const auto ink = sample();
    EXPECT_GT(ink.red(),ink.green()+150);
    fade->setValue(0);
    EXPECT_NE(sample(),ink);
    drop(dir.filePath("missing.png"));
    fade->setValue(100);
    EXPECT_EQ(sample(),ink);
    EXPECT_FALSE(dialog.findChild<QPushButton*>("DrawingUndo")->isEnabled());
    dialog.findChild<QToolButton*>("CanvasStartStar")->click();
    dialog.findChild<QPushButton*>("DrawingSave")->click();
    ASSERT_FALSE(saved.empty());
    const auto traced = saved;
    DrawingDialog clean(nullptr,"trace",{},false,save);
    ASSERT_TRUE(Show(clean));
    clean.findChild<QToolButton*>("CanvasStartStar")->click();
    clean.findChild<QPushButton*>("DrawingSave")->click();
    ASSERT_EQ(clean.result(),QDialog::Accepted);
    EXPECT_EQ(saved,traced);
}

} // namespace
