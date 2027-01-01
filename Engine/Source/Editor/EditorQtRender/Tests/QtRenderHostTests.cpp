// SPDX-License-Identifier: MPL-2.0

#include "SagaEditorQtRender/QtRenderHost.h"
#include "SagaEditor/Processes/ToolProcessRunner.h"
#include "SagaEditor/Project/SagaProjectKitClient.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/SceneEditing/SceneTransformSelection.h"
#include <cmath>
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"
#include "SagaEngine/Render/Materials/Material.h"

#include <gtest/gtest.h>

#include <QApplication>
#include <QGuiApplication>
#include <QWidget>
#if defined(Q_OS_LINUX)
#include <QtGui/qguiapplication_platform.h>
#endif

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <vector>

namespace
{
std::filesystem::path TestSourceRoot()
{
    const auto configured = std::filesystem::path(SAGA_SOURCE_ROOT);
    if (std::filesystem::is_regular_file(
            configured / "Samples/StarterArena/StarterArena.sagaproj"))
        return configured;
    auto cursor = std::filesystem::current_path();
    for (;;)
    {
        if (std::filesystem::is_regular_file(
                cursor / "Samples/StarterArena/StarterArena.sagaproj"))
            return cursor;
        const auto parent = cursor.parent_path();
        if (parent == cursor)
            break;
        cursor = parent;
    }
    return configured;
}

class RecordingBackend final : public SagaEngine::Render::Backend::IRenderBackend
{
public:
    bool Initialize(const SagaEngine::Render::Backend::SwapchainDesc& desc) override
    { initialized = desc.nativeWindow && desc.width && desc.height; return initialized; }
    void Shutdown() override { initialized = false; ++shutdowns; }
    void OnResize(std::uint32_t width, std::uint32_t height) override
    { lastWidth = width; lastHeight = height; }
    SagaEngine::Render::World::MeshId CreateMesh(const SagaEngine::Render::MeshAsset&) override
    { return static_cast<SagaEngine::Render::World::MeshId>(++nextMesh); }
    SagaEngine::Render::World::MaterialId CreateMaterial(
        const SagaEngine::Render::MaterialRuntime&) override
    { return static_cast<SagaEngine::Render::World::MaterialId>(++nextMaterial); }
    void DestroyMesh(SagaEngine::Render::World::MeshId) override {}
    void DestroyMaterial(SagaEngine::Render::World::MaterialId) override {}
    SagaEngine::Render::TextureHandle CreateTexture(std::uint32_t, std::uint32_t,
        const std::uint8_t*) override { return static_cast<SagaEngine::Render::TextureHandle>(1); }
    void DestroyTexture(SagaEngine::Render::TextureHandle) override {}
    void BeginFrame() override { ++begins; }
    void Submit(const SagaEngine::Render::Scene::Camera& camera,
                const SagaEngine::Render::Scene::RenderView& view) override
    {
        lastCamera = camera;
        cameraCut = view.cameraCut;
        draws = view.DrawCount(); lighting = view.lighting; environment = view.environment;
        if (!view.drawItems.empty()) firstModelX = view.drawItems.front().model.TransformPoint({}).x;
        if (!view.drawItems.empty()) lastModel = view.drawItems.back().model;
        drawMaterials.clear();
        for (const auto& item : view.drawItems) drawMaterials.push_back(item.material);
    }
    void EndFrame() override { ++ends; }
    bool initialized = false;
    int shutdowns = 0, begins = 0, ends = 0;
    std::uint32_t lastWidth = 0, lastHeight = 0;
    std::size_t draws = 0;
    SagaEngine::Render::Scene::Camera lastCamera{};
    bool cameraCut = false;
    float firstModelX = 0.f;
    SagaEngine::Math::Mat4 lastModel{};
    std::vector<SagaEngine::Render::World::MaterialId> drawMaterials;
    SagaEngine::Render::Scene::RenderLightingData lighting{};
    SagaEngine::Render::Scene::RenderEnvironmentData environment{};
    std::uint32_t nextMesh = 0, nextMaterial = 0;
};

SagaEditor::QtRenderSurface Surface()
{
    SagaEditor::QtRenderSurface surface;
    surface.native.backend = Saga::NativeWindowBackend::X11;
    surface.native.windowId = 42;
    surface.width = 640; surface.height = 360;
    return surface;
}
}

TEST(QtRenderHostTests, OwnsOneBackendLifecycleAndDoesNotRenderWhileHidden)
{
    RecordingBackend* backend = nullptr;
    SagaEditor::QtRenderHost host([&]
    {
        auto instance = std::make_unique<RecordingBackend>();
        backend = instance.get(); return instance;
    });
    ASSERT_TRUE(host.Attach(Surface()));
    ASSERT_NE(backend, nullptr);
    EXPECT_TRUE(host.RequestFrame({}));
    EXPECT_EQ(backend->begins, 1);
    host.Hide();
    EXPECT_FALSE(host.RequestFrame({}));
    EXPECT_EQ(backend->begins, 1);
    host.Show(); host.Resize(800, 600, 2.0f);
    EXPECT_EQ(backend->lastWidth, 800U);
    EXPECT_TRUE(host.RequestFrame({}));
    EXPECT_EQ(host.Status().framesRendered, 2U);
    host.Destroy();
    EXPECT_EQ(host.Status().state, SagaEditor::QtRenderHostState::Destroyed);
}

TEST(QtRenderHostTests, ShowsTheGameSkyAndAPreviewSunWhenTheSceneHasNone)
{
    RecordingBackend* backend = nullptr;
    SagaEditor::QtRenderHost host([&]
    {
        auto instance = std::make_unique<RecordingBackend>();
        backend = instance.get(); return instance;
    });
    ASSERT_TRUE(host.Attach(Surface()));
    ASSERT_TRUE(host.PreviewSunEnabled());
    ASSERT_TRUE(host.RequestFrame({}));
    EXPECT_TRUE(backend->environment.sky.enabled);
    EXPECT_TRUE(backend->environment.hemisphere.enabled);
    EXPECT_EQ(backend->environment.post.toneMapper,
              SagaEngine::Render::Scene::ToneMapper::Aces);
    EXPECT_TRUE(backend->lighting.directionalEnabled);
    EXPECT_TRUE(backend->lighting.shadowsEnabled);
    EXPECT_GT(backend->lighting.directional.intensity, 0.0f);

    host.SetPreviewSunEnabled(false);
    ASSERT_TRUE(host.RequestFrame({}));
    EXPECT_FALSE(backend->lighting.directionalEnabled);
    EXPECT_TRUE(backend->environment.sky.enabled) << "The sky stays: the game always draws it";
}

TEST(QtRenderHostTests, CompositionCentersTheSurfaceWithoutCroppingTheAvailableArea)
{
    using Aspect = SagaEditor::CameraAspect;
    SagaEditor::CameraComposition composition;
    const auto check = [&](Aspect aspect, int w, int h, int x, int y, int width, int height)
    {
        composition.aspect = aspect;
        const auto bounds = composition.Fit(w, h);
        EXPECT_EQ(bounds.x, x);
        EXPECT_EQ(bounds.y, y);
        EXPECT_EQ(bounds.width, width);
        EXPECT_EQ(bounds.height, height);
    };
    check(Aspect::Fit, 801, 601, 0, 0, 801, 601);
    check(Aspect::Landscape16x9, 800, 601, 0, 75, 800, 450);
    check(Aspect::Portrait9x16, 801, 640, 220, 0, 360, 640);
    check(Aspect::Classic4x3, 1920, 1080, 240, 0, 1440, 1080);
    check(Aspect::Square, 400, 701, 0, 150, 400, 400);
    check(Aspect::Portrait9x16, 640, 360, 218, 0, 203, 360);
    check(Aspect::Landscape16x9, 1, 1, 0, 0, 1, 1);
    check(Aspect::Square, 0, 20, 0, 0, 0, 0);
    check(Aspect::Fit, 80, -1, 0, 0, 0, 0);
}

TEST(QtRenderHostTests, CompositionGuidesFollowTheFramebufferAndToggleIndependently)
{
    SagaEditor::CameraComposition composition;
    EXPECT_TRUE(composition.Guides(900, 600).empty());
    composition.thirds = true;
    const auto thirds = composition.Guides(900, 600);
    ASSERT_EQ(thirds.size(), 8u); // Four lines with dark backing.
    EXPECT_FLOAT_EQ(thirds[1].from[0], 300.0f);
    EXPECT_FLOAT_EQ(thirds[1].to[1], 600.0f);
    EXPECT_FLOAT_EQ(thirds[7].from[1], 400.0f);
    EXPECT_FLOAT_EQ(thirds[7].to[0], 900.0f);
    EXPECT_GT(thirds[0].thickness, thirds[1].thickness);

    composition.safeArea = true;
    EXPECT_EQ(composition.Guides(900, 600).size(), 16u);
    composition.thirds = false;
    const auto safe = composition.Guides(720, 1280);
    ASSERT_EQ(safe.size(), 8u);
    EXPECT_FLOAT_EQ(safe[1].from[0], 72.0f);
    EXPECT_FLOAT_EQ(safe[1].from[1], 128.0f);
    EXPECT_FLOAT_EQ(safe[3].to[0], 648.0f);
    EXPECT_FLOAT_EQ(safe[3].to[1], 1152.0f);
    EXPECT_TRUE(composition.Guides(0, 1280).empty());
    EXPECT_TRUE(composition.Guides(1, 1).empty());
}

TEST(QtRenderHostTests, CameraPreviewRespectsRollAspectClipPlanesAndReturnToEdit)
{
    RecordingBackend* backend = nullptr;
    SagaEditor::QtRenderHost host([&]
    {
        auto instance = std::make_unique<RecordingBackend>();
        backend = instance.get();
        return instance;
    });
    ASSERT_TRUE(host.Attach(Surface()));
    EXPECT_FALSE(host.RequestGameCameraFrame());
    EXPECT_EQ(backend->begins, 0);

    SagaEditor::EditorRenderSceneSnapshot scene;
    scene.gameCamera.emplace();
    auto& lens = *scene.gameCamera;
    lens.worldTransform.position = {2, 1, 5};
    lens.worldTransform.rotation = {0, 0, 0.70710678f, 0.70710678f};
    lens.orthographicSize = 2.0f;
    lens.nearClip = 0.25f;
    lens.farClip = 40.0f;
    ASSERT_TRUE(host.LoadScene(scene, {}));
    ASSERT_TRUE(host.HasGameCamera());
    ASSERT_TRUE(host.RequestGameCameraFrame());
    EXPECT_TRUE(backend->cameraCut);
    EXPECT_FALSE(backend->lighting.directionalEnabled) << "No editor preview sun";
    const auto& camera = backend->lastCamera;
    EXPECT_FLOAT_EQ(camera.position.x, 2.0f);
    EXPECT_NEAR(camera.view.At(1, 0), -1.0f, 0.00001f);
    EXPECT_FLOAT_EQ(camera.projection.At(1, 1), 0.5f);
    EXPECT_NEAR(camera.projection.At(0, 0), 0.5f * 360 / 640, 0.00001f);
    EXPECT_NEAR(camera.projection.TransformPoint({0, 0, -0.25f}).z, 0.0f, 0.00001f);
    EXPECT_NEAR(camera.projection.TransformPoint({0, 0, -40.0f}).z, 1.0f, 0.00001f);

    const auto builds = host.Status().viewBuilds;
    host.Resize(800, 800, 1.0f);
    ASSERT_TRUE(host.RequestGameCameraFrame());
    EXPECT_FALSE(backend->cameraCut);
    EXPECT_FLOAT_EQ(camera.projection.At(0, 0), 0.5f);
    EXPECT_EQ(host.Status().viewBuilds, builds);

    // Preserve the vertical lens as the editor switches to a portrait surface.
    host.SetComposition({SagaEditor::CameraAspect::Portrait9x16});
    const auto portrait = host.Composition().Fit(900, 640);
    host.Resize(static_cast<std::uint32_t>(portrait.width),
                static_cast<std::uint32_t>(portrait.height), 1.0f);
    ASSERT_TRUE(host.RequestGameCameraFrame());
    EXPECT_EQ(backend->lastWidth, 360u);
    EXPECT_EQ(backend->lastHeight, 640u);
    EXPECT_FLOAT_EQ(camera.projection.At(1, 1), 0.5f);
    EXPECT_NEAR(camera.projection.At(0, 0), 0.5f * 16 / 9, 0.00001f);
    EXPECT_EQ(host.Status().viewBuilds, builds);

    lens.orthographicSize = 0.0f;
    lens.verticalFovDegrees = 90.0f;
    ASSERT_TRUE(host.LoadScene(scene, {}));
    ASSERT_TRUE(host.RequestGameCameraFrame());
    EXPECT_NEAR(camera.projection.At(1, 1), 1.0f, 0.00001f);
    EXPECT_FLOAT_EQ(camera.projection.At(3, 2), -1.0f);
    EXPECT_NEAR(camera.projection.At(0, 0), 16.0f / 9, 0.00001f);
    host.Hide();
    EXPECT_FALSE(host.RequestGameCameraFrame());
    host.Show();
    ASSERT_TRUE(host.RequestFrame({}));
    EXPECT_TRUE(backend->cameraCut);
    EXPECT_TRUE(backend->lighting.directionalEnabled);
    EXPECT_EQ(host.Composition().aspect, SagaEditor::CameraAspect::Portrait9x16);
    host.SetComposition({});
    EXPECT_EQ(host.Composition().aspect, SagaEditor::CameraAspect::Fit);
    scene.gameCamera.reset();
    ASSERT_TRUE(host.LoadScene(scene, {}));
    EXPECT_FALSE(host.RequestGameCameraFrame());
    EXPECT_EQ(backend->begins, backend->ends);
}

TEST(QtRenderHostTests, RejectsUnknownNativeSurfaceAndSupportsDeviceLossState)
{
    SagaEditor::QtRenderHost host([] { return std::make_unique<RecordingBackend>(); });
    auto invalid = Surface(); invalid.native.backend = Saga::NativeWindowBackend::Unknown;
    EXPECT_FALSE(host.Attach(invalid));
    ASSERT_TRUE(host.Attach(Surface()));
    host.DeviceLost();
    EXPECT_EQ(host.Status().state, SagaEditor::QtRenderHostState::DeviceLost);
    EXPECT_TRUE(host.Recover(Surface()));
    EXPECT_TRUE(host.Status().backendReady);
}

TEST(QtRenderHostTests, FrameEvidenceRequiresNonUniformRealColorData)
{
    SagaEditor::QtRenderFrameEvidence clear{2, 1, {10, 20, 30, 255, 10, 20, 30, 255}};
    EXPECT_FALSE(clear.HasMeaningfulPixels());
    clear.rgba8[4] = 11;
    EXPECT_TRUE(clear.HasMeaningfulPixels());
}

namespace
{
void CheckFoldlightView(const std::filesystem::path& contentRoot)
{
    using namespace SagaEditor;
    RecordingBackend* backend = nullptr;
    QtRenderHost host([&]
    {
        auto instance = std::make_unique<RecordingBackend>();
        backend = instance.get();
        return instance;
    });
    ASSERT_TRUE(host.Attach(Surface()));
    EditorRenderSceneSnapshot scene;
    scene.sceneId = "foldlight";
    scene.gameCamera.emplace().worldTransform.position.z = 5.f;
    EditorRenderEntitySnapshot card;
    card.meshArtifactId = "saga.primitive.sprite-square.mesh";
    card.materialArtifactId = "saga.primitive.sprite-square.material";
    // Exercise the pick tree and a game view that omits stored objects.
    for (int i = 0; i < 64; ++i)
    {
        card.sceneEntityId = "stored-" + std::to_string(i);
        card.inWorld = false;
        card.worldTransform.position.y = 10.f + i;
        scene.entities.push_back(card);
    }
    card.sceneEntityId = "actor";
    card.inWorld = true;
    card.worldTransform.position.y = 0.f;
    card.facing = SpriteFacing::Upright;
    scene.entities.push_back(card);
    ASSERT_TRUE(host.LoadScene(scene, contentRoot));
    ViewportCamera camera;
    ASSERT_TRUE(host.RequestFrame(camera));
    EXPECT_EQ(host.Pick(320, 180, camera), "actor");
    const auto builds = host.Status().viewBuilds;
    camera.yawRadians = 1.5707963267948966;
    ASSERT_TRUE(host.RequestFrame(camera));
    EXPECT_EQ(host.Status().viewBuilds, builds);
    EXPECT_NEAR(backend->lastModel.At(0, 2), 1.f, 1.e-5f);
    EXPECT_EQ(host.Pick(336, 180, camera), "actor");
    EXPECT_GT(host.Status().pickIndexBuilds, 0u);
    ASSERT_TRUE(host.RequestGameCameraFrame());
    EXPECT_EQ(backend->draws, 1u);
    EXPECT_NEAR(backend->lastModel.At(2, 2), 1.f, 1.e-5f);
    scene.entities.back().facing = SpriteFacing::Fixed;
    ASSERT_TRUE(host.LoadScene(scene, contentRoot));
    ASSERT_TRUE(host.RequestFrame(camera));
    EXPECT_NEAR(backend->lastModel.At(0, 2), 0.f, 1.e-5f);
    EXPECT_FALSE(host.Pick(336, 180, camera));
}
}

TEST(QtRenderHostTests, ConsumesSagaPackagerCookedStarterArenaArtifacts)
{
    namespace fs = std::filesystem;
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto contentRoot = fs::temp_directory_path() /
        ("saga-editor-viewport-contract-" + std::to_string(unique));
    const auto sourceRoot = TestSourceRoot();
    const auto project = sourceRoot / "Samples/StarterArena/StarterArena.sagaproj";
    const auto toolchain = SagaEditor::ResolveEditorToolchain();

    SagaEditor::ToolProcessRequest request;
    request.timeout = std::chrono::seconds(30);
    const auto process = SagaEditor::ManagedToolRuntime(toolchain.managedRuntime).Run(
        SagaEditor::ManagedToolId::Packager,
        {"compile-assets", "--project", project.string(),
         "--out", contentRoot.string()}, std::move(request)).process;
    ASSERT_TRUE(process.Succeeded()) << process.standardError;

    SagaEditor::SceneDocument scene(sourceRoot /
        "Samples/StarterArena/Scenes/StarterArena.sagascene");
    ASSERT_TRUE(scene.Load());
    const auto snapshot = SagaEditor::BuildEditorRenderSceneSnapshot(scene);
    ASSERT_TRUE(snapshot.Succeeded());

    RecordingBackend* backend = nullptr;
    SagaEditor::QtRenderHost host([&]
    {
        auto instance = std::make_unique<RecordingBackend>();
        backend = instance.get();
        return instance;
    });
    ASSERT_TRUE(host.Attach(Surface()));
    ASSERT_TRUE(host.LoadScene(snapshot.snapshot, contentRoot));
    EXPECT_EQ(backend->nextMesh, 3U);
    EXPECT_EQ(backend->nextMaterial, 6U);
    ASSERT_TRUE(host.RequestFrame({}));
    EXPECT_EQ(backend->draws, 3U);
    const auto normal = backend->drawMaterials;
    const auto& sceneData = snapshot.snapshot;
    ASSERT_EQ(normal.size(), 3U);
    ASSERT_EQ(sceneData.entities.size(), normal.size());
    const auto handle = [&](std::size_t index)
    {
        return SagaEditor::SceneSelectionId(sceneData.sceneId, sceneData.entities[index].sceneEntityId);
    };
    host.SetHighlightedSelection({handle(0), handle(2), handle(0)});
    ASSERT_TRUE(host.RequestFrame({}));
    ASSERT_EQ(backend->drawMaterials.size(), normal.size());
    EXPECT_NE(backend->drawMaterials[0], normal[0]);
    EXPECT_EQ(backend->drawMaterials[1], normal[1]);
    EXPECT_NE(backend->drawMaterials[2], normal[2]);
    const auto highlighted = backend->drawMaterials;

    ASSERT_TRUE(host.RequestGameCameraFrame());
    EXPECT_EQ(backend->drawMaterials, normal);
    auto stored = sceneData;
    stored.entities[1].inWorld = false;
    ASSERT_TRUE(host.LoadScene(stored, contentRoot));
    ASSERT_TRUE(host.RequestGameCameraFrame());
    ASSERT_EQ(backend->drawMaterials.size(), 2u);
    EXPECT_EQ(backend->drawMaterials[0], normal[0]);
    EXPECT_EQ(backend->drawMaterials[1], normal[2]);
    ASSERT_TRUE(host.LoadScene(sceneData, contentRoot));
    ASSERT_TRUE(host.RequestFrame({}));
    EXPECT_EQ(backend->drawMaterials, highlighted);

    auto other = sceneData;
    other.sceneId += "-other";
    ASSERT_TRUE(host.LoadScene(other, contentRoot));
    EXPECT_EQ(host.LoadedSceneId(), other.sceneId);
    ASSERT_TRUE(host.RequestFrame({}));
    EXPECT_EQ(backend->drawMaterials, normal) << "same entity names in a different scene";
    ASSERT_TRUE(host.LoadScene(sceneData, contentRoot));
    EXPECT_EQ(host.LoadedSceneId(), sceneData.sceneId);
    ASSERT_TRUE(host.RequestFrame({}));
    EXPECT_EQ(backend->drawMaterials, highlighted);

    host.SetHighlightedEntity(sceneData.entities.front().sceneEntityId);
    ASSERT_TRUE(host.RequestFrame({}));
    ASSERT_EQ(backend->drawMaterials.size(), normal.size());
    EXPECT_EQ(backend->drawMaterials[0], highlighted[0]);
    EXPECT_EQ(backend->drawMaterials[2], normal[2]);
    host.SetHighlightedSelection({});
    ASSERT_TRUE(host.RequestFrame({}));
    EXPECT_EQ(backend->drawMaterials, normal);
    EXPECT_EQ(backend->nextMaterial, 6U) << "selection changes reuse uploaded materials";

    // Isolate one cooked mesh and place the centre ray through a triangle interior.
    auto single = sceneData;
    single.entities = {sceneData.entities[1]};
    single.entities.front().worldTransform = {};
    ASSERT_TRUE(host.LoadScene(single, contentRoot));
    const auto checkBounds = [&](const SagaEngine::Math::AffineTransform& world)
    {
        const auto current = host.LayoutMesh(single.entities.front(), 1);
        ASSERT_TRUE(current);
        std::size_t visited = 0;
        host.VisitMeshBounds([&](const std::string& id, const SagaEngine::Math::Aabb3& box)
        {
            ++visited;
            EXPECT_EQ(id, single.entities.front().sceneEntityId);
            for (const auto index : current->indices)
            {
                ASSERT_LT(index, current->positions.size());
                EXPECT_LE(box.DistanceSquared(world.TransformPoint(current->positions[index])), 1.e-8f);
            }
        });
        EXPECT_EQ(visited, 1u);
    };
    checkBounds(single.entities.front().worldTransform);
    auto transformed = single;
    SagaEngine::Math::Transform parentPose, childPose;
    parentPose.position = {20, -7, 9};
    parentPose.scale = {-2, 3, 1};
    childPose.rotation = {0, 0, .38268343f, .92387953f};
    const SagaEngine::Math::AffineTransform stretched = parentPose;
    const SagaEngine::Math::AffineTransform rotated = childPose;
    const auto pose = stretched.CombineWith(rotated);
    transformed.entities.front().worldTransform = pose;
    ASSERT_TRUE(host.LoadScene(transformed, contentRoot));
    checkBounds(pose);
    ASSERT_TRUE(host.LoadScene(single, contentRoot));
    const auto mesh = host.LayoutMesh(single.entities.front(), 1);
    ASSERT_TRUE(mesh);
    ASSERT_TRUE(mesh->localBounds);
    ASSERT_EQ(host.LayoutEntities().size(), 1u);
    EXPECT_EQ(host.LayoutEntities().front().sceneEntityId, single.entities.front().sceneEntityId);
    SagaEditor::ViewportCamera camera;
    float best = 0;
    for (std::size_t i = 2; i < mesh->indices.size(); i += 3)
    {
        const auto a = mesh->positions[mesh->indices[i - 2]];
        const auto b = mesh->positions[mesh->indices[i - 1]];
        const auto c = mesh->positions[mesh->indices[i]];
        const float area = std::abs((b - a).Cross(c - a).z);
        if (area <= best) continue;
        camera.pivot = (a + b + c) * (1.f / 3.f);
        best = area;
    }
    ASSERT_GT(best, 0.f);
    ASSERT_TRUE(host.Pick(320, 180, camera));
    const SagaEditor::SelectableId picked[]{handle(1)};
    auto drag = SagaEditor::SceneTransformSelection::Capture(scene, picked, false);
    ASSERT_TRUE(drag);
    const auto ray = SagaEditor::ScreenToWorldRay(camera, 320, 180, 640, 360);
    EXPECT_FALSE(host.PickSnapTarget(ray, camera, *drag));
    const auto initialBounds = *mesh->localBounds;
    auto layered = single;
    auto behind = single.entities.front();
    behind.sceneEntityId = "unselected-target";
    behind.worldTransform.position += ray.direction * .5f;
    layered.entities.push_back(behind);
    ASSERT_TRUE(host.LoadScene(layered, contentRoot));
    const auto front = host.PickSurface(320, 180, camera);
    ASSERT_TRUE(front);
    EXPECT_EQ(front->entityId, single.entities.front().sceneEntityId);
    const auto target = host.PickSnapTarget(ray, camera, *drag);
    ASSERT_TRUE(target);
    EXPECT_EQ(target->source.instance, 1u);
    ASSERT_TRUE(target->source.localBounds);
    EXPECT_EQ(target->source.world, behind.worldTransform);
    // Two instances of this asset share the same BVH storage after a rebind.
    const auto bound = host.LayoutMesh(layered.entities.front(), 0);
    ASSERT_TRUE(bound);
    EXPECT_EQ(target->source.positions.data(), bound->positions.data());
    EXPECT_EQ(target->source.indices.data(), bound->indices.data());
    EXPECT_NEAR(target->hit.distance, front->distance + .5f, 1.e-4f);
    EXPECT_TRUE(target->source.SurfaceAt(ray, target->hit));
    ASSERT_TRUE(host.LoadScene(single, contentRoot));
    SagaEditor::SceneTransformReadModel delta;
    delta.position[0] = 1000;
    ASSERT_TRUE(drag->Preview(delta));
    EXPECT_EQ(host.PreviewTransforms(*drag), 1u);
    ASSERT_EQ(host.LayoutEntities().size(), 1u);
    EXPECT_EQ(host.LayoutEntities().front().worldTransform, single.entities.front().worldTransform);
    EXPECT_FALSE(host.Pick(320, 180, camera));
    std::size_t previewBounds = 0;
    host.VisitMeshBounds([&](const std::string&, const SagaEngine::Math::Aabb3& box)
    {
        ++previewBounds;
        EXPECT_LE(box.min.x, initialBounds.min.x + 1000.f);
        EXPECT_GE(box.max.x, initialBounds.max.x + 1000.f);
        EXPECT_NEAR(box.min.x, initialBounds.min.x + 1000.f, .01f);
        EXPECT_NEAR(box.max.x, initialBounds.max.x + 1000.f, .01f);
    });
    EXPECT_EQ(previewBounds, 1u);
    host.ClearTransformPreview();
    checkBounds(single.entities.front().worldTransform);
    EXPECT_TRUE(host.Pick(320, 180, camera));
    EXPECT_EQ(host.PreviewTransforms(*drag), 1u);
    drag->ResetPreview();
    EXPECT_EQ(host.PreviewTransforms(*drag), 1u);
    EXPECT_TRUE(host.Pick(320, 180, camera));

    // Many instances sharing one mesh. Two coincide on the centre ray.
    // The first click and subsequent indexed picks must agree on the tie.
    auto many = single;
    for (int i = 1; i < 127; ++i)
    {
        auto copy = single.entities.front();
        copy.sceneEntityId = "distant-" + std::to_string(i);
        copy.worldTransform.position.x = (i % 2 ? -1.f : 1.f) * (10000.f + 10.f * i);
        many.entities.push_back(copy);
    }
    auto peer = single.entities.front();
    peer.sceneEntityId = "indexed-peer";
    many.entities.push_back(peer);
    ASSERT_TRUE(host.LoadScene(many, contentRoot));
    const auto& originalId = single.entities.front().sceneEntityId;
    EXPECT_EQ(host.Pick(320, 180, camera), originalId);
    ASSERT_TRUE(drag->Preview(delta));
    ASSERT_EQ(host.PreviewTransforms(*drag), 1u);
    // Build the index during a drag, then return to the original pose.
    auto shifted = camera;
    shifted.pivot.x += 1000.f;
    EXPECT_EQ(host.Pick(320, 180, shifted), originalId);
    EXPECT_EQ(host.Pick(320, 180, camera), peer.sceneEntityId);
    const auto shiftedRay = SagaEditor::ScreenToWorldRay(shifted, 320, 180, 640, 360);
    EXPECT_FALSE(host.PickSnapTarget(shiftedRay, shifted, *drag));
    host.ClearTransformPreview();
    drag->ResetPreview();
    EXPECT_FALSE(host.Pick(320, 180, shifted));
    EXPECT_EQ(host.Pick(320, 180, camera), originalId);
    const auto snapPeer = host.PickSnapTarget(ray, camera, *drag);
    ASSERT_TRUE(snapPeer);
    EXPECT_EQ(snapPeer->source.instance, many.entities.size() - 1);

    // Move one instance while keeping the warm selection, draw list and pick tree.
    ASSERT_TRUE(host.RequestFrame(camera));
    const auto builds = host.Status().pickIndexBuilds;
    ASSERT_GT(builds, 0u);
    const auto views = host.Status().viewBuilds;
    const auto changes = host.Status().refreshedTransforms;
    host.SetHighlightedEntity(originalId);
    many.entities.front().worldTransform.position.x = 1000.f;
    ASSERT_TRUE(host.LoadScene(many, contentRoot));
    EXPECT_EQ(host.Pick(320, 180, camera), peer.sceneEntityId);
    EXPECT_EQ(host.Pick(320, 180, shifted), originalId);
    EXPECT_EQ(host.Pick(320, 180, camera), peer.sceneEntityId);
    ASSERT_TRUE(host.RequestFrame(camera));
    EXPECT_FLOAT_EQ(backend->firstModelX, 1000.f);
    ASSERT_EQ(backend->drawMaterials.size(), many.entities.size());
    EXPECT_NE(backend->drawMaterials.front(), backend->drawMaterials.back());
    ASSERT_TRUE(host.LoadScene(many, contentRoot));
    ASSERT_TRUE(host.RequestFrame(camera));
    EXPECT_EQ(host.Status().refreshedTransforms, changes + 1);
    EXPECT_EQ(host.Status().pickIndexBuilds, builds);
    EXPECT_EQ(host.Status().viewBuilds, views);

    many.entities.front().sceneEntityId = "replacement";
    ASSERT_TRUE(host.LoadScene(many, contentRoot));
    ASSERT_TRUE(host.RequestFrame(camera));
    EXPECT_EQ(host.Status().viewBuilds, views + 1);
    EXPECT_EQ(host.Pick(320, 180, shifted), many.entities.front().sceneEntityId);
    ASSERT_EQ(backend->drawMaterials.size(), many.entities.size());
    EXPECT_EQ(backend->drawMaterials.front(), backend->drawMaterials.back());
    ASSERT_TRUE(host.LoadScene(other, contentRoot));
    EXPECT_FALSE(host.PickSnapTarget(ray, camera, *drag));
    EXPECT_EQ(host.PreviewTransforms(*drag), 0u);
    EXPECT_EQ(backend->nextMesh, 3u);
    EXPECT_EQ(backend->nextMaterial, 6u);
    host.Destroy();
    CheckFoldlightView(contentRoot);

    std::error_code ignored;
    fs::remove_all(contentRoot, ignored);
}

TEST(StarterArenaViewportRenderIntegrationTests, RealBackendProducesNonClearPixelsAndResizes)
{
    if (!std::getenv("SAGA_REQUIRE_REAL_VIEWPORT_RENDER"))
        GTEST_SKIP() << "Set SAGA_REQUIRE_REAL_VIEWPORT_RENDER=1 on a graphics-capable desktop.";

    int argc = 1;
    char applicationName[] = "SagaViewportIntegration";
    char* argv[] = {applicationName, nullptr};
    std::unique_ptr<QApplication> ownedApplication;
    if (!QApplication::instance()) ownedApplication = std::make_unique<QApplication>(argc, argv);

    QWidget window;
    window.resize(640, 360);
    window.setAttribute(Qt::WA_NativeWindow);
    window.show();
    QApplication::processEvents();

    SagaEditor::QtRenderSurface surface;
    surface.width = 640;
    surface.height = 360;
#if defined(Q_OS_WIN)
    surface.native.backend = Saga::NativeWindowBackend::Win32;
    surface.native.window = reinterpret_cast<void*>(window.winId());
#elif defined(Q_OS_MACOS)
    surface.native.backend = Saga::NativeWindowBackend::Cocoa;
    surface.native.window = reinterpret_cast<void*>(window.winId());
#elif defined(Q_OS_LINUX)
    if (QGuiApplication::platformName() != QStringLiteral("xcb"))
        GTEST_SKIP() << "The real Linux integration requires the Qt xcb platform.";
    auto* native = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    ASSERT_NE(native, nullptr);
    surface.native.backend = Saga::NativeWindowBackend::X11;
    surface.native.display = native->display();
    surface.native.xcbConnection = native->connection();
    surface.native.windowId = static_cast<uintptr_t>(window.winId());
#else
    GTEST_SKIP() << "No native surface adapter is available on this platform.";
#endif

    namespace fs = std::filesystem;
    const auto sourceRoot = TestSourceRoot();
    const auto contentRoot = fs::temp_directory_path() /
        ("saga-real-viewport-content-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto toolchain = SagaEditor::ResolveEditorToolchain();
    SagaEditor::ToolProcessRequest request;
    request.timeout = std::chrono::seconds(30);
    const auto process = SagaEditor::ManagedToolRuntime(toolchain.managedRuntime).Run(
        SagaEditor::ManagedToolId::Packager,
        {"compile-assets", "--project",
         (sourceRoot / "Samples/StarterArena/StarterArena.sagaproj").string(),
         "--out", contentRoot.string()}, std::move(request)).process;
    ASSERT_TRUE(process.Succeeded()) << process.standardError;
    SagaEditor::SceneDocument scene(sourceRoot /
        "Samples/StarterArena/Scenes/StarterArena.sagascene");
    ASSERT_TRUE(scene.Load());
    const auto snapshot = SagaEditor::BuildEditorRenderSceneSnapshot(scene);
    ASSERT_TRUE(snapshot.Succeeded());

    SagaEditor::QtRenderHost host;
    ASSERT_TRUE(host.Attach(surface));
    ASSERT_TRUE(host.LoadScene(snapshot.snapshot, contentRoot));
    SagaEditor::ViewportCamera camera;
    camera.pivot = {0.0f, 1.0f, 0.0f};
    camera.orbitRadius = 10.0f;
    camera.pitchRadians = -0.25;
    const auto first = host.CaptureFrame(camera);
    ASSERT_TRUE(first.has_value());
    EXPECT_TRUE(first->HasMeaningfulPixels());
    host.SetComposition({SagaEditor::CameraAspect::Landscape16x9, true, true});
    ASSERT_TRUE(host.RequestFrame(camera));
    window.resize(800, 450);
    QApplication::processEvents();
    host.Resize(800, 450, 1.0f);
    ASSERT_TRUE(host.RequestFrame(camera));
    if (host.HasGameCamera())
    {
        ASSERT_TRUE(host.RequestGameCameraFrame());
    }
    for (const auto& diagnostic : host.Status().diagnostics)
        EXPECT_NE(diagnostic, "EditorRender.OverlayUnavailable");
    const auto resized = host.CaptureFrame(camera);
    ASSERT_TRUE(resized.has_value());
    EXPECT_EQ(resized->width, 800U);
    EXPECT_EQ(resized->height, 450U);
    EXPECT_TRUE(resized->HasMeaningfulPixels());
    host.Destroy();

    std::error_code ignored;
    fs::remove_all(contentRoot, ignored);
}
