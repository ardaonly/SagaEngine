// SPDX-License-Identifier: MPL-2.0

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

} // namespace
