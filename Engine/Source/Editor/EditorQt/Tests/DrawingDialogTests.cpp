// SPDX-License-Identifier: MPL-2.0

#include "SagaEditorQt/Panels/DrawingDialog.h"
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

namespace
{
using SagaEditor::DrawingDialog;

void EnsureDrawingApplication()
{
    if (QCoreApplication::instance()) return;
    qputenv("QT_QPA_PLATFORM", "offscreen");
    static int argc = 1;
    static char name[] = "SagaDrawingTests";
    static char* argv[] = {name, nullptr};
    static QApplication app(argc, argv);
}

struct DrawingTest : testing::Test
{
    void SetUp() override { EnsureDrawingApplication(); }
    std::string saved, id, error;
    DrawingDialog::Save save = [this](const std::string& key, const std::string& bytes)
    {
        if (error.empty()) { saved = bytes; id = key; }
        return error;
    };

    QWidget* Show(DrawingDialog& dialog)
    {
        dialog.show();
        QApplication::processEvents();
        return dialog.findChild<QWidget*>("SagaDrawingSurface");
    }

    void Mouse(QWidget* surface, QEvent::Type type, double x, double y,
               Qt::MouseButton button = Qt::LeftButton, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        const auto scale = std::min(surface->width(), surface->height()) / 4.0;
        const QPointF at(surface->width() / 2.0 + x * scale, surface->height() / 2.0 - y * scale);
        QMouseEvent event(type, at, surface->mapToGlobal(at),
            type == QEvent::MouseMove ? Qt::NoButton : button,
            type == QEvent::MouseButtonRelease ? Qt::NoButton : button, modifiers);
        QApplication::sendEvent(surface, &event);
    }

    void Key(QWidget* surface, int key, QEvent::Type type = QEvent::KeyPress)
    {
        QKeyEvent event(type, key, Qt::NoModifier);
        QApplication::sendEvent(surface, &event);
    }

    void Point(QWidget* surface, double x, double y)
    {
        Mouse(surface, QEvent::MouseButtonPress, x, y);
        Mouse(surface, QEvent::MouseButtonRelease, x, y);
    }

    void Drag(QWidget* surface, double x, double y, double toX, double toY)
    {
        Mouse(surface, QEvent::MouseButtonPress, x, y);
        Mouse(surface, QEvent::MouseMove, toX, toY);
        Mouse(surface, QEvent::MouseButtonRelease, toX, toY);
    }

    QJsonObject Model() const { return QJsonDocument::fromJson(QByteArray::fromStdString(saved)).object(); }
    QJsonArray Points() const
    {
        return Model()["geometry"].toObject()["profile"].toObject()["points"].toArray();
    }
};

TEST_F(DrawingTest, ClosedShapeSavesColorAndReopensWithStablePointIds)
{
    DrawingDialog dialog(nullptr, "shield", {}, false, save);
    auto* surface = Show(dialog);
    ASSERT_NE(surface, nullptr);
    auto* commit = dialog.findChild<QPushButton*>("DrawingSave");
    EXPECT_FALSE(commit->isEnabled());
    Point(surface, -1, 1);
    Point(surface, 1, 1);
    Point(surface, 0, -1);
    EXPECT_FALSE(commit->isEnabled());
    Point(surface, -1, 1);
    dialog.findChild<QToolButton*>("DrawingFill1")->click();
    ASSERT_TRUE(commit->isEnabled());
    commit->click();
    EXPECT_EQ(dialog.result(), QDialog::Accepted);
    EXPECT_EQ(id, "drawing.shield");
    EXPECT_EQ(Model()["assetId"].toString(), "drawing.shield");
    EXPECT_NEAR(Model()["material"].toObject()["baseColor"].toArray()[1].toDouble(), 133.0/255, 0.0001);
    const auto before = Points();
    ASSERT_EQ(before.size(), 3);

    DrawingDialog edit(nullptr, "shield", saved, false, save);
    auto* canvas = Show(edit);
    ASSERT_NE(canvas, nullptr);
    EXPECT_TRUE(edit.findChild<QLineEdit*>("DrawingName")->isReadOnly());
    Mouse(canvas, QEvent::MouseButtonPress, 0, -1);
    Mouse(canvas, QEvent::MouseMove, 0.3, -1);
    Mouse(canvas, QEvent::MouseMove, 0.5, -1);
    Mouse(canvas, QEvent::MouseButtonRelease, 0.5, -1);
    edit.findChild<QPushButton*>("DrawingUndo")->click();
    EXPECT_FALSE(edit.findChild<QPushButton*>("DrawingUndo")->isEnabled());
    edit.findChild<QPushButton*>("DrawingRedo")->click();
    edit.findChild<QPushButton*>("DrawingSave")->click();
    EXPECT_EQ(Points()[2].toObject()["id"], before[2].toObject()["id"]);
    EXPECT_EQ(Points()[2].toObject()["position"].toArray()[0].toDouble(), 0.5);
}

TEST_F(DrawingTest, CrossingCanBeRepairedAndFailedSaveKeepsTheDraft)
{
    DrawingDialog dialog(nullptr, "shield", {}, false, save);
    auto* surface = Show(dialog);
    ASSERT_NE(surface, nullptr);
    Point(surface, -1, 1);
    Point(surface, 1, -1);
    Point(surface, 1, 1);
    Point(surface, -1, -1);
    dialog.findChild<QPushButton*>("DrawingClose")->click();
    auto* commit = dialog.findChild<QPushButton*>("DrawingSave");
    EXPECT_FALSE(commit->isEnabled());
    EXPECT_TRUE(dialog.findChild<QLabel*>("DrawingStatus")->text().contains("cross"));
    Point(surface, 1, 1);
    dialog.findChild<QPushButton*>("DrawingDelete")->click();
    ASSERT_TRUE(commit->isEnabled());
    error = "A drawing with this name already exists.";
    commit->click();
    EXPECT_TRUE(saved.empty());
    EXPECT_TRUE(dialog.isVisible());
    EXPECT_EQ(dialog.findChild<QLabel*>("DrawingStatus")->text().toStdString(), error);
    error.clear();
    auto* name = dialog.findChild<QLineEdit*>("DrawingName");
    name->setText("../other");
    EXPECT_FALSE(commit->isEnabled());
    name->setText("shield-2");
    commit->click();
    EXPECT_EQ(id, "drawing.shield-2");
    EXPECT_EQ(Points().size(), 3);
}

TEST_F(DrawingTest, OnlyCrossingEdgesAreHighlightedAndUndoRestoresTheWarning)
{
    DrawingDialog dialog(nullptr, "shield", {}, false, save);
    auto* surface = Show(dialog);
    ASSERT_NE(surface, nullptr);
    Point(surface, -1, 1);
    Point(surface, 1, -1);
    Point(surface, 1, 1);
    Point(surface, -1, -1);
    dialog.findChild<QPushButton*>("DrawingClose")->click();
    auto* commit = dialog.findChild<QPushButton*>("DrawingSave");
    const auto image = surface->grab().toImage();
    const auto scale = std::min(image.width(), image.height()) / 4.0;
    const auto warningAt = [&](double x, double y)
    {
        const int px = qRound(image.width()/2.0 + x*scale);
        const int py = qRound(image.height()/2.0 - y*scale);
        for (int row = py-2; row <= py+2; ++row)
            for (int col = px-2; col <= px+2; ++col)
            {
                const auto color = image.pixelColor(col, row);
                if (color.red() > color.green() + 60) return true;
            }
        return false;
    };
    EXPECT_TRUE(warningAt(-0.5, 0.5));
    EXPECT_TRUE(warningAt(0.5, 0.5));
    EXPECT_FALSE(warningAt(-1, 0));
    EXPECT_FALSE(warningAt(1, 0));
    EXPECT_FALSE(commit->isEnabled());
    Drag(surface, 1, 1, 0, -1.5);
    EXPECT_TRUE(commit->isEnabled());
    dialog.findChild<QPushButton*>("DrawingUndo")->click();
    EXPECT_FALSE(commit->isEnabled());
    dialog.findChild<QPushButton*>("DrawingRedo")->click();
    ASSERT_TRUE(commit->isEnabled());
    commit->click();
    const auto repaired = Points();
    ASSERT_EQ(repaired.size(), 4);
    DrawingDialog edit(nullptr, "shield", saved, false, save);
    ASSERT_NE(Show(edit), nullptr);
    auto* again = edit.findChild<QPushButton*>("DrawingSave");
    ASSERT_TRUE(again->isEnabled());
    again->click();
    EXPECT_EQ(Points(), repaired);
}

TEST_F(DrawingTest, APointCanBeRecoveredEvenWhenItSitsOnAnotherPoint)
{
    DrawingDialog dialog(nullptr, "flag", {}, false, save);
    auto* surface = Show(dialog);
    ASSERT_NE(surface, nullptr);
    Point(surface, -1, 1);
    Point(surface, 1, 1);
    Point(surface, 0, -1);
    dialog.findChild<QPushButton*>("DrawingClose")->click();
    auto* commit = dialog.findChild<QPushButton*>("DrawingSave");
    Drag(surface, 1, 1, -1, 1);
    EXPECT_FALSE(commit->isEnabled());
    EXPECT_TRUE(dialog.findChild<QLabel*>("DrawingStatus")->text().contains("overlap"));
    Point(surface, -1, 1);
    Drag(surface, -1, 1, 0.5, 1);
    ASSERT_TRUE(commit->isEnabled());
    commit->click();
    ASSERT_EQ(Points().size(), 3);
    EXPECT_EQ(Points()[0].toObject()["position"].toArray()[0].toDouble(), -1);
    EXPECT_EQ(Points()[1].toObject()["position"].toArray()[0].toDouble(), 0.5);
}

TEST_F(DrawingTest, ClosestCornerWinsEvenWhenAnEarlierPointIsInReach)
{
    DrawingDialog dialog(nullptr, "flag", {}, false, save);
    auto* surface = Show(dialog);
    ASSERT_NE(surface, nullptr);
    auto* snap = dialog.findChild<QCheckBox*>("DrawingSnap");
    ASSERT_NE(snap, nullptr);
    snap->setChecked(false);
    Point(surface, -1, 1);
    Point(surface, 1, 1);
    Point(surface, 0, -1);
    dialog.findChild<QPushButton*>("DrawingClose")->click();
    const double near = -1 + 16.0 / std::min(surface->width(), surface->height());
    Drag(surface, 1, 1, near, 1);
    Drag(surface, near, 1, 0.5, 1);
    dialog.findChild<QPushButton*>("DrawingSave")->click();
    ASSERT_EQ(Points().size(), 3);
    EXPECT_EQ(Points()[0].toObject()["position"].toArray()[0].toDouble(), -1);
    EXPECT_EQ(Points()[1].toObject()["position"].toArray()[0].toDouble(), 0.5);
}

TEST_F(DrawingTest, CopyGetsANewAssetIdAndAnInsertedPoint)
{
    DrawingDialog dialog(nullptr, "flag", {}, false, save);
    auto* surface = Show(dialog);
    ASSERT_NE(surface, nullptr);
    Point(surface, -1, 1);
    Point(surface, 1, 1);
    Point(surface, 0, -1);
    dialog.findChild<QPushButton*>("DrawingClose")->click();
    dialog.findChild<QPushButton*>("DrawingSave")->click();
    const auto before = Points();
    ASSERT_EQ(before.size(), 3);
    DrawingDialog copy(nullptr, "flag-copy", saved, true, save);
    auto* canvas = Show(copy);
    ASSERT_NE(canvas, nullptr);
    Point(canvas, 0, 1);
    copy.findChild<QPushButton*>("DrawingSave")->click();
    EXPECT_EQ(id, "drawing.flag-copy");
    EXPECT_EQ(Model()["assetId"].toString(), "drawing.flag-copy");
    ASSERT_EQ(Points().size(), 4);
    EXPECT_EQ(Points()[2], before[1]);
    EXPECT_NE(Points()[1].toObject()["id"], before[1].toObject()["id"]);
}

TEST_F(DrawingTest, ThicknessDragIsOneEditAndFlatRestoresTheOriginalProfile)
{
    DrawingDialog dialog(nullptr, "arrow", {}, false, save);
    auto* surface = Show(dialog);
    ASSERT_NE(surface, nullptr);
    auto* handle = dialog.findChild<QSlider*>("DrawingThicknessHandle");
    auto* number = dialog.findChild<QDoubleSpinBox*>("DrawingThickness");
    auto* commit = dialog.findChild<QPushButton*>("DrawingSave");
    EXPECT_FALSE(handle->isEnabled());
    Point(surface, -1, 1);
    Point(surface, 1, 1);
    Point(surface, 0, -1);
    Point(surface, -1, 1);
    ASSERT_TRUE(handle->isEnabled());
    handle->setSliderDown(true);
    handle->setValue(22);
    handle->setValue(40);
    EXPECT_FALSE(commit->isEnabled());
    handle->setSliderDown(false);
    EXPECT_DOUBLE_EQ(number->value(), 0.4);
    dialog.findChild<QPushButton*>("DrawingUndo")->click();
    EXPECT_EQ(number->value(), 0);
    dialog.findChild<QPushButton*>("DrawingRedo")->click();
    EXPECT_EQ(handle->value(), 40);
    handle->setSliderDown(true);
    handle->setValue(87);
    dialog.reject();
    EXPECT_TRUE(dialog.isVisible());
    EXPECT_FALSE(handle->isSliderDown());
    EXPECT_DOUBLE_EQ(number->value(), 0.4);
    commit->click();
    ASSERT_DOUBLE_EQ(Model()["geometry"].toObject()["profile"].toObject()["thickness"].toDouble(), 0.4);
    const auto before = Points();

    DrawingDialog edit(nullptr, "arrow", saved, false, save);
    ASSERT_NE(Show(edit), nullptr);
    EXPECT_EQ(edit.findChild<QSlider*>("DrawingThicknessHandle")->value(), 40);
    edit.findChild<QPushButton*>("DrawingFlat")->click();
    edit.findChild<QPushButton*>("DrawingSave")->click();
    EXPECT_FALSE(Model()["geometry"].toObject()["profile"].toObject().contains("thickness"));
    EXPECT_EQ(Points(), before);
}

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

struct PaintTest : DrawingTest
{
    DrawingDialog* window = nullptr;
    QWidget* paper = nullptr;

    void Open(DrawingDialog& d)
    {
        window = &d;
        d.show();
        QApplication::processEvents();
        EXPECT_TRUE(d.isMaximized());
        d.showNormal();
        d.resize(960,600);
        QApplication::processEvents();
        paper = d.findChild<QWidget*>("PaintPaper");
        ASSERT_NE(paper,nullptr);
        EXPECT_EQ(d.findChild<QWidget*>("CanvasInspector"),nullptr);
    }
    QAbstractButton* Button(const char* name)
    {
        auto* b = window->findChild<QAbstractButton*>(name);
        EXPECT_NE(b,nullptr) << name;
        return b;
    }
    void Click(const char* name)
    {
        auto* b = Button(name);
        ASSERT_TRUE(b && b->isEnabled()) << name;
        b->click();
        QApplication::processEvents();
    }
    void Send(QEvent::Type type, QPoint p, Qt::KeyboardModifiers mods = Qt::NoModifier)
    {
        const double s = std::min((paper->width()-36.)/480,(paper->height()-36.)/360);
        const auto at = QRectF(paper->rect()).center()+s*(QPointF(p)-QPointF(240,180));
        QMouseEvent event(type,at,paper->mapToGlobal(at),
                          type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,mods);
        QApplication::sendEvent(paper,&event);
    }
    void Draw(QPolygon pts, Qt::KeyboardModifiers mods = Qt::NoModifier)
    {
        Send(QEvent::MouseButtonPress,pts.first(),mods);
        for (auto p : pts) Send(QEvent::MouseMove,p,mods);
        Send(QEvent::MouseButtonRelease,pts.last(),mods);
    }
    QJsonArray Shapes() const { return Model()["geometry"].toObject()["paint"].toObject()["shapes"].toArray(); }
    QJsonArray Pos(int i) const { return Shapes().at(i).toObject()["points"].toArray(); }
};

TEST_F(PaintTest, TwoEyesAndAnOpenSmileStayIndependentAfterReopening)
{
    DrawingDialog d(nullptr,"face",{},false,save,DrawingDialog::Start::Paint);
    ASSERT_NO_FATAL_FAILURE(Open(d));
    EXPECT_TRUE(Button("PaintBrush")->isChecked());
    EXPECT_FALSE(Button("DrawingSave")->isEnabled());
    Click("PaintCircle");
    Draw({{150,115}});
    Draw({{300,115}});
    EXPECT_TRUE(Button("PaintCircle")->isChecked());
    Click("PaintBrush");
    Draw({{180,210},{190,222},{220,240},{250,238},{280,215}});
    Click("DrawingSave");
    ASSERT_EQ(Shapes().size(),3);
    EXPECT_EQ(Pos(2).size(),5);
    EXPECT_EQ(Model()["material"].toObject()["surface"].toString(),"sprite");
    EXPECT_FALSE(Model()["material"].toObject().contains("albedo"));
    const auto eyes = Shapes();

    DrawingDialog opened(nullptr,"face",saved,false,save);
    ASSERT_NO_FATAL_FAILURE(Open(opened));
    Click("PaintSelect");
    Draw({{150,115},{160,125}});
    Click("Paint#f04c61");
    Click("DrawingSave");
    ASSERT_EQ(Shapes().size(),3);
    EXPECT_EQ(Pos(0).at(0).toArray(),(QJsonArray{146,111}));
    EXPECT_EQ(Shapes()[0].toObject()["color"].toInt(),0xf04c61);
    EXPECT_EQ(Shapes()[1],eyes[1]);
    EXPECT_EQ(Shapes()[2],eyes[2]);
}

TEST_F(PaintTest, DuplicateMovesAnEyeAndItsHighlightAsOneUndoableEdit)
{
    DrawingDialog d(nullptr,"eye",{},false,save,DrawingDialog::Start::Paint);
    ASSERT_NO_FATAL_FAILURE(Open(d));
    Click("PaintCircle");
    Draw({{100,100},{160,160}});
    Click("Paint#ffffff");
    Draw({{112,112},{126,126}});
    Click("PaintSelect");
    Draw({{135,135}});
    Draw({{118,118}},Qt::ShiftModifier);
    Click("PaintDuplicate");
    Draw({{145,145},{245,145}});
    Click("DrawingUndo");
    Click("DrawingRedo");
    Click("DrawingSave");
    ASSERT_EQ(Shapes().size(),4);
    EXPECT_EQ(Pos(0).at(0).toArray(),(QJsonArray{100,100}));
    EXPECT_EQ(Pos(2).at(0).toArray(),(QJsonArray{210,110}));
    EXPECT_EQ(Pos(3).at(0).toArray(),(QJsonArray{222,122}));
    EXPECT_EQ(Shapes()[3].toObject()["color"].toInt(),0xffffff);
}

TEST_F(PaintTest, StampConstrainResizeStackBoxSelectAndCancel)
{
    DrawingDialog d(nullptr,"pair",{},false,save,DrawingDialog::Start::Paint);
    ASSERT_NO_FATAL_FAILURE(Open(d));
    Click("PaintSquare");
    Draw({{20,30},{50,90}},Qt::ShiftModifier);
    Click("PaintSelect");
    Draw({{80,90},{90,110}});
    Click("PaintLine");
    Draw({{45,60},{200,64}},Qt::ShiftModifier);
    Click("PaintFill");
    Click("Paint#18bc99");
    Draw({{150,60}});
    Click("PaintSelect");
    Draw({{150,60}});
    Click("PaintLower");
    Draw({{5,5},{240,145}});
    Click("PaintDuplicate");
    Click("PaintDelete");
    Click("PaintBrush");
    Send(QEvent::MouseButtonPress,{45,80});
    Send(QEvent::MouseMove,{180,215});
    EXPECT_FALSE(Button("DrawingSave")->isEnabled());
    Key(paper,Qt::Key_Escape);
    EXPECT_TRUE(d.isVisible());
    Click("DrawingSave");
    ASSERT_EQ(Shapes().size(),2);
    EXPECT_EQ(Shapes()[0].toObject()["color"].toInt(),0x18bc99);
    EXPECT_EQ(Pos(0).at(1).toArray(),(QJsonArray{200,60}));
    EXPECT_EQ(Pos(1).at(1).toArray(),(QJsonArray{90,110}));
}

TEST_F(PaintTest, AReadOnlySourceKeepsItsAttributionAndAFailedSaveKeepsTheDraft)
{
    DrawingDialog d(nullptr,"original",{},false,save,DrawingDialog::Start::Paint);
    ASSERT_NO_FATAL_FAILURE(Open(d));
    Draw({{0,0},{480,360}});
    error = "File changed";
    Click("DrawingSave");
    EXPECT_TRUE(d.isVisible());
    EXPECT_TRUE(saved.empty());
    error.clear();
    Click("DrawingSave");
    auto model = Model();
    const QJsonObject author{{"author","Artist"},{"license","CC0-1.0"},{"origin","Imported"}};
    model["provenance"] = author;
    DrawingDialog copy(nullptr,"copy",QJsonDocument(model).toJson().toStdString(),true,save);
    ASSERT_NO_FATAL_FAILURE(Open(copy));
    Click("DrawingSave");
    EXPECT_EQ(id,"drawing.copy");
    EXPECT_EQ(Model()["provenance"],author);
    EXPECT_EQ(Model()["geometry"],model["geometry"]);
    model["geometry"] = QJsonObject{{"paint",QJsonObject{{"shapes",QJsonArray{42}}}}};
    DrawingDialog broken(nullptr,"bad",QJsonDocument(model).toJson().toStdString(),false,save);
    EXPECT_EQ(broken.findChild<QWidget*>("PaintPaper"),nullptr);
    EXPECT_EQ(broken.findChild<QPushButton*>("DrawingSave"),nullptr);
}

TEST_F(PaintTest, PullingALineEndpointAndShowingTransparencyLeavesNoExtraMarks)
{
    DrawingDialog d(nullptr,"line",{},false,save,DrawingDialog::Start::Paint);
    ASSERT_NO_FATAL_FAILURE(Open(d));
    Click("PaintTransparency");
    EXPECT_FALSE(Button("DrawingUndo")->isEnabled());
    Click("PaintLine");
    Draw({{45,50},{150,50}});
    Click("PaintSelect");
    Draw({{90,50}});
    Draw({{150,50},{160,100}});
    Click("PaintTransparency");
    Click("DrawingSave");
    ASSERT_EQ(Shapes().size(),1);
    EXPECT_EQ(Pos(0),(QJsonArray{QJsonArray{45,50},QJsonArray{160,100}}));
}

TEST_F(PaintTest, ScenePreviewTracksOnlyTheDraftAndCollapsesOnSmallScreens)
{
    using namespace SagaEditor;
    SceneEntityReadModel target;
    target.entityId = "sign";
    target.transform = SceneTransformReadModel{};
    target.transform->position = {7,2,1};
    SceneEntityReadModel board;
    board.entityId = "board";
    board.transform = SceneTransformReadModel{};
    board.transform->position = {7,2,0};
    board.transform->scale = {4,3,1};
    board.components.push_back({"MeshRenderer",R"({"meshAssetId":"saga.primitive.cube.mesh"})"});
    auto unrelated = board;
    unrelated.entityId = "elsewhere";
    unrelated.parentEntityId = "other";
    unrelated.transform->position[2] = 2;
    PictureMeshes meshes(nullptr,{},{});
    auto context = Canvas::PaintPreview::Capture(target,{target,board,unrelated},meshes);
    ASSERT_TRUE(context.placed);
    ASSERT_FALSE(context.behind.isNull());
    EXPECT_TRUE(context.inFront.isNull());
    EXPECT_EQ(context.placement.map(QPoint(240,180)),QPoint(132,132));
    EXPECT_NE(context.behind.pixelColor(132,132).alpha(),0);
    context.scene = "Park";
    DrawingDialog first(nullptr,"star",{},false,save,DrawingDialog::Start::Paint);
    ASSERT_NO_FATAL_FAILURE(Open(first));
    Click("PaintSquare");
    Draw({{145,100},{335,260}});
    Click("DrawingSave");
    const auto source = saved;
    saved.clear();
    DrawingDialog d(nullptr,"star-copy",source,true,save,DrawingDialog::Start::Drawing,"Left sign",context);
    ASSERT_NO_FATAL_FAILURE(Open(d));
    auto* thumb = d.findChild<QWidget*>("PaintPreview");
    ASSERT_TRUE(thumb);
    EXPECT_FALSE(thumb->isVisible());
    d.resize(1200,780);
    QApplication::processEvents();
    ASSERT_TRUE(thumb->isVisible());
    EXPECT_EQ(Button("DrawingSave")->text(),"Apply to Left sign");
    EXPECT_FALSE(Button("DrawingSave")->isEnabled());
    const auto before = thumb->grab().toImage();
    Click("PaintSelect");
    Draw({{240,180}});
    Click("Paint#f04c61");
    EXPECT_TRUE(Button("DrawingSave")->isEnabled());
    const auto after = thumb->grab().toImage();
    EXPECT_NE(before,after);
    Click("DrawingUndo");
    EXPECT_EQ(thumb->grab().toImage(),before);
    EXPECT_FALSE(Button("DrawingSave")->isEnabled());
    Click("DrawingRedo");
    EXPECT_EQ(thumb->grab().toImage(),after);
    EXPECT_TRUE(saved.empty());
    Click("DrawingSave");
    EXPECT_EQ(id,"drawing.star-copy");
    EXPECT_EQ(Shapes().at(0).toObject()["color"].toInt(),0xf04c61);
}

TEST_F(PaintTest, ClearTexelsExposeTheLayerBelowForRenderingAndPicking)
{
    using namespace SagaEditor;
    PictureMesh face;
    face.vertices = {{{-1,-1,0,0,0,1,0,0}},{{1,-1,0,0,0,1,1,0}},
                     {{1,1,0,0,0,1,1,1}},{{-1,1,0,0,0,1,0,1}}};
    face.indices = {0,1,2,0,2,3};
    auto front = face;
    front.texture = {1,1,{0,0,0,0}};
    PictureView view{48,0,0,false};
    view.flatLayers = true;
    PicturePicking picking;
    const auto empty = RenderPicture({PictureObject{&front}},view,&picking);
    ASSERT_EQ(empty.rgba8.size(),48u*48u*4u);
    EXPECT_EQ(empty.rgba8[(24*48+24)*4+3],0);
    EXPECT_EQ(picking.hits[24*48+24].object,-1);
    const auto both = RenderPicture({PictureObject{&front},PictureObject{&face}},view,&picking);
    ASSERT_EQ(both.rgba8.size(),48u*48u*4u);
    EXPECT_EQ(both.rgba8[(24*48+24)*4+3],255);
    EXPECT_EQ(picking.hits[24*48+24].object,1);
}

TEST_F(PaintTest, BrushAndEraserCompileThroughTheKitPreview)
{
    using namespace SagaEditor;
    const ManagedToolRuntime tools(ResolveEditorToolchain().managedRuntime);
    if (!tools.Inspect(ManagedToolId::Packager).diagnostics.empty())
        GTEST_SKIP() << "SagaPackager is not staged for this editor build.";
    DrawingDialog d(nullptr,"dot",{},false,save,DrawingDialog::Start::Paint);
    ASSERT_NO_FATAL_FAILURE(Open(d));
    Draw({{120,120},{240,120}});
    Click("PaintEraser");
    Draw({{180,100},{180,140}});
    Click("DrawingSave");
    const auto result = CompileDrawingMeshes({{id,saved}},std::make_shared<std::atomic_bool>(false));
    ASSERT_TRUE(result.meshes.contains(id)) << result.error.toStdString();
    const auto& tex = result.meshes.at(id)->texture;
    ASSERT_EQ(tex.rgba8.size(),960u*720u*4u);
    const auto alpha = [&](int x) { return tex.rgba8[(960*240 + 2*x)*4+3]; };
    EXPECT_EQ(alpha(140),255);
    EXPECT_EQ(alpha(180),0);
    EXPECT_EQ(alpha(200),255);
}

TEST_F(DrawingTest, UnsupportedSourcesAreNeverFlattened)
{
    DrawingDialog dialog(nullptr, "foreign", R"({"geometry":{"vertices":[]}})", false, save);
    EXPECT_EQ(Show(dialog), nullptr);
    EXPECT_EQ(dialog.findChild<QPushButton*>("DrawingSave"), nullptr);
    dialog.findChild<QPushButton*>("DrawingBack")->click();
    EXPECT_EQ(dialog.result(), QDialog::Rejected);
    EXPECT_TRUE(saved.empty());
}
} // namespace
