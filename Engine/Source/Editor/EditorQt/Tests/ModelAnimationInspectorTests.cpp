// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Panels/InspectorPanel.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QPointer>
#include <QSlider>
#include <QTemporaryDir>
#include <QToolButton>
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>

namespace
{
using namespace SagaEditor;

class ClipProject final : public IProjectToolClient
{
public:
    ProjectToolResult Validate(const std::filesystem::path& manifest) const override
    {
        ProjectToolResult result;
        result.passed = true;
        result.project.projectRoot = manifest.parent_path();
        result.project.manifestPath = manifest;
        result.project.sources = {{"scene", "main", "scene", "Main.sagascene",
                                   manifest.parent_path() / "Main.sagascene"}};
        return result;
    }

    ProjectToolResult CreateStarterArena(const ProjectTemplateRequest&) const override { return {}; }
};

class ModelAnimationInspectorTest : public testing::Test
{
protected:
    QTemporaryDir directory;
    EditorDocumentWorkspace workspace{std::make_shared<ClipProject>()};
    SelectionManager selection;
    UndoRedoStack journal;
    InspectorPanel inspector;
    const SelectableId root = SceneSelectionId("main", "root");
    const SelectableId mesh = SceneSelectionId("main", "body");

    void SetUp() override
    {
        ASSERT_TRUE(directory.isValid());
        const auto path = std::filesystem::path(directory.path().toStdWString());
        std::ofstream(path / "Project.sagaproj") << "{}\n";
        std::ofstream(path / "Main.sagascene") << R"({"schemaVersion":1,"sceneId":"main","entities":[
            {"entityId":"root","name":"Actor","components":[
                {"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]},
            {"entityId":"body","parentEntityId":"root","name":"Body","components":[
                {"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]},
                {"type":"MeshRenderer","meshAssetId":"glb.0123456789abcdef0123456789abcdef.mesh",
                 "materialAssetId":"glb.0123456789abcdef0123456789abcdef.material"}]}
        ]})";
        ASSERT_TRUE(workspace.OpenProject(path));
        inspector.SetDocumentWorkspace(&workspace);
        inspector.SetSelectionManager(&selection);
        inspector.SetUndoRedoStack(&journal);
        inspector.Widget()->resize(280, 640);
        inspector.Widget()->show();
    }

    template<class T> T* Find(const char* name) { return inspector.Widget()->findChild<T*>(name); }
};

TEST_F(ModelAnimationInspectorTest, UnavailableIsDifferentFromEmptyAndTracksMeshChanges)
{
    selection.SetSelection(mesh);
    auto* info = Find<QLabel>("SagaInspectorClipInfo");
    ASSERT_NE(info, nullptr);
    EXPECT_TRUE(info->text().contains("unavailable"));
    EXPECT_FALSE(inspector.SelectedModelClip());
    EXPECT_FALSE(Find<QComboBox>("SagaInspectorClip"));

    auto empty = std::make_shared<ModelAnimationClips>();
    inspector.SetModelAnimationSource([empty](const auto&, const auto&) { return empty; });
    info = Find<QLabel>("SagaInspectorClipInfo");
    ASSERT_NE(info, nullptr);
    EXPECT_TRUE(info->text().contains("no animation clips"));
    EXPECT_FALSE(Find<QToolButton>("SagaInspectorClipPlay"));

    inspector.SetModelAnimationSource({});
    ASSERT_TRUE(workspace.ActiveScene()->SetAppearance("body", "obj.0123456789abcdef0123456789abcdef.mesh",
                                                       "obj.0123456789abcdef0123456789abcdef.material"));
    QApplication::processEvents();
    EXPECT_FALSE(Find<QWidget>("SagaInspectorModelAnimations"));
}

TEST_F(ModelAnimationInspectorTest, RootWithoutRendererUsesSnapshotOrderAndClearsStaleSelection)
{
    auto data = std::make_shared<ModelAnimationClips>();
    data->clips = {{"Walk", 1.f, true, {}}, {"Walk", 2.f, true, {}}, {"", 3.f, false, {}}};
    inspector.SetModelAnimationSource([&](const auto& scene, const auto& entity)
    {
        return scene.SceneId() == "main" && entity.entityId == "root" ? data : nullptr;
    });
    selection.SetSelection(root);
    QPointer<QComboBox> picker = Find<QComboBox>("SagaInspectorClip");
    ASSERT_TRUE(picker);
    ASSERT_EQ(picker->count(), 3);
    EXPECT_NE(picker->itemText(0), picker->itemText(1));
    EXPECT_TRUE(picker->itemText(2).contains("Unnamed"));
    picker->setCurrentIndex(1);
    EXPECT_EQ(inspector.SelectedModelClip(), 1u);
    auto* info = Find<QLabel>("SagaInspectorClipInfo");
    ASSERT_TRUE(info);
    EXPECT_TRUE(info->text().contains("2.00"));
    auto* play = Find<QToolButton>("SagaInspectorClipPlay");
    EXPECT_TRUE(!play || play->isHidden());

    auto* scene = workspace.ActiveScene();
    ASSERT_TRUE(scene->SetTransform("root", SceneTransformReadModel{{1, 0, 0}}));
    QApplication::processEvents();
    EXPECT_EQ(inspector.SelectedModelClip(), 1u);
    data = std::make_shared<ModelAnimationClips>();
    inspector.RefreshModelAnimations();
    EXPECT_TRUE(picker.isNull());
    EXPECT_FALSE(inspector.SelectedModelClip());
    selection.AddToSelection(mesh);
    EXPECT_FALSE(Find<QWidget>("SagaInspectorModelAnimations"));
    selection.SetSelection(mesh);
    EXPECT_FALSE(Find<QComboBox>("SagaInspectorClip"));
    ASSERT_TRUE(scene->SetDimension(SceneDimension::TwoD));
    QApplication::processEvents();
    EXPECT_FALSE(Find<QWidget>("SagaInspectorModelAnimations"));
}

TEST_F(ModelAnimationInspectorTest, MismatchedRigAllowsSelectionButNoPreview)
{
    auto data = std::make_shared<ModelAnimationClips>();
    auto& joints = data->skeleton.emplace().joints;
    joints.resize(2);
    joints[1].parent = 0;
    joints[1].restPosition = {0, 1, 0};
    SagaEngine::Animation::AnimationChannel channel;
    channel.jointIndex = 2;
    channel.vec3Keys = {{0.f, {0, 1, 0}}};
    data->clips = {{"Run", 1.f, true, {channel}}};
    inspector.SetModelAnimationSource([data](const auto&, const auto&) { return data; });
    selection.SetSelection(mesh);
    EXPECT_EQ(inspector.SelectedModelClip(), 0u);
    auto* info = Find<QLabel>("SagaInspectorClipInfo");
    ASSERT_TRUE(info);
    EXPECT_TRUE(info->text().contains("unavailable"));
    auto* view = Find<QWidget>("SagaInspectorSkeleton");
    EXPECT_TRUE(!view || view->isHidden());
    inspector.SetSelectionManager(nullptr);
    EXPECT_FALSE(inspector.SelectedModelClip());
}

TEST_F(ModelAnimationInspectorTest, ScrubbingChangesThePoseWithoutEditingTheSceneOrRig)
{
    auto data = std::make_shared<ModelAnimationClips>();
    auto& joints = data->skeleton.emplace().joints;
    joints.resize(2);
    joints[1].parent = 0;
    joints[1].restPosition = {0, 1, 0};
    joints[1].inverseBindMatrix = SagaEngine::Math::Mat4::FromTranslation({0, -1, 0});
    SagaEngine::Animation::AnimationChannel move;
    move.jointIndex = 1;
    move.vec3Keys = {{0.f, {0, 1, 0}}, {1.f, {1, 0, 0}}};
    data->clips = {{"Wave", 1.f, false, {move}}, {"Still", 0.f, true, {move}}};
    inspector.SetModelAnimationSource([data](const auto&, const auto&) { return data; });
    selection.SetSelection(mesh);
    QApplication::processEvents();
    auto* picker = Find<QComboBox>("SagaInspectorClip");
    auto* play = Find<QToolButton>("SagaInspectorClipPlay");
    auto* time = Find<QSlider>("SagaInspectorClipTime");
    auto* view = Find<QWidget>("SagaInspectorSkeleton");
    ASSERT_TRUE(picker && play && time && view && view->isVisible());
    const auto first = view->grab().toImage();
    time->setValue(time->maximum());
    EXPECT_NE(view->grab().toImage(), first);
    play->click();
    EXPECT_EQ(time->value(), 0);
    EXPECT_EQ(play->text(), "Pause");
    inspector.Widget()->hide();
    EXPECT_EQ(play->text(), "Play");
    inspector.Widget()->show();
    play->click();
    picker->setCurrentIndex(1);
    EXPECT_FALSE(view->isVisible());
    EXPECT_FALSE(play->isVisible());
    picker->setCurrentIndex(0);
    EXPECT_EQ(play->text(), "Play");
    EXPECT_EQ(time->value(), 0);
    EXPECT_FLOAT_EQ(joints[1].inverseBindMatrix.At(1, 3), -1.f);
    EXPECT_FALSE(workspace.ActiveScene()->Snapshot().dirty);
    EXPECT_FALSE(journal.CanUndo());
    selection.ClearSelection();
    EXPECT_FALSE(inspector.SelectedModelClip());
    EXPECT_FALSE(Find<QWidget>("SagaInspectorModelAnimations"));
}
} // namespace
