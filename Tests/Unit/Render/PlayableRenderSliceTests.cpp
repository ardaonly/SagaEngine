// SPDX-License-Identifier: MPL-2.0
/// @file PlayableRenderSliceTests.cpp
/// @brief Verifies the smallest sandbox render scene reaches backend submit.

#include "SagaEngine/Render/RenderSubsystem.h"
#include "SagaEngine/Math/HeightField.h"
#include "SagaEngine/Render/Materials/TerrainTileCache.h"
#include <algorithm>
#include <chrono>
#include <future>
#include <stdexcept>
#include <thread>
#include "SagaSandbox/Render/PlayableRenderSlice.h"
#include "SagaSandbox/Core/ScenarioRegistry.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace
{

namespace Math = SagaEngine::Math;
namespace Render = SagaEngine::Render;
namespace Backend = SagaEngine::Render::Backend;
namespace Scene = SagaEngine::Render::Scene;
namespace World = SagaEngine::Render::World;
namespace Slice = SagaSandbox::Render;

class PlayableSliceBackend final : public Backend::IRenderBackend
{
public:
    bool Initialize(const Backend::SwapchainDesc&) override { return true; }
    void Shutdown() override {}
    void OnResize(std::uint32_t, std::uint32_t) override {}

    World::MeshId CreateMesh(const Render::MeshAsset& asset) override
    {
        EXPECT_EQ(std::this_thread::get_id(),owner);
        ++createMeshCalls;
        lastMeshVertexCount = asset.lods[0].vertexCountHint;
        lastMeshIndexCount = asset.lods[0].indexCountHint;
        return (failMeshCreate || createMeshCalls == failMeshAt) ? World::MeshId::kInvalid
                              : static_cast<World::MeshId>(nextMesh++);
    }

    World::MaterialId CreateMaterial(
        const Render::MaterialRuntime& runtime) override
    {
        ++createMaterialCalls;
        lastMaterialAlbedo =
            runtime.textures[static_cast<std::size_t>(
                Render::MaterialTextureSlot::Albedo)];
        return failMaterialCreate ? World::MaterialId::kInvalid
                                  : static_cast<World::MaterialId>(
                                        nextMaterial++);
    }

    void DestroyMesh(World::MeshId) override { ++destroyMeshCalls; }
    void DestroyMaterial(World::MaterialId) override
    {
        ++destroyMaterialCalls;
    }

    Render::TextureHandle CreateTexture(
        std::uint32_t width,
        std::uint32_t height,
        const std::uint8_t* rgba) override
    {
        ++createTextureCalls;
        lastTextureWidth = width;
        lastTextureHeight = height;
        lastTextureHadData = rgba != nullptr;
        return failTextureCreate ? Render::TextureHandle::kInvalid
                                 : static_cast<Render::TextureHandle>(
                                       nextTexture++);
    }

    void DestroyTexture(Render::TextureHandle) override
    {
        ++destroyTextureCalls;
    }

    void BeginFrame() override
    {
        ++beginFrameCalls;
        lastSubmitDrawCounts.clear();
        lastSubmittedItems.clear();
    }

    void Submit(const Scene::Camera&, const Scene::RenderView& view) override
    {
        ++submitCalls;
        lastSubmitDrawCounts.push_back(view.DrawCount());
        lastSubmittedItems = view.drawItems;
    }

    void EndFrame() override { ++endFrameCalls; }

    const std::thread::id owner = std::this_thread::get_id();
    std::uint32_t failMeshAt = 0;
    bool failMeshCreate = false;
    bool failMaterialCreate = false;
    bool failTextureCreate = false;

    std::uint32_t nextMesh = 10u;
    std::uint32_t nextMaterial = 20u;
    std::uint32_t nextTexture = 30u;

    std::uint32_t createMeshCalls = 0;
    std::uint32_t createMaterialCalls = 0;
    std::uint32_t createTextureCalls = 0;
    std::uint32_t destroyMeshCalls = 0;
    std::uint32_t destroyMaterialCalls = 0;
    std::uint32_t destroyTextureCalls = 0;
    std::uint32_t beginFrameCalls = 0;
    std::uint32_t submitCalls = 0;
    std::uint32_t endFrameCalls = 0;

    std::uint32_t lastMeshVertexCount = 0;
    std::uint32_t lastMeshIndexCount = 0;
    std::uint32_t lastTextureWidth = 0;
    std::uint32_t lastTextureHeight = 0;
    bool lastTextureHadData = false;
    Render::TextureHandle lastMaterialAlbedo =
        Render::TextureHandle::kInvalid;
    std::vector<std::size_t> lastSubmitDrawCounts;
    std::vector<Scene::DrawItem> lastSubmittedItems;
};

} // namespace

TEST(PlayableRenderSlice, BuildsResourcesWorldCameraAndSubmitsOneDraw)
{
    World::RenderWorld world;
    PlayableSliceBackend backend;

    const auto scene = Slice::CreatePlayableRenderSliceScene(backend, world);
    ASSERT_TRUE(scene.IsValid());
    EXPECT_EQ(world.LiveCount(), 1u);

    EXPECT_EQ(backend.createMeshCalls, 1u);
    EXPECT_EQ(backend.createTextureCalls, 1u);
    EXPECT_EQ(backend.createMaterialCalls, 1u);
    EXPECT_EQ(backend.lastMeshVertexCount, 24u);
    EXPECT_EQ(backend.lastMeshIndexCount, 36u);
    EXPECT_EQ(backend.lastTextureWidth, 64u);
    EXPECT_EQ(backend.lastTextureHeight, 64u);
    EXPECT_TRUE(backend.lastTextureHadData);
    EXPECT_EQ(backend.lastMaterialAlbedo, scene.resources.texture);

    Render::RenderSubsystem subsystem(world, backend);
    (void)subsystem.AddCamera(Render::CameraRole::Main, scene.camera);
    subsystem.ExecuteFrame(Scene::FrameContext{});

    EXPECT_EQ(backend.beginFrameCalls, 1u);
    EXPECT_EQ(backend.submitCalls, 1u);
    EXPECT_EQ(backend.endFrameCalls, 1u);
    ASSERT_EQ(backend.lastSubmitDrawCounts.size(), 1u);
    EXPECT_EQ(backend.lastSubmitDrawCounts[0], 1u);
    EXPECT_EQ(subsystem.LastFrameStats().totalDrawn, 1u);

    ASSERT_EQ(backend.lastSubmittedItems.size(), 1u);
    EXPECT_EQ(backend.lastSubmittedItems[0].entity, scene.entity);
    EXPECT_EQ(backend.lastSubmittedItems[0].mesh, scene.resources.mesh);
    EXPECT_EQ(backend.lastSubmittedItems[0].material,
              scene.resources.material);
}

TEST(PlayableRenderSlice, HiddenEntityIsCulledBeforeBackendDraw)
{
    World::RenderWorld world;
    PlayableSliceBackend backend;
    const auto scene = Slice::CreatePlayableRenderSliceScene(backend, world);
    ASSERT_TRUE(scene.IsValid());
    ASSERT_TRUE(world.SetVisible(scene.entity, false));

    Render::RenderSubsystem subsystem(world, backend);
    (void)subsystem.AddCamera(Render::CameraRole::Main, scene.camera);
    subsystem.ExecuteFrame(Scene::FrameContext{});

    EXPECT_EQ(backend.submitCalls, 1u);
    ASSERT_EQ(backend.lastSubmitDrawCounts.size(), 1u);
    EXPECT_EQ(backend.lastSubmitDrawCounts[0], 0u);
    EXPECT_EQ(subsystem.LastFrameStats().totalVisited, 1u);
    EXPECT_EQ(subsystem.LastFrameStats().totalDrawn, 0u);
    EXPECT_EQ(subsystem.LastFrameStats().totalCulledHidden, 1u);
}

TEST(PlayableRenderSlice, InvalidMeshOrMaterialDoesNotReachBackendDraw)
{
    World::RenderWorld world;
    PlayableSliceBackend backend;

    World::RenderEntity missingMesh{};
    missingMesh.mesh = World::MeshId::kInvalid;
    missingMesh.material = static_cast<World::MaterialId>(22u);
    missingMesh.boundsRadius = 0.5f;
    const auto missingMeshId = world.Create(missingMesh);
    ASSERT_NE(missingMeshId, World::RenderEntityId::kInvalid);

    World::RenderEntity missingMaterial{};
    missingMaterial.mesh = static_cast<World::MeshId>(11u);
    missingMaterial.material = World::MaterialId::kInvalid;
    missingMaterial.boundsRadius = 0.5f;
    const auto missingMaterialId = world.Create(missingMaterial);
    ASSERT_NE(missingMaterialId, World::RenderEntityId::kInvalid);

    Render::RenderSubsystem subsystem(world, backend);
    (void)subsystem.AddCamera(
        Render::CameraRole::Main,
        Slice::MakePlayableMainCamera());
    subsystem.ExecuteFrame(Scene::FrameContext{});

    EXPECT_EQ(backend.submitCalls, 1u);
    ASSERT_EQ(backend.lastSubmitDrawCounts.size(), 1u);
    EXPECT_EQ(backend.lastSubmitDrawCounts[0], 0u);
    EXPECT_EQ(subsystem.LastFrameStats().totalVisited, 2u);
    EXPECT_EQ(subsystem.LastFrameStats().totalDrawn, 0u);
}

TEST(PlayableRenderSlice, EntityTransformReachesSubmittedModelMatrix)
{
    World::RenderWorld world;
    PlayableSliceBackend backend;
    const auto scene = Slice::CreatePlayableRenderSliceScene(backend, world);
    ASSERT_TRUE(scene.IsValid());

    Math::Transform transform{};
    transform.position = {0.25f, 0.5f, -0.25f};
    transform.scale = {2.0f, 3.0f, 4.0f};
    ASSERT_TRUE(world.SetTransform(scene.entity, transform));

    Render::RenderSubsystem subsystem(world, backend);
    (void)subsystem.AddCamera(Render::CameraRole::Main, scene.camera);
    subsystem.ExecuteFrame(Scene::FrameContext{});

    ASSERT_EQ(backend.lastSubmittedItems.size(), 1u);
    const auto& model = backend.lastSubmittedItems[0].model;
    EXPECT_FLOAT_EQ(model.At(0, 0), 2.0f);
    EXPECT_FLOAT_EQ(model.At(1, 1), 3.0f);
    EXPECT_FLOAT_EQ(model.At(2, 2), 4.0f);
    EXPECT_FLOAT_EQ(model.At(0, 3), 0.25f);
    EXPECT_FLOAT_EQ(model.At(1, 3), 0.5f);
    EXPECT_FLOAT_EQ(model.At(2, 3), -0.25f);
}

TEST(PlayableRenderSlice, MaterialUploadFailureCleansAcceptedResources)
{
    PlayableSliceBackend backend;
    backend.failMaterialCreate = true;

    auto resources = Slice::CreatePlayableRenderSliceResources(backend);

    EXPECT_FALSE(resources.IsValid());
    EXPECT_EQ(resources.mesh, World::MeshId::kInvalid);
    EXPECT_EQ(resources.material, World::MaterialId::kInvalid);
    EXPECT_EQ(resources.texture, Render::TextureHandle::kInvalid);
    EXPECT_EQ(backend.createMeshCalls, 1u);
    EXPECT_EQ(backend.createTextureCalls, 1u);
    EXPECT_EQ(backend.createMaterialCalls, 1u);
    EXPECT_EQ(backend.destroyMeshCalls, 1u);
    EXPECT_EQ(backend.destroyTextureCalls, 1u);
    EXPECT_EQ(backend.destroyMaterialCalls, 0u);
}

// Poll with zero simulation time. Background progress must not move the actor.
static bool WaitForUploads(SagaSandbox::ScenarioManager& manager,
                           PlayableSliceBackend& backend, std::uint32_t target)
{
    const auto end = std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while (backend.createMeshCalls < target && std::chrono::steady_clock::now() < end)
    {
        const auto before = backend.createMeshCalls;
        manager.Update(0,0);
        EXPECT_LE(backend.createMeshCalls-before,2u);
        std::this_thread::yield();
    }
    return backend.createMeshCalls >= target;
}

TEST(TerrainLab, FixedTicksStreamOnlyNewTilesAndKeepTheCameraRelativeToTheActor)
{
    PlayableSliceBackend backend;
    SagaSandbox::ScenarioManager manager;
    SagaSandbox::ScenarioRegistry::RegisterAll(manager);
    SagaSandbox::ScenarioContext context{};
    context.renderBackend = &backend;
    manager.SetContext(context);
    ASSERT_TRUE(manager.Init("terrain_lab"));
    ASSERT_EQ(backend.createMeshCalls,10u); // Nine tiles and the actor.
    EXPECT_EQ(backend.lastMeshVertexCount,1089u);
    EXPECT_EQ(backend.lastMeshIndexCount,6144u);
    float previousX = 0;
    int shifts = 0;
    for (int frame = 0; frame < 2048; ++frame)
    {
        const auto before = backend.createMeshCalls;
        manager.Update(1.f/64,frame);
        EXPECT_LE(backend.createMeshCalls-before,2u);
        if ((frame+1)%256 == 128)
        {
            ASSERT_TRUE(WaitForUploads(manager,backend,before+3));
        }
        Scene::Camera camera;
        Scene::RenderView view;
        manager.PrepareRender(camera,view);
        ASSERT_GT(view.DrawCount(),1u);
        const auto actor = view.drawItems.back().model.TransformPoint({});
        EXPECT_NEAR(camera.position.x,actor.x,.0001f);
        EXPECT_NEAR(camera.position.y-actor.y,9,.0001f);
        EXPECT_NEAR(camera.position.z-actor.z,13,.0001f);
        EXPECT_LT(std::abs(actor.x),32.f);
        if (frame)
        {
            const bool shifted = previousX > actor.x;
            if (shifted) ++shifts;
            EXPECT_FLOAT_EQ(actor.x-previousX+(shifted ? 32.f : 0.f),.125f);
        }
        previousX = actor.x;
        EXPECT_EQ(backend.createMeshCalls-backend.destroyMeshCalls,10u);
    }
    // The first camera snap puts the origin 16 m ahead of the starting point.
    EXPECT_EQ(shifts,7);
    EXPECT_EQ(backend.createMeshCalls,10u+8u*3u);
    manager.Shutdown();
    EXPECT_EQ(backend.destroyMeshCalls,backend.createMeshCalls);
    EXPECT_EQ(backend.destroyMaterialCalls,backend.createMaterialCalls);
    EXPECT_EQ(backend.destroyTextureCalls,backend.createTextureCalls);
}

TEST(TerrainLab, FailedUploadReleasesPendingMeshesAndPreservesThePreviousWindow)
{
    for (auto failure : {5u,12u})
    {
        PlayableSliceBackend backend;
        backend.failMeshAt = failure;
        SagaSandbox::ScenarioManager manager;
        SagaSandbox::ScenarioRegistry::RegisterAll(manager);
        SagaSandbox::ScenarioContext context{};
        context.renderBackend = &backend;
        manager.SetContext(context);
        const bool initialized = manager.Init("terrain_lab");
        ASSERT_EQ(initialized,failure == 12u);
        if (initialized)
        {
            for (int frame = 0; frame < 256; ++frame) manager.Update(1.f/64,frame);
            ASSERT_TRUE(WaitForUploads(manager,backend,failure));
            EXPECT_EQ(backend.destroyMeshCalls,1u);
            Scene::Camera camera;
            Scene::RenderView view;
            manager.PrepareRender(camera,view);
            EXPECT_GT(view.DrawCount(),1u);
        }
        EXPECT_EQ(backend.createMeshCalls,failure);
        manager.Shutdown();
        EXPECT_EQ(backend.destroyMeshCalls+1,backend.createMeshCalls);
        EXPECT_EQ(backend.destroyMaterialCalls,backend.createMaterialCalls);
        EXPECT_EQ(backend.destroyTextureCalls,backend.createTextureCalls);
    }
}

TEST(TerrainLab, FallingAndLandingUseFixedTicksEvenWhenFramesAreBatched)
{
    Math::FractalNoise noise{871};
    noise.frequency = .018;
    const Math::TerrainGrid grid{1024000000,-1024000000,33,33,1,0,6};
    const auto field = Math::HeightField::Generate(noise,grid);
    ASSERT_TRUE(field);
    const auto start = field->Sample(1024000016.,-1023999984.);
    ASSERT_TRUE(start);
    std::vector<float> reference;
    for (int batch : {1,4})
    {
        PlayableSliceBackend backend;
        SagaSandbox::ScenarioManager manager;
        SagaSandbox::ScenarioRegistry::RegisterAll(manager);
        SagaSandbox::ScenarioContext context{};
        context.renderBackend = &backend;
        manager.SetContext(context);
        ASSERT_TRUE(manager.Init("terrain_lab"));
        int contacts = 0;
        for (int tick = batch; tick <= 96; tick += batch)
        {
            manager.Update(float(batch)/64,tick/batch);
            Scene::Camera camera;
            Scene::RenderView view;
            manager.PrepareRender(camera,view);
            ASSERT_GT(view.DrawCount(),1u);
            const float foot = view.drawItems.back().model.TransformPoint({}).y-.5f;
            const auto ground = field->Sample(1024000016.+tick*.125,-1023999984.);
            ASSERT_TRUE(ground);
            EXPECT_GE(foot+1e-6f,ground->height);
            if (tick == 4)
            {
                EXPECT_LT(foot,start->height+2.);
                EXPECT_GT(foot,start->height+1.9);
            }
            if (std::abs(foot-ground->height) < 1e-6f) ++contacts;
            if (batch == 1) reference.push_back(foot);
            else EXPECT_EQ(foot,reference[tick-1]);
        }
        EXPECT_GT(contacts,0);
        manager.Shutdown();
    }
}

TEST(TerrainTileCache, DeduplicatesPendingJobsAndRejectsStaleGenerations)
{
    using Cache = Render::TerrainTileCache;
    SagaEngine::Core::JobSystem jobs(1);
    Cache cache(jobs,3,1);
    const Math::TerrainGrid layout{0,0,5,5,1,0,4};
    cache.Reset({123},layout);
    // Hold the worker so pending requests cannot complete during reset.
    std::promise<void> gate;
    const auto release = gate.get_future().share();
    jobs.Schedule([release] { (void)release.wait_for(std::chrono::seconds(5)); });
    EXPECT_EQ(cache.Request(0,0).status,Cache::Status::Pending);
    EXPECT_EQ(cache.Request(0,0).status,Cache::Status::Pending);
    EXPECT_EQ(cache.Request(4,0).status,Cache::Status::Pending);
    EXPECT_EQ(cache.InFlight(),1u);
    EXPECT_EQ(cache.Scheduled(),1u);
    cache.Reset({321},layout);
    EXPECT_EQ(cache.Size(),0u);
    EXPECT_EQ(cache.Request(0,0).status,Cache::Status::Pending);
    EXPECT_EQ(cache.Scheduled(),1u);
    gate.set_value();
    jobs.WaitForAll();
    const auto ready = cache.Request(0,0,true);
    ASSERT_TRUE(ready.mesh);
    EXPECT_EQ(cache.Scheduled(),2u);
    const auto expected = Math::HeightField::Generate({321},layout);
    ASSERT_TRUE(expected);
    EXPECT_TRUE(std::equal(expected->Heights().begin(),expected->Heights().end(),
                           ready.mesh->Surface().Heights().begin()));
}

TEST(TerrainTileCache, ReusesMeshesAndEvictsLeastRecentlyUsedWithoutInvalidatingOwners)
{
    using Cache = Render::TerrainTileCache;
    SagaEngine::Core::JobSystem jobs(1);
    Cache cache(jobs,2);
    cache.Reset({1},{0,0,3,3});
    const auto a = cache.Request(0,0,true).mesh;
    const auto b = cache.Request(2,0,true).mesh;
    ASSERT_TRUE(a && b);
    EXPECT_EQ(cache.Request(0,0).mesh,a);
    ASSERT_TRUE(cache.Request(4,0,true).mesh);
    EXPECT_EQ(cache.Size(),2u);
    EXPECT_EQ(cache.Request(0,0).mesh,a);
    EXPECT_EQ(cache.Scheduled(),3u);
    const auto rebuilt = cache.Request(2,0,true).mesh;
    ASSERT_TRUE(rebuilt);
    EXPECT_NE(rebuilt,b);
    EXPECT_EQ(rebuilt->HeightAt(3,1),b->HeightAt(3,1));
    EXPECT_EQ(cache.Scheduled(),4u);
    cache.Reset({1},{0,0,3,3,0});
    EXPECT_EQ(cache.Request(0,0,true).status,Cache::Status::Failed);
}

TEST(TerrainLab, BatchedTicksShareOneUploadBudgetAndShutdownReleasesPendingMeshes)
{
    PlayableSliceBackend backend;
    SagaSandbox::ScenarioManager manager;
    SagaSandbox::ScenarioRegistry::RegisterAll(manager);
    SagaSandbox::ScenarioContext context{};
    context.renderBackend = &backend;
    manager.SetContext(context);
    ASSERT_TRUE(manager.Init("terrain_lab"));
    for (int i = 0; i < 16; ++i)
    {
        const auto before = backend.createMeshCalls;
        manager.Update(8.f/64,i);
        EXPECT_LE(backend.createMeshCalls-before,2u);
    }
    ASSERT_TRUE(WaitForUploads(manager,backend,11));
    EXPECT_GT(backend.createMeshCalls,10u);
    EXPECT_LT(backend.createMeshCalls,13u);
    EXPECT_EQ(backend.destroyMeshCalls,0u);
    manager.Shutdown();
    EXPECT_EQ(backend.createMeshCalls,backend.destroyMeshCalls);
}

TEST(TerrainTileCache, QueuedBuildCanOutliveTheCache)
{
    using Cache = Render::TerrainTileCache;
    SagaEngine::Core::JobSystem jobs(1);
    EXPECT_THROW((void)Cache(jobs,0),std::invalid_argument);
    std::promise<void> gate;
    const auto release = gate.get_future().share();
    jobs.Schedule([release] { (void)release.wait_for(std::chrono::seconds(5)); });
    {
        Cache cache(jobs);
        cache.Reset({42},{0,0,9,9});
        EXPECT_EQ(cache.Request(-8,-8).status,Cache::Status::Pending);
    }
    gate.set_value();
    jobs.WaitForAll();
    EXPECT_EQ(jobs.GetPendingJobCount(),0u);
}
