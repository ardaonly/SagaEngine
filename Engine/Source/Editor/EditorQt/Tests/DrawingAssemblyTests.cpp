// SPDX-License-Identifier: MPL-2.0
/// @file DrawingAssemblyTests.cpp
/// @brief Drawing tests for assemblies: motion, drops, picking, the gizmo,
///        handles, the camera and alignment.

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

TEST_F(DrawingTest, AssemblyMotionTurnsOffsetsAndClampsOneRatioForAllParts)
{
    using namespace SagaEditor;
    std::vector<AssemblyPart> parts(3);
    parts[0].transform.position = {1, 2, -1};
    parts[2].transform.position = {3, 2, -1};
    parts[2].transform.scale = {2, 500, 1};
    parts[2].transform.rotation = EulerDegreesToRotation({90, 0, 0});
    AssemblyMotion motion;
    motion.rotation = EulerDegreesToRotation({0, 0, 90});
    motion.delta = {0, 0, 3};
    motion.factor = 4;
    ASSERT_TRUE(motion.Apply(parts, {0, 2}, {2, 2, -1}));
    EXPECT_DOUBLE_EQ(motion.factor, 2);
    EXPECT_NEAR(parts[0].transform.position[0], 2, 1.e-5);
    EXPECT_NEAR(parts[0].transform.position[1], 0, 1.e-5);
    EXPECT_NEAR(parts[2].transform.position[1], 4, 1.e-5);
    EXPECT_NEAR(parts[2].transform.position[2], 2, 1.e-5);
    EXPECT_DOUBLE_EQ(parts[0].transform.scale[0], 2);
    EXPECT_DOUBLE_EQ(parts[2].transform.scale[0], 4);
    EXPECT_DOUBLE_EQ(parts[2].transform.scale[1], 1000);
    for (double q : parts[2].transform.rotation) EXPECT_NEAR(q, 0.5, 1.e-5);
    EXPECT_EQ(parts[1].transform.position, SceneTransformReadModel{}.position);
    const auto before = parts;
    motion = {};
    motion.delta[1] = 99999;
    EXPECT_FALSE(motion.Apply(parts, {0, 2}, {}));
    EXPECT_EQ(parts[0].transform.position, before[0].transform.position);
    EXPECT_EQ(parts[2].transform.position, before[2].transform.position);
}

TEST_F(DrawingTest, AssemblyDropUsesTheActualSlopeAndCarriesUnsupportedParts)
{
    using namespace SagaEditor;
    auto foot = std::make_shared<PictureMesh>();
    foot->vertices = {{{-1, 0, -1}}, {{1, 0, -1}}, {{1, 0, 1}}, {{-1, 0, 1}}};
    foot->indices = {0, 2, 1, 0, 3, 2};
    auto slope = std::make_shared<PictureMesh>(*foot);
    for (auto& v : slope->vertices) v[1] = v[0];
    std::map<std::string, std::shared_ptr<PictureMesh>> meshes{{"foot", foot}, {"slope", slope}};
    std::vector<AssemblyPart> parts{{"A", "foot", {}, {}}, {"B", "foot", {}, {}}, {"C", "slope", {}, {}}};
    parts[0].transform.position = {0, 5, 0};
    parts[0].transform.scale[0] = 0.5;
    parts[1].transform.position = {5, 7, 0};
    parts[2].transform.position[1] = 1;
    const auto contact = DropAssemblySelection(parts, {0, 1}, meshes);
    ASSERT_TRUE(contact);
    EXPECT_EQ(contact->support, 2u);
    EXPECT_DOUBLE_EQ(contact->distance, 3.5);
    EXPECT_DOUBLE_EQ(parts[0].transform.position[1], 1.5);
    EXPECT_DOUBLE_EQ(parts[1].transform.position[1], 3.5);
    EXPECT_DOUBLE_EQ(parts[2].transform.position[1], 1);
    const auto again = DropAssemblySelection(parts, {0, 1}, meshes);
    ASSERT_TRUE(again);
    EXPECT_DOUBLE_EQ(again->distance, 0);
    EXPECT_FALSE(DropAssemblySelection(parts, {1}, meshes));
    EXPECT_FALSE(DropAssemblySelection(parts, {0, 1, 2}, meshes));
    parts[0].transform.position[1] = 1;
    EXPECT_FALSE(DropAssemblySelection(parts, {0, 1}, meshes));
    EXPECT_DOUBLE_EQ(parts[1].transform.position[1], 3.5);
}

TEST_F(DrawingTest, AssemblyPicksTheFrontObjectAndKeepsTheCameraFixedDuringDrag)
{
    using namespace SagaEditor;
    PictureMesh mesh;
    mesh.vertices = {{{-1, -1, 0, 0, 0, 1}}, {{1, -1, 0, 0, 0, 1}}, {{0, 1, 0, 0, 0, 1}}};
    mesh.indices = {0, 1, 2};
    SceneTransformReadModel transform;
    transform.position[2] = 1;
    auto front = TransformedPicture(mesh, transform);
    PictureObject rear{&mesh};
    const PictureView view{100, 0, 0, false};
    PicturePicking map;
    const auto first = RenderPicture({front, rear}, view, &map);
    EXPECT_EQ(first.rgba8, RenderPicture({front, rear}, view).rgba8);
    ASSERT_EQ(map.hits.size(), 10000u);
    EXPECT_EQ(map.hits[0].object, -1);
    EXPECT_EQ(map.hits[5050].object, 0);
    EXPECT_GT(map.hits[5050].unitsPerFrame, 0);
    map.holdFrame = true;
    front.world[12] += 0.4f * map.hits[5050].unitsPerFrame;
    (void)RenderPicture({front, rear}, view, &map);
    EXPECT_EQ(map.hits[5050].object, 1);
    EXPECT_EQ(map.hits[5090].object, 0);
    (void)RenderPicture({}, view, &map);
    EXPECT_TRUE(map.hits.empty());
}

TEST_F(DrawingTest, AssemblyGizmoUsesTheFittedCameraAndDoesNotAccumulateDragUpdates)
{
    using namespace SagaEditor;
    AssemblyGizmo gizmo;
    PicturePicking map;
    map.eye = {0, 0, 5};
    map.scale = 1;
    map.offsetX = 0.375f;
    map.offsetY = 0.625f;
    // 400 logical pixels, 80 pixels per unit at z=0. The render target
    // and the projected origin are both off centre in the widget.
    const QRectF frame(80, 10, 400, 400);
    const QPointF pivot(230, 260);
    const PictureView view{168, 0, 0, false};
    const PictureBounds bounds{{-1, -1, -1}, {1, 1, 1}};
    SceneTransformReadModel start;
    start.position = {1.25, -2, 0};
    gizmo.SetMode(GizmoMode::Translate);
    gizmo.Fit(view, map, frame, bounds, start);
    const auto press = pivot + QPointF(55, 0);
    EXPECT_EQ(gizmo.Hit(press), GizmoHandle::AxisX);
    ASSERT_TRUE(gizmo.Begin(press));
    (void)gizmo.Drag(press + QPointF(12, 0), false);
    auto next = gizmo.Drag(press + QPointF(35, 0), true);
    ASSERT_TRUE(next);
    EXPECT_NEAR(next->position[0], 1.65, 0.001);
    EXPECT_DOUBLE_EQ(next->position[1], -2);
    EXPECT_DOUBLE_EQ(next->position[2], 0);
    EXPECT_EQ(gizmo.Drag(press, false)->position, start.position);
    gizmo.End();
    EXPECT_FALSE(gizmo.Drag(press, false));
    gizmo.SetMode(GizmoMode::Rotate);
    gizmo.Fit(view, map, frame, bounds, start);
    const auto ring = [&](double degrees)
    {
        const auto radians = degrees * 3.141592653589793 / 180;
        return pivot + QPointF(88 * std::cos(radians), -88 * std::sin(radians));
    };
    ASSERT_EQ(gizmo.Hit(ring(37)), GizmoHandle::RotationZ);
    ASSERT_TRUE(gizmo.Begin(ring(37)));
    next = gizmo.Drag(ring(65), true);
    ASSERT_TRUE(next);
    EXPECT_NEAR(RotationToEulerDegrees(next->rotation)[2], 30, 0.001);
    gizmo.End();
    gizmo.SetMode(GizmoMode::Scale);
    start.rotation = EulerDegreesToRotation({0, 0, 90});
    start.scale = {2, 1, 0.5};
    gizmo.Fit(view, map, frame, bounds, start);
    const auto tip = pivot - QPointF(0, 60);
    ASSERT_EQ(gizmo.Hit(tip), GizmoHandle::AxisX) << "Scale follows the rotated part";
    ASSERT_TRUE(gizmo.Begin(tip));
    next = gizmo.Drag(tip - QPointF(0, 30), false);
    ASSERT_TRUE(next);
    EXPECT_NEAR(next->scale[0], 3, 0.001);
    EXPECT_DOUBLE_EQ(next->scale[1], 1);
    EXPECT_EQ(next->rotation, start.rotation);
    gizmo.End();
    ASSERT_TRUE(gizmo.Begin(pivot));
    next = gizmo.Drag(pivot + QPointF(120, 0), false);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->scale, (std::array<double, 3>{4, 2, 1}));
    gizmo.End();
}

TEST_F(DrawingTest, AssemblyHandlesMoveTheSelectedPartOnceAndEscapeKeepsRedo)
{
    using namespace SagaEditor;
    const ManagedToolRuntime tools(ResolveEditorToolchain().managedRuntime);
    if (!tools.Inspect(ManagedToolId::Packager).diagnostics.empty())
        GTEST_SKIP() << "SagaPackager is not staged for this editor build.";
    DrawingDialog box(nullptr, "block", {}, false, save, DrawingDialog::Start::Box);
    Show(box);
    box.findChild<QPushButton*>("DrawingSave")->click();
    ASSERT_FALSE(saved.empty());
    DrawingAssembly draft, result;
    draft.name = "Two blocks";
    draft.rootId = "group";
    draft.sources[id] = saved;
    draft.parts = {{"Top", id, "top", {}}, {"Base", id, "base", {}}};
    draft.parts[1].transform.position[1] = -2;
    AssemblyDialog dialog(nullptr, draft, {}, {}, [&](const auto& d) { result = d; return std::string{}; });
    dialog.show();
    const auto button = [&](const QString& key) { return dialog.findChild<QPushButton*>("Assembly" + key); };
    auto* view = dialog.findChild<QWidget*>("AssemblyPreview");
    auto* x = dialog.findChild<QDoubleSpinBox*>("AssemblyPositionX");
    ASSERT_TRUE(view && x && button("ToolMove") && button("ToolMove")->isChecked());
    QElapsedTimer timer;
    timer.start();
    while (!button("Save")->isEnabled() && timer.elapsed() < 16000)
    {
        QApplication::processEvents();
        QThread::msleep(3);
    }
    ASSERT_TRUE(button("Save")->isEnabled());
    // The model completion posts a layout request for the new status text.
    // Let it settle before choosing a point in the fitted camera.
    QApplication::processEvents();
    // Take the handle from the actual pixels. This also tests the off-axis
    // camera fit, frame margins and the mapping back from the widget to a ray.
    const auto arrow = [&]
    {
        const auto pixmap = view->grab();
        const auto image = pixmap.toImage();
        const auto isAxis = [&](int x, int y)
        {
            const auto color = image.pixelColor(x, y);
            return color.red() > 220 && color.green() < 90 && color.blue() < 90;
        };
        // A round pen extends past the pickable tip. Aim inside the
        // shaft, halfway between its red edges, in device-independent pixels.
        const auto ratio = pixmap.devicePixelRatio();
        int tip = -1;
        for (int col = image.width() - 1; col >= 0 && tip < 0; --col)
            for (int y = 0; y < image.height(); ++y)
                if (isAxis(col, y)) { tip = col; break; }
        if (tip < 0) return QPointF{};
        const int col = tip - qRound(8 * ratio);
        if (col < 0) return QPointF{};
        int top = -1, bottom = -1;
        for (int y = 0; y < image.height(); ++y)
            if (isAxis(col, y))
            {
                if (top < 0) top = y;
                bottom = y;
            }
        if (top < 0) return QPointF{};
        return QPointF(col + 0.5, (top + bottom + 1) * 0.5) / ratio;
    };
    const auto mouse = [&](QEvent::Type type, QPointF p)
    {
        QMouseEvent event(type, p, view->mapToGlobal(p),
            type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
            type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::ShiftModifier);
        QApplication::sendEvent(view, &event);
        QApplication::processEvents();
    };
    // A zoom away from the pivot shifts the projection. The arrow pixels
    // must still pick the very same axis as the original camera.
    const QPointF anchor(view->width() * 0.46, view->height() * 0.3);
    QWheelEvent wheel(anchor, view->mapToGlobal(anchor), QPoint{}, QPoint(0, 120),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view, &wheel);
    EXPECT_FALSE(button("Undo")->isEnabled());
    const auto startSize = view->size();
    auto at = arrow();
    ASSERT_FALSE(at.isNull());
    mouse(QEvent::MouseButtonPress, at);
    ASSERT_EQ(view->size(), startSize) << "The drag hint changed the camera frame";
    ASSERT_FALSE(button("Save")->isEnabled()) << "The X handle did not start a drag";
    mouse(QEvent::MouseMove, at + QPointF(14, 0));
    EXPECT_FALSE(button("Save")->isEnabled());
    mouse(QEvent::MouseMove, at + QPointF(35, 0));
    mouse(QEvent::MouseButtonRelease, at + QPointF(35, 0));
    const double moved = x->value();
    ASSERT_GT(moved, 0);
    EXPECT_NEAR(moved * 10, std::round(moved * 10), 0.001);
    button("Undo")->click();
    EXPECT_DOUBLE_EQ(x->value(), 0);
    EXPECT_FALSE(button("Undo")->isEnabled());
    at = arrow();
    ASSERT_FALSE(at.isNull());
    mouse(QEvent::MouseButtonPress, at);
    mouse(QEvent::MouseMove, at + QPointF(45, 0));
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(view, &escape);
    mouse(QEvent::MouseButtonRelease, at + QPointF(45, 0));
    EXPECT_TRUE(dialog.isVisible());
    EXPECT_DOUBLE_EQ(x->value(), 0);
    EXPECT_TRUE(button("Redo")->isEnabled());
    button("Redo")->click();
    auto* list = dialog.findChild<QListWidget*>("AssemblyParts");
    ASSERT_TRUE(list);
    QKeyEvent all(QEvent::KeyPress, Qt::Key_A, Qt::ControlModifier);
    QApplication::sendEvent(view, &all);
    ASSERT_EQ(list->selectedItems().size(), 2);
    EXPECT_FALSE(button("Drop")->isEnabled());
    const auto center = x->value();
    EXPECT_NEAR(center, moved / 2, 0.001);
    QApplication::processEvents();
    const auto groupSize = view->size();
    at = arrow();
    ASSERT_FALSE(at.isNull());
    mouse(QEvent::MouseButtonPress, at);
    ASSERT_EQ(view->size(), groupSize) << "The group drag changed the camera frame";
    mouse(QEvent::MouseMove, at + QPointF(30, 0));
    ASSERT_GT(x->value(), center);
    Key(view, Qt::Key_Escape);
    mouse(QEvent::MouseButtonRelease, at + QPointF(30, 0));
    EXPECT_DOUBLE_EQ(x->value(), center);
    EXPECT_EQ(list->selectedItems().size(), 2);
    at = arrow();
    ASSERT_FALSE(at.isNull());
    mouse(QEvent::MouseButtonPress, at);
    mouse(QEvent::MouseMove, at + QPointF(24, 0));
    mouse(QEvent::MouseButtonRelease, at + QPointF(44, 0));
    const double shift = x->value() - center;
    ASSERT_GT(shift, 0.1);
    button("Undo")->click();
    EXPECT_DOUBLE_EQ(x->value(), center);
    button("Redo")->click();
    Key(view, Qt::Key_Escape);
    ASSERT_EQ(list->selectedItems().size(), 1);
    QKeyEvent rotate(QEvent::KeyPress, Qt::Key_E, Qt::NoModifier);
    QApplication::sendEvent(view, &rotate);
    EXPECT_TRUE(button("ToolRotate")->isChecked());
    button("Save")->click();
    ASSERT_EQ(result.parts.size(), 2u);
    EXPECT_NEAR(result.parts[0].transform.position[0], moved + shift, 0.001);
    EXPECT_NEAR(result.parts[1].transform.position[0], shift, 0.001);
    EXPECT_DOUBLE_EQ(result.parts[1].transform.position[1], -2);
}

TEST_F(DrawingTest, AssemblyCameraKeepsPickingAndTopDragsStableWithoutEditingHistory)
{
    using namespace SagaEditor;
    const ManagedToolRuntime tools(ResolveEditorToolchain().managedRuntime);
    if (!tools.Inspect(ManagedToolId::Packager).diagnostics.empty())
        GTEST_SKIP() << "SagaPackager is not staged for this editor build.";
    DrawingDialog box(nullptr, "block", {}, false, save, DrawingDialog::Start::Box);
    Show(box);
    box.findChild<QPushButton*>("DrawingSave")->click();
    ASSERT_FALSE(saved.empty());
    DrawingAssembly draft, result;
    draft.name = "Pair";
    draft.rootId = "group";
    draft.sources[id] = saved;
    draft.parts = {{"Left", id, "left", {}}, {"Right", id, "right", {}}};
    draft.parts[0].transform.position = {-3, 0.123, 0};
    draft.parts[1].transform.position = {3, 0.123, 0};
    AssemblyDialog dialog(nullptr, draft, {}, {}, [&](const auto& d) { result = d; return std::string{}; });
    dialog.show();
    const auto button = [&](const QString& key) { return dialog.findChild<QPushButton*>("Assembly" + key); };
    auto* view = dialog.findChild<QWidget*>("AssemblyPreview");
    auto* list = dialog.findChild<QListWidget*>("AssemblyParts");
    ASSERT_TRUE(view && list && button("Focus") && button("Fit") && button("Top"));
    QElapsedTimer timer;
    timer.start();
    while (!button("Save")->isEnabled() && timer.elapsed() < 16000)
    {
        QApplication::processEvents();
        QThread::msleep(3);
    }
    ASSERT_TRUE(button("Save")->isEnabled());
    button("Top")->click();
    QApplication::processEvents();
    ASSERT_TRUE(button("Top")->isChecked());
    EXPECT_FALSE(button("ToolMove")->isEnabled());
    // The two-unit cubes span eight units. Their centers are 0.3225 of
    // the image width either side of the middle when fitted.
    const double side = std::min(view->width(), view->height());
    const QPointF anchor(view->width() / 2.0 + 0.3225 * side, view->height() / 2.0);
    QWheelEvent wheel(anchor, view->mapToGlobal(anchor), QPoint{}, QPoint(0, 480),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view, &wheel);
    Mouse(view, QEvent::MouseButtonPress, 0, 0, Qt::MiddleButton);
    Mouse(view, QEvent::MouseMove, -1.29, 0, Qt::MiddleButton);
    Key(view, Qt::Key_Escape);
    Mouse(view, QEvent::MouseButtonRelease, -1.29, 0, Qt::MiddleButton);
    Mouse(view, QEvent::MouseButtonPress, 1.29, 0);
    Mouse(view, QEvent::MouseButtonRelease, 1.29, 0);
    EXPECT_EQ(list->currentRow(), 1);
    list->setCurrentRow(0, QItemSelectionModel::ClearAndSelect);
    Mouse(view, QEvent::MouseButtonPress, 0, 0, Qt::MiddleButton);
    Mouse(view, QEvent::MouseButtonRelease, -1.29, 0, Qt::MiddleButton);
    Mouse(view, QEvent::MouseButtonPress, 0, 0);
    Mouse(view, QEvent::MouseButtonRelease, 0, 0);
    ASSERT_EQ(list->currentRow(), 1);
    Key(view, Qt::Key_F);
    list->setCurrentRow(0, QItemSelectionModel::ClearAndSelect);
    Mouse(view, QEvent::MouseButtonPress, 0, 0);
    Mouse(view, QEvent::MouseButtonRelease, 0, 0);
    ASSERT_EQ(list->currentRow(), 1) << "Selection changes do not reframe the view";
    Key(view, Qt::Key_Home);
    EXPECT_FALSE(button("Undo")->isEnabled());
    Mouse(view, QEvent::MouseButtonPress, -1.29, 0);
    Mouse(view, QEvent::MouseButtonRelease, -0.86, 0.43, Qt::LeftButton, Qt::ShiftModifier);
    ASSERT_EQ(list->currentRow(), 0);
    EXPECT_TRUE(button("Undo")->isEnabled());
    button("Undo")->click();
    EXPECT_FALSE(button("Undo")->isEnabled());
    button("Fit")->click();
    button("ThreeD")->click();
    EXPECT_TRUE(button("ToolMove")->isEnabled());
    ASSERT_TRUE(button("Redo")->isEnabled());
    button("Redo")->click();
    button("Save")->click();
    ASSERT_EQ(result.parts.size(), 2u);
    EXPECT_NEAR(result.parts[0].transform.position[0], -2, 0.001);
    EXPECT_DOUBLE_EQ(result.parts[0].transform.position[1], 0.123);
    EXPECT_NEAR(result.parts[0].transform.position[2], -1, 0.001);
    EXPECT_EQ(result.parts[1].transform.position, draft.parts[1].transform.position);
}

TEST_F(DrawingTest, AssemblyDropsTheSelectionOnceAndKeepsTheReferenceOutOfTheEdit)
{
    using namespace SagaEditor;
    const ManagedToolRuntime tools(ResolveEditorToolchain().managedRuntime);
    if (!tools.Inspect(ManagedToolId::Packager).diagnostics.empty())
        GTEST_SKIP() << "SagaPackager is not staged for this editor build.";
    DrawingDialog box(nullptr, "block", {}, false, save, DrawingDialog::Start::Box);
    Show(box);
    box.findChild<QPushButton*>("DrawingSave")->click();
    ASSERT_FALSE(saved.empty());
    DrawingAssembly draft, result;
    draft.name = "Bridge";
    draft.rootId = "group";
    draft.sources[id] = saved;
    draft.parts = {{"Foot", id, "foot", {}}, {"Overhang", id, "arm", {}}, {"Base", id, "base", {}}};
    draft.parts[0].transform.position[1] = 5;
    draft.parts[1].transform.position = {3, 6, 0};
    AssemblyDialog dialog(nullptr, draft, {}, {}, [&](const auto& d) { result = d; return std::string{}; });
    dialog.show();
    const auto button = [&](const QString& key) { return dialog.findChild<QPushButton*>("Assembly" + key); };
    auto* view = dialog.findChild<QWidget*>("AssemblyPreview");
    auto* list = dialog.findChild<QListWidget*>("AssemblyParts");
    auto* y = dialog.findChild<QDoubleSpinBox*>("AssemblyPositionY");
    auto* z = dialog.findChild<QDoubleSpinBox*>("AssemblyPositionZ");
    ASSERT_TRUE(view && list && y && z && button("Drop"));
    QElapsedTimer timer;
    timer.start();
    while (!button("Save")->isEnabled() && timer.elapsed() < 16000)
    {
        QApplication::processEvents();
        QThread::msleep(3);
    }
    ASSERT_TRUE(button("Save")->isEnabled());
    list->item(1)->setSelected(true);
    ASSERT_EQ(list->selectedItems().size(), 2);
    EXPECT_DOUBLE_EQ(y->value(), 5.5);
    button("AlignFront")->click();
    EXPECT_DOUBLE_EQ(z->value(), 2);
    button("Undo")->click();
    EXPECT_DOUBLE_EQ(z->value(), 0);
    z->setValue(4);
    button("Drop")->click(); // unsupported, no history entry
    EXPECT_DOUBLE_EQ(y->value(), 5.5);
    button("Undo")->click();
    EXPECT_DOUBLE_EQ(z->value(), 0);
    Key(view, Qt::Key_End);
    EXPECT_DOUBLE_EQ(y->value(), 2.5);
    button("Drop")->click(); // already touching
    button("Undo")->click();
    EXPECT_DOUBLE_EQ(y->value(), 5.5);
    EXPECT_FALSE(button("Undo")->isEnabled());
    EXPECT_EQ(list->selectedItems().size(), 2);
    button("Redo")->click();
    button("Save")->click();
    ASSERT_EQ(result.parts.size(), 3u);
    EXPECT_EQ(result.parts[0].entityId, "foot");
    EXPECT_DOUBLE_EQ(result.parts[0].transform.position[1], 2);
    EXPECT_DOUBLE_EQ(result.parts[1].transform.position[1], 3);
    EXPECT_DOUBLE_EQ(result.parts[1].transform.position[0], 3);
    EXPECT_EQ(result.parts[2].transform.position, draft.parts[2].transform.position);
}

TEST_F(DrawingTest, AssemblyAlignsTransformedBoundsAndGroupsAFrontDragIntoOneEdit)
{
    using namespace SagaEditor;
    const ManagedToolRuntime tools(ResolveEditorToolchain().managedRuntime);
    if (!tools.Inspect(ManagedToolId::Packager).diagnostics.empty())
        GTEST_SKIP() << "SagaPackager is not staged for this editor build.";
    DrawingDialog box(nullptr, "box", {}, false, save, DrawingDialog::Start::Box);
    box.show();
    box.findChild<QPushButton*>("DrawingSave")->click();
    ASSERT_FALSE(saved.empty());
    DrawingAssembly result;
    DrawingAssembly draft;
    draft.name = "Tower";
    int reads = 0;
    AssemblyDialog dialog(nullptr, draft, {id}, [&](const std::string&) { ++reads; return saved; },
        [&](const DrawingAssembly& group) { result = group; return std::string{}; });
    dialog.show();
    const auto button = [&](const QString& key) { return dialog.findChild<QPushButton*>("Assembly" + key); };
    const auto input = [&](const QString& key) { return dialog.findChild<QDoubleSpinBox*>("Assembly" + key); };
    auto* list = dialog.findChild<QListWidget*>("AssemblyParts");
    auto* preview = dialog.findChild<QWidget*>("AssemblyPreview");
    ASSERT_TRUE(list && preview && button("Add"));
    button("Add")->click();
    QElapsedTimer timer;
    timer.start();
    while (!button("Add")->isEnabled() && timer.elapsed() < 16000)
    {
        QApplication::processEvents();
        QThread::msleep(3);
    }
    ASSERT_EQ(list->count(), 1) << dialog.findChild<QLabel*>("AssemblyStatus")->text().toStdString();
    EXPECT_FALSE(button("Save")->isEnabled());
    button("Duplicate")->click();
    ASSERT_EQ(list->count(), 2);
    EXPECT_EQ(reads, 1);
    // The face editor starts with a two-unit cube. Its scaled Y axis
    // becomes the width after a quarter turn.
    input("ScaleY")->setValue(0.5);
    input("RotationZ")->setValue(90);
    button("AlignRight")->click();
    const auto x = input("PositionX")->value();
    EXPECT_NEAR(x, 1.5, 0.002);
    button("Remove")->click();
    EXPECT_FALSE(button("Save")->isEnabled());
    button("Undo")->click();
    ASSERT_EQ(list->count(), 2);
    button("Front")->click();
    QApplication::processEvents();
    (void)preview->grab();
    // The left part is wider. Pick it by its visible pixels, not the list.
    Mouse(preview, QEvent::MouseButtonPress, -0.65, 0, Qt::LeftButton, Qt::ControlModifier);
    Mouse(preview, QEvent::MouseButtonRelease, -0.65, 0, Qt::LeftButton, Qt::ControlModifier);
    ASSERT_EQ(list->selectedItems().size(), 2);
    const auto center = input("PositionX")->value();
    Mouse(preview, QEvent::MouseButtonPress, -0.65, 0);
    Mouse(preview, QEvent::MouseButtonRelease, -0.35, 0);
    EXPECT_GT(input("PositionX")->value(), center);
    button("Undo")->click();
    EXPECT_DOUBLE_EQ(input("PositionX")->value(), center);
    button("Duplicate")->click();
    ASSERT_EQ(list->count(), 4);
    ASSERT_EQ(list->selectedItems().size(), 2);
    EXPECT_NEAR(input("PositionX")->value(), center + 3.1, 0.001);
    button("Remove")->click();
    ASSERT_EQ(list->count(), 2);
    button("Undo")->click();
    ASSERT_EQ(list->selectedItems().size(), 2);
    button("Undo")->click();
    ASSERT_EQ(list->count(), 2);
    list->setFocus();
    Key(list, Qt::Key_Escape);
    ASSERT_TRUE(dialog.isVisible());
    EXPECT_EQ(list->selectedItems().size(), 1);
    Mouse(preview, QEvent::MouseButtonPress, -0.65, 0);
    Mouse(preview, QEvent::MouseMove, -0.45, 0);
    Mouse(preview, QEvent::MouseMove, -0.25, 0);
    Mouse(preview, QEvent::MouseButtonRelease, -0.25, 0);
    ASSERT_EQ(list->currentRow(), 0);
    const auto moved = input("PositionX")->value();
    EXPECT_GT(moved, 0.1);
    button("Undo")->click();
    EXPECT_NEAR(input("PositionX")->value(), 0, 0.001);
    button("Redo")->click();
    EXPECT_EQ(input("PositionX")->value(), moved);
    button("Save")->click();
    ASSERT_EQ(result.parts.size(), 2u);
    EXPECT_EQ(result.sources.at(id), saved);
    EXPECT_NEAR(result.parts[1].transform.position[0], x, 0.001);
}

} // namespace
