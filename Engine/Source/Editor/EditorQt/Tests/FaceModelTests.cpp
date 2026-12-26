// SPDX-License-Identifier: MPL-2.0
#include "SagaEditorQt/Panels/DrawingDialog.h"

#include <gtest/gtest.h>

#include <QApplication>
#include <QDoubleSpinBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QSpinBox>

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

    QJsonObject Model() const { return QJsonDocument::fromJson(QByteArray::fromStdString(saved)).object(); }
    QJsonObject Geometry() const { return Model()["geometry"].toObject()["quadMesh"].toObject(); }
};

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
