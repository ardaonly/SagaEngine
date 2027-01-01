// SPDX-License-Identifier: MPL-2.0
/// @file PaintTests.cpp
/// @brief Paint tests: faces, stamps, lines, transparency, the scene preview and
///        brushes.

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
