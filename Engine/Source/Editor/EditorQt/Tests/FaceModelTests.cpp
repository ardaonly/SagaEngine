// SPDX-License-Identifier: MPL-2.0
#include "SagaEditorQt/Panels/DrawingDialog.h"
#include "SagaEditorQt/Panels/FaceModel.h"
#include "SagaEditor/Kit/PartPicture.h"

#include <gtest/gtest.h>

#include <QApplication>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QSpinBox>
#include <QToolButton>

#include <algorithm>
#include <cmath>

namespace
{
using SagaEditor::DrawingDialog;

class FaceModelTest : public testing::Test
{
protected:
    std::string id, saved, problem;
    DrawingDialog::Save save = [this](const std::string& key, const std::string& bytes)
    {
        if (problem.empty()) { id = key; saved = bytes; }
        return problem;
    };

    void SetUp() override
    {
        if (QCoreApplication::instance()) return;
        qputenv("QT_QPA_PLATFORM","offscreen");
        static int argc = 1;
        static char name[] = "SagaFaceModelTests";
        static char* argv[] = {name, nullptr};
        static QApplication app(argc,argv);
    }

    QPushButton* Button(QWidget& dialog, const char* name)
    {
        return dialog.findChild<QPushButton*>(name);
    }

    QWidget* Open(DrawingDialog& dialog, bool create = true)
    {
        dialog.show();
        QApplication::processEvents();
        if (create) Button(dialog,"DrawingModel3D")->click();
        QApplication::processEvents();
        return dialog.findChild<QWidget*>("FaceViewport");
    }

    void Mouse(QWidget& v, QEvent::Type type, QPointF at, Qt::MouseButton button = Qt::LeftButton)
    {
        QMouseEvent event(type, at, v.mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : button,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : button, Qt::NoModifier);
        QApplication::sendEvent(&v,&event);
    }

    void Click(QWidget& v, QPointF at)
    {
        Mouse(v,QEvent::MouseButtonPress,at);
        Mouse(v,QEvent::MouseButtonRelease,at);
    }

    void Orbit(QWidget& view, double dx, double dy)
    {
        const QPointF start(85,110);
        const QPointF end = start+QPointF(dx,dy);
        Mouse(view,QEvent::MouseButtonPress,start,Qt::RightButton);
        Mouse(view,QEvent::MouseMove,end,Qt::RightButton);
        Mouse(view,QEvent::MouseButtonRelease,end,Qt::RightButton);
    }

    auto FrontView(QWidget& dialog, QWidget& view, double top = 1.0)
    {
        QApplication::processEvents();
        Orbit(view,0.61/0.009,-0.46/0.009);
        Button(dialog,"FaceFrame")->click();
        const auto center = QPointF(view.width()*0.5,view.height()*0.5);
        const double scale = std::min(view.width(),view.height())*0.215*3.55/(top+1);
        return [=](double x,double y) { return center + QPointF(x,(top-1)*0.5-y)*scale; };
    }

    QJsonObject Model() const { return QJsonDocument::fromJson(QByteArray::fromStdString(saved)).object(); }
    QJsonObject Geometry() const { return Model()["geometry"].toObject()["quadMesh"].toObject(); }
};

TEST_F(FaceModelTest, RoundShapesReopenAsClosedEditableSolidsMatchingTheirPreview)
{
    using namespace SagaEditor;
    using Primitive = FaceModel::Primitive;
    for (const auto kind : {Primitive::Sphere, Primitive::Cylinder})
    {
        PictureMesh picture;
        const auto bytes = FaceModel::MakePrimitive(kind, "drawing.round", QColor("#ff8b32"), picture);
        FaceModel reopened(nullptr, bytes);
        ASSERT_TRUE(reopened.Supported());
        EXPECT_FALSE(reopened.Dirty());
        const auto source = QJsonDocument::fromJson(QByteArray::fromStdString(bytes)).object();
        const auto data = source["geometry"].toObject()["quadMesh"].toObject();
        const auto points = data["vertices"].toArray(), faces = data["faces"].toArray();
        ASSERT_EQ(points.size(), faces.size() + 2);
        ASSERT_LE(faces.size(), 512);
        ASSERT_EQ(picture.vertices.size(), std::size_t(faces.size()) * 4);
        ASSERT_EQ(picture.indices.size(), std::size_t(faces.size()) * 6);
        const auto bounds = MeasurePicture(PictureObject{&picture});
        ASSERT_TRUE(bounds);
        for (int i = 0; i < 3; ++i)
        {
            EXPECT_NEAR(bounds->low[i], -1, 1e-5);
            EXPECT_NEAR(bounds->high[i], 1, 1e-5);
        }
        for (const auto& v : picture.vertices)
        {
            const auto radial = std::hypot(v[0],v[2]);
            if (kind == Primitive::Sphere) { EXPECT_NEAR(std::hypot(radial,v[1]), 1, 0.006); }
            else
            {
                EXPECT_NEAR(std::abs(v[1]), 1, 1e-6);
                EXPECT_TRUE(radial == 0 || std::abs(radial - 1) < 1e-5);
            }
            EXPECT_GT(v[0]*v[3] + v[1]*v[4] + v[2]*v[5], 0);
        }
        const auto savedAgain = QJsonDocument::fromJson(QByteArray::fromStdString(reopened.Source("drawing.round")));
        EXPECT_EQ(savedAgain.object()["geometry"].toObject()["quadMesh"].toObject(), data);
    }
}

TEST_F(FaceModelTest, InsetPullAndTaperKeepTheNewFacesAcrossSaveReopenAndCopy)
{
    DrawingDialog dialog(nullptr,"tower",{},false,save);
    auto* v = Open(dialog);
    ASSERT_TRUE(v && v->isVisible());
    EXPECT_FALSE(dialog.findChild<QWidget*>("SagaDrawingSurface")->isVisible());
    EXPECT_FALSE(Button(dialog,"DrawingUndo")->isEnabled());
    Button(dialog,"FaceInset")->click();
    dialog.findChild<QSpinBox*>("FacePercent")->setValue(75);
    Button(dialog,"FaceApply")->click();
    EXPECT_FALSE(Button(dialog,"DrawingModel3D")->isEnabled());
    Button(dialog,"FacePull")->click();
    dialog.findChild<QDoubleSpinBox*>("FaceDistance")->setValue(1.0);
    Button(dialog,"FaceApply")->click();
    Button(dialog,"FaceTaper")->click();
    dialog.findChild<QSpinBox*>("FacePercent")->setValue(50);
    Button(dialog,"FaceApply")->click();
    Button(dialog,"DrawingUndo")->click();
    Button(dialog,"DrawingRedo")->click();
    problem = "Save failed";
    Button(dialog,"DrawingSave")->click();
    EXPECT_TRUE(dialog.isVisible());
    EXPECT_TRUE(saved.empty());
    problem.clear();
    Button(dialog,"DrawingSave")->click();
    ASSERT_EQ(id,"drawing.tower");
    const auto geometry = Geometry();
    ASSERT_EQ(geometry["faces"].toArray().size(),18);
    auto points = geometry["vertices"].toArray();
    ASSERT_EQ(points.size(),20);
    EXPECT_DOUBLE_EQ(points[16].toArray()[1].toDouble(),3.0);
    EXPECT_DOUBLE_EQ(points[16].toArray()[0].toDouble(),-0.375);

    DrawingDialog edit(nullptr,"tower",saved,false,save);
    ASSERT_TRUE(Open(edit,false)->isVisible());
    EXPECT_TRUE(edit.findChild<QLineEdit*>("DrawingName")->isReadOnly());
    Button(edit,"DrawingSave")->click();
    EXPECT_EQ(geometry,Geometry());

    DrawingDialog copy(nullptr,"tower-copy",saved,true,save);
    ASSERT_TRUE(Open(copy,false)->isVisible());
    Button(copy,"FaceApply")->click();
    Button(copy,"DrawingSave")->click();
    EXPECT_EQ(id,"drawing.tower-copy");
    EXPECT_EQ(Geometry()["faces"].toArray().size(),22);
    EXPECT_EQ(Model()["assetId"].toString(),"drawing.tower-copy");
}

TEST_F(FaceModelTest, DragPicksTheFrontFaceAndEscapeAndUndoRestoreTheBox)
{
    DrawingDialog dialog(nullptr,"box",{},false,save);
    auto* v = Open(dialog);
    ASSERT_TRUE(v && v->isVisible());
    auto center = QPointF(v->width()*0.5,v->height()*0.5);
    auto out = center + QPointF(-70,45);
    Mouse(*v,QEvent::MouseButtonPress,center);
    Mouse(*v,QEvent::MouseMove,out);
    EXPECT_FALSE(Button(dialog,"DrawingSave")->isEnabled());
    dialog.reject();
    EXPECT_TRUE(dialog.isVisible());
    EXPECT_FALSE(Button(dialog,"DrawingUndo")->isEnabled());
    Mouse(*v,QEvent::MouseButtonPress,center);
    Mouse(*v,QEvent::MouseMove,(center+out)/2);
    Mouse(*v,QEvent::MouseMove,out);
    Mouse(*v,QEvent::MouseButtonRelease,out);
    ASSERT_TRUE(Button(dialog,"DrawingUndo")->isEnabled());
    Button(dialog,"DrawingUndo")->click();
    EXPECT_FALSE(Button(dialog,"DrawingUndo")->isEnabled());
    Button(dialog,"DrawingRedo")->click();
    Button(dialog,"DrawingSave")->click();
    auto faces = Geometry()["faces"].toArray();
    ASSERT_EQ(faces.size(),10);
    EXPECT_EQ(faces[0].toArray()[0].toInt(),8);
    EXPECT_EQ(faces[1].toArray()[0].toInt(),1);
    EXPECT_GT(Geometry()["vertices"].toArray()[8].toArray()[2].toDouble(),1.0);
}

TEST_F(FaceModelTest, OrbitDoesNotEditAndAnInvalidSolidIsNeverOverwritten)
{
    DrawingDialog dialog(nullptr,"box",{},false,save);
    auto* v = Open(dialog);
    ASSERT_TRUE(v && v->isVisible());
    Mouse(*v,QEvent::MouseButtonPress,{50,50},Qt::RightButton);
    Mouse(*v,QEvent::MouseMove,{200,80},Qt::RightButton);
    Mouse(*v,QEvent::MouseButtonRelease,{200,80},Qt::RightButton);
    EXPECT_FALSE(Button(dialog,"DrawingUndo")->isEnabled());
    Button(dialog,"DrawingSave")->click();
    auto broken = Model();
    auto geometry = Geometry();
    auto faces = geometry["faces"].toArray();
    ASSERT_EQ(faces.size(),6);
    faces[0] = QJsonArray{0,1,2,90};
    geometry["faces"] = faces;
    broken["geometry"] = QJsonObject{{"quadMesh",geometry}};
    saved.clear();
    DrawingDialog unsafe(nullptr,"box",QJsonDocument(broken).toJson().toStdString(),false,save);
    Open(unsafe,false);
    EXPECT_FALSE(Button(unsafe,"DrawingSave")->isEnabled());
    Button(unsafe,"DrawingSave")->click();
    EXPECT_TRUE(saved.empty());
}

TEST_F(FaceModelTest, ARecessIsOneUndoStepWithAnEditableFloorAndFourWalls)
{
    DrawingDialog dialog(nullptr,"shell",{},false,save);
    ASSERT_TRUE(Open(dialog));
    Button(dialog,"FacePanel")->click();
    dialog.findChild<QDoubleSpinBox*>("FaceDistance")->setValue(0.4);
    dialog.findChild<QSpinBox*>("FacePercent")->setValue(60);
    Button(dialog,"FaceApply")->click();
    ASSERT_TRUE(Button(dialog,"DrawingUndo")->isEnabled());
    Button(dialog,"DrawingUndo")->click();
    EXPECT_FALSE(Button(dialog,"DrawingUndo")->isEnabled());
    Button(dialog,"DrawingRedo")->click();
    Button(dialog,"DrawingSave")->click();
    const auto vertices = Geometry()["vertices"].toArray();
    const auto faces = Geometry()["faces"].toArray();
    ASSERT_EQ(vertices.size(),16);
    ASSERT_EQ(faces.size(),14);
    EXPECT_EQ(faces[4].toArray(),(QJsonArray{12,13,14,15}));
    EXPECT_EQ(faces[10].toArray(),(QJsonArray{8,9,13,12}));
    EXPECT_NEAR(vertices[8].toArray()[0].toDouble(),-0.6,1.e-5);
    EXPECT_NEAR(vertices[8].toArray()[1].toDouble(),1.0,1.e-5);
    EXPECT_NEAR(vertices[12].toArray()[1].toDouble(),0.6,1.e-5);
    DrawingDialog reopened(nullptr,"shell",saved,false,save);
    ASSERT_TRUE(Open(reopened,false));
    Button(reopened,"FacePanel")->click();
    reopened.findChild<QComboBox*>("FacePanelDirection")->setCurrentIndex(1);
    reopened.findChild<QDoubleSpinBox*>("FaceDistance")->setValue(0.25);
    Button(reopened,"FaceApply")->click();
    Button(reopened,"DrawingSave")->click();
    auto nested = Geometry()["vertices"].toArray();
    ASSERT_EQ(nested.size(),24);
    EXPECT_NEAR(nested[20].toArray()[1].toDouble(),0.85,1.e-5);
}

TEST_F(FaceModelTest, DraggingBackwardsPositionsARaisedPanelAndEscapeCancelsTheWholeDrag)
{
    DrawingDialog dialog(nullptr,"key",{},false,save);
    auto* v = Open(dialog);
    ASSERT_NE(v,nullptr);
    Button(dialog,"FacePanel")->click();
    dialog.findChild<QComboBox*>("FacePanelDirection")->setCurrentIndex(1);
    dialog.findChild<QDoubleSpinBox*>("FaceDistance")->setValue(0.25);
    const auto at = FrontView(dialog,*v);
    Mouse(*v,QEvent::MouseButtonPress,at(0.2,0.3));
    Mouse(*v,QEvent::MouseMove,at(-0.8,-0.5));
    EXPECT_FALSE(Button(dialog,"DrawingSave")->isEnabled());
    dialog.reject();
    EXPECT_TRUE(dialog.isVisible());
    EXPECT_FALSE(Button(dialog,"DrawingUndo")->isEnabled());
    Mouse(*v,QEvent::MouseButtonPress,at(0.2,0.3));
    Mouse(*v,QEvent::MouseMove,at(-0.2,0.1));
    Mouse(*v,QEvent::MouseButtonRelease,at(-0.8,-0.5));
    Button(dialog,"DrawingSave")->click();
    const auto vertices = Geometry()["vertices"].toArray();
    ASSERT_EQ(vertices.size(),16);
    EXPECT_NEAR(vertices[8].toArray()[0].toDouble(),-0.8,1.e-5);
    EXPECT_NEAR(vertices[8].toArray()[1].toDouble(),-0.5,1.e-5);
    EXPECT_NEAR(vertices[10].toArray()[0].toDouble(),0.2,1.e-5);
    EXPECT_NEAR(vertices[10].toArray()[1].toDouble(),0.3,1.e-5);
    EXPECT_NEAR(vertices[12].toArray()[2].toDouble(),1.25,1.e-5);
}

TEST_F(FaceModelTest, AnUnsnappedPanelFollowsTheSlopeAndWidthOfATaperedFace)
{
    DrawingDialog dialog(nullptr,"slope",{},false,save);
    auto* v = Open(dialog);
    ASSERT_NE(v,nullptr);
    Button(dialog,"FaceTaper")->click();
    dialog.findChild<QDoubleSpinBox*>("FaceDistance")->setValue(1);
    dialog.findChild<QSpinBox*>("FacePercent")->setValue(50);
    Button(dialog,"FaceApply")->click();
    Button(dialog,"FacePanel")->click();
    dialog.findChild<QCheckBox*>("FaceSnap")->setChecked(false);
    dialog.findChild<QDoubleSpinBox*>("FaceDistance")->setValue(0.1);
    const auto at = FrontView(dialog,*v,2);
    // At y=1.2 the front spans [-0.9,0.9]. At y=1.8 it spans [-0.6,0.6].
    Mouse(*v,QEvent::MouseButtonPress,at(-0.48,1.2));
    Mouse(*v,QEvent::MouseMove,at(0.25,1.8));
    Mouse(*v,QEvent::MouseButtonRelease,at(0.25,1.8));
    Button(dialog,"DrawingSave")->click();
    const auto points = Geometry()["vertices"].toArray();
    ASSERT_EQ(points.size(),20);
    EXPECT_NEAR(points[12].toArray()[0].toDouble(),-0.48,1.e-5);
    EXPECT_NEAR(points[13].toArray()[0].toDouble(),0.375,1.e-5);
    EXPECT_NEAR(points[14].toArray()[0].toDouble(),0.25,1.e-5);
    EXPECT_NEAR(points[15].toArray()[0].toDouble(),-0.32,1.e-5);
    EXPECT_NEAR(points[16].toArray()[1].toDouble(),1.2-0.1/std::sqrt(5.0),1.e-5);
    EXPECT_NEAR(points[16].toArray()[2].toDouble(),0.9-0.2/std::sqrt(5.0),1.e-5);
}

TEST_F(FaceModelTest, TouchingOrCrossingTheBackWallDoesNotChangeTheMeshOrHistory)
{
    DrawingDialog dialog(nullptr,"shell",{},false,save);
    ASSERT_TRUE(Open(dialog));
    Button(dialog,"FacePanel")->click();
    auto* distance = dialog.findChild<QDoubleSpinBox*>("FaceDistance");
    for (double amount : {2.0,2.1,100.0})
    {
        distance->setValue(amount);
        Button(dialog,"FaceApply")->click();
        EXPECT_FALSE(Button(dialog,"DrawingUndo")->isEnabled());
    }
    distance->setValue(1.9);
    Button(dialog,"FaceApply")->click();
    ASSERT_TRUE(Button(dialog,"DrawingUndo")->isEnabled());
    Button(dialog,"DrawingSave")->click();
    const auto vertices = Geometry()["vertices"].toArray();
    ASSERT_EQ(vertices.size(),16);
    EXPECT_NEAR(vertices[12].toArray()[1].toDouble(),-0.9,1.e-5);
}

TEST_F(FaceModelTest, ANarrowOpposingPocketBlocksTheInteriorEvenWhenAllCornersAreClear)
{
    DrawingDialog dialog(nullptr,"shell",{},false,save);
    auto* v = Open(dialog);
    ASSERT_NE(v,nullptr);
    Button(dialog,"FacePanel")->click();
    auto* distance = dialog.findChild<QDoubleSpinBox*>("FaceDistance");
    auto* size = dialog.findChild<QSpinBox*>("FacePercent");
    size->setValue(20);
    distance->setValue(0.9);
    Button(dialog,"FaceApply")->click();
    Orbit(*v,0,-210);
    Click(*v,{v->width()*0.5,v->height()*0.5});
    size->setValue(80);
    distance->setValue(1.2);
    Button(dialog,"FaceApply")->click();
    Button(dialog,"DrawingUndo")->click();
    EXPECT_FALSE(Button(dialog,"DrawingUndo")->isEnabled());
    Button(dialog,"DrawingRedo")->click();
    Button(dialog,"DrawingSave")->click();
    ASSERT_EQ(Geometry()["faces"].toArray().size(),14);
}

TEST_F(FaceModelTest, StartersAreOneEditAndCanBeReopenedAndShaped)
{
    for (const auto* name : {"Bot","Tower","Rocket"})
    {
        DrawingDialog dialog(nullptr,name,{},false,save,DrawingDialog::Start::Box);
        ASSERT_TRUE(Open(dialog,false));
        EXPECT_TRUE(dialog.isMaximized());
        auto* start = dialog.findChild<QToolButton*>("CanvasStart"+QString(name));
        ASSERT_TRUE(start && start->isVisible());
        start->click();
        EXPECT_FALSE(start->isVisible());
        Button(dialog,"DrawingUndo")->click();
        EXPECT_FALSE(Button(dialog,"DrawingUndo")->isEnabled());
        EXPECT_TRUE(start->isVisible());
        Button(dialog,"DrawingRedo")->click();
        Button(dialog,"DrawingSave")->click();
        const int faces = int(Geometry()["faces"].toArray().size());
        ASSERT_GT(faces,6);
        EXPECT_EQ(Geometry()["vertices"].toArray().size(),faces+2);
        DrawingDialog edit(nullptr,name,saved,false,save);
        ASSERT_TRUE(Open(edit,false)->isVisible());
        EXPECT_FALSE(edit.findChild<QToolButton*>("CanvasStartBot")->isVisible());
        Button(edit,"FaceInset")->click();
        Button(edit,"FaceApply")->click();
        Button(edit,"DrawingSave")->click();
        EXPECT_EQ(Geometry()["faces"].toArray().size(),faces+4);
    }
}

TEST_F(FaceModelTest, ViewsAndGridLeaveTheDraftAndUndoStackAlone)
{
    DrawingDialog dialog(nullptr,"views",{},false,save);
    auto* v = Open(dialog);
    ASSERT_NE(v,nullptr);
    for (const auto* side : {"Front","Top","Right","3D"})
    {
        auto* camera = dialog.findChild<QToolButton*>("FaceView"+QString(side));
        ASSERT_NE(camera,nullptr);
        camera->click();
        Click(*v,QPointF(v->width()/2.,v->height()/2.));
        EXPECT_FALSE(Button(dialog,"DrawingUndo")->isEnabled());
    }
    dialog.findChild<QCheckBox*>("FaceGrid")->click();
    EXPECT_FALSE(Button(dialog,"DrawingUndo")->isEnabled());
    dialog.findChild<QToolButton*>("FaceViewTop")->click();
    Click(*v,QPointF(v->width()/2.,v->height()/2.));
    Button(dialog,"FaceApply")->click();
    Button(dialog,"DrawingSave")->click();
    ASSERT_EQ(Geometry()["vertices"].toArray().size(),12);
    EXPECT_NEAR(Geometry()["vertices"].toArray()[8].toArray()[1].toDouble(),1.6,1.e-5);
}

TEST_F(FaceModelTest, SizeEditsScaleAboutTheOriginAndRejectOutOfBoundsWithoutChangingHistory)
{
    DrawingDialog dialog(nullptr,"size",{},false,save);
    ASSERT_TRUE(Open(dialog));
    auto* x = dialog.findChild<QDoubleSpinBox*>("FaceSizeX");
    auto* y = dialog.findChild<QDoubleSpinBox*>("FaceSizeY");
    auto* z = dialog.findChild<QDoubleSpinBox*>("FaceSizeZ");
    ASSERT_TRUE(x && y && z);
    x->setValue(4);
    EXPECT_DOUBLE_EQ(y->value(),2);
    EXPECT_FALSE(dialog.findChild<QToolButton*>("CanvasStartTower")->isVisible());
    dialog.findChild<QCheckBox*>("FaceUniformScale")->click();
    y->setValue(3);
    EXPECT_DOUBLE_EQ(x->value(),6);
    EXPECT_DOUBLE_EQ(z->value(),3);
    Button(dialog,"DrawingUndo")->click();
    EXPECT_DOUBLE_EQ(x->value(),4);
    EXPECT_DOUBLE_EQ(z->value(),2);
    y->setValue(32768);
    EXPECT_DOUBLE_EQ(y->value(),2);
    ASSERT_TRUE(Button(dialog,"DrawingRedo")->isEnabled());
    Button(dialog,"DrawingRedo")->click();
    Button(dialog,"DrawingSave")->click();
    const auto vertices = Geometry()["vertices"].toArray();
    ASSERT_EQ(vertices.size(),8);
    EXPECT_EQ(vertices[0].toArray(),(QJsonArray{-3,-1.5,-1.5}));
    EXPECT_EQ(vertices[6].toArray(),(QJsonArray{3,1.5,1.5}));
}

TEST_F(FaceModelTest, AnExistingDrawingCannotBeReplacedBySwitchingTools)
{
    DrawingDialog dialog(nullptr,"drawing",{},false,save);
    auto* v = Open(dialog);
    ASSERT_TRUE(v && v->isVisible());
    Button(dialog,"DrawingModel3D")->click();
    ASSERT_FALSE(v->isVisible());
    auto* flat = dialog.findChild<QWidget*>("SagaDrawingSurface");
    ASSERT_TRUE(flat && flat->isVisible());
    Click(*flat,{80,80});
    EXPECT_FALSE(Button(dialog,"DrawingModel3D")->isEnabled());
    EXPECT_FALSE(Button(dialog,"DrawingSave")->isEnabled());
}
} // namespace
