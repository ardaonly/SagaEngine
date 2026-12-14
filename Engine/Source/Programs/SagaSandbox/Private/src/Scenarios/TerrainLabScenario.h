// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaSandbox/Core/IScenario.h"
#include "SagaSandbox/Render/PlayableRenderSlice.h"
#include "SagaEngine/Render/Materials/TerrainMesh.h"
#include "SagaEngine/Simulation/SimulationTick.h"
#include "SagaEngine/Simulation/TerrainMotion.h"
#include "SagaEngine/Simulation/WorldPartitionSystem.h"

#if defined(SAGA_SANDBOX_JOLT)
#include "SagaEngine/Physics/TerrainColliderStream.h"
#include <optional>
#endif

#include <imgui.h>
#include <array>
#include <cmath>
#include <map>
#include <utility>

namespace SagaSandbox
{
/// A roaming fixed-tick actor, with one 32 m terrain tile per partition zone.
/// Sweep fixed-tick XZ before committing the resolved position to the partition.
class TerrainLabScenario final : public IScenario
{
    using MeshId = SagaEngine::Render::World::MeshId;
    using MaterialId = SagaEngine::Render::World::MaterialId;
    using TileKey = std::pair<std::int64_t,std::int64_t>;
    struct Tile
    {
        SagaEngine::Render::TerrainMesh terrain;
        MeshId mesh;
    };
    using Tiles = std::map<TileKey, Tile>;
    static constexpr int side = 32;
    static constexpr std::uint32_t actor = 1;

public:
    static constexpr ScenarioDescriptor kDescriptor{
        "terrain_lab", "Terrain Lab", "Render",
        "Follow a fixed-tick actor across procedural terrain, partition cells and camera origins."};

    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
    void OnAttach(const ScenarioContext& ctx) override { backend_ = ctx.renderBackend; }

    bool OnInit() override
    {
        if (!backend_ || !partition_.TryConfigure({side,4,1})) return false;
        marker_ = Render::CreatePlayableRenderSliceResources(*backend_);
        if (!marker_.IsValid()) return false;
        auto ground = Render::BuildPlayableMaterialRuntime(SagaEngine::Render::TextureHandle::kInvalid);
        ground.materialId = 2;
        ground.baseColor = ground.vectors[0] = {.28f,.63f,.36f,1.f};
        ground_ = backend_->CreateMaterial(ground);
        if (ground_ == MaterialId::kInvalid || !Restart())
        {
            OnShutdown();
            return false;
        }
        return true;
    }

    void OnUpdate(float dt, std::uint64_t) override
    {
        using namespace SagaEngine::Math::Deterministic;
        if (restart_)
        {
            restart_ = false;
            failed_ = !Restart();
        }
        if (failed_ || paused_ || !std::isfinite(dt)) return;
        const auto ticks = clock_.Advance(dt);
        const FixedVec3 direction{dx_*kFixed16Scale,0,dz_*kFixed16Scale};
        for (std::uint32_t i = 0; i < ticks; ++i)
        {
            std::array<const SagaEngine::Math::HeightField*,9> surfaces{};
            if (tiles_.size() != surfaces.size()) { failed_ = true; return; }
            std::size_t n = 0;
            for (const auto& entry : tiles_) surfaces[n++] = &entry.second.terrain.Surface();
            auto next = motion_;
            auto feet = vertical_;
            const auto move = feet.Move(next,surfaces,direction,speed_*kFixed16Scale,
                                        clock_.TickRate(),jump_,config_);
            if (!move || !partition_.UpdateFixedPosition(actor,next.position))
            {
                failed_ = true;
                return;
            }
            motion_ = next;
            vertical_ = feet;
            blocked_ = move->blocked;
            jump_ = false;
            if (!Refresh()) { failed_ = true; return; }
#if defined(SAGA_SANDBOX_JOLT)
            physics_->Tick(display_);
#endif
        }
    }

    // Support both sandbox hosts while drawable aspect is being introduced.
    // Each host overrides exactly one of these two virtual signatures.
    void OnPrepareRender(SagaEngine::Render::Scene::Camera& camera,
                         SagaEngine::Render::Scene::RenderView& view)
    {
        OnPrepareRender(camera,view,16.f/9.f);
    }

    void OnPrepareRender(SagaEngine::Render::Scene::Camera& camera,
                         SagaEngine::Render::Scene::RenderView& view, float aspect)
    {
        using namespace SagaEngine::Math;
        using SagaEngine::Render::Scene::DrawItem;
        if (tiles_.empty() || !(aspect > 0) || !std::isfinite(aspect)) return;
        const Vec3d eye = display_ + Vec3d{0,9,13};
        camera.projection = Mat4::PerspectiveRH_ZO(1.0472f,aspect,.1f,100.f);
        const auto facing = Quat::FromToRotation(Vec3::Forward(), {0,-9,-13});
        if (!camera.SetRebasedWorldView(origin_,eye,facing,side)) return;

        view.lighting.directionalEnabled = true;
        view.lighting.directional = {{.36f,-.8f,.48f},{1.f,.96f,.86f},1.2f};
        view.lighting.ambient = {{.72f,.84f,1.f},.42f};
        for (const auto& entry : tiles_)
        {
            const auto& tile = entry.second;
            const auto anchor = tile.terrain.Anchor();
            const auto& box = tile.terrain.Asset().rootBounds;
            const Vec3d c = anchor + Vec3d{box.centre.x,box.centre.y,box.centre.z};
            const Vec3d h{box.halfExtents.x,box.halfExtents.y,box.halfExtents.z};
            const auto bounds = WorldAabb{c-h,c+h}.ToLocal(origin_);
            const auto local = origin_.ToLocal(anchor);
            if (!local || !bounds || !camera.frustum.IntersectsAabb(bounds->min,bounds->max)) continue;
            DrawItem item{};
            item.mesh = tile.mesh;
            item.material = ground_;
            item.model = Mat4::FromTranslation(*local);
            view.drawItems.push_back(item);
        }
#if defined(SAGA_SANDBOX_JOLT)
        if (physics_)
        {
            if (const auto model = physics_->CubeModel(origin_))
            {
                DrawItem item{};
                item.mesh = marker_.mesh;
                item.material = marker_.material;
                item.model = *model;
                view.drawItems.push_back(item);
            }
        }
#endif
        if (const auto local = origin_.ToLocal(display_))
        {
            DrawItem item{};
            item.mesh = marker_.mesh;
            item.material = marker_.material;
            item.model = Mat4::FromTranslation(*local);
            view.drawItems.push_back(item);
        }
    }

    void OnRenderDebugUI() override
    {
        ImGui::SetNextWindowSize({390,455}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Terrain Lab"))
        {
            if (failed_) ImGui::TextUnformatted("Update failed. Restart to retry.");
            ImGui::Checkbox("Pause", &paused_);
            ImGui::SameLine();
            if (ImGui::Button("Restart")) restart_ = true;
            ImGui::SameLine();
            if (ImGui::Button("Jump") && vertical_.grounded) jump_ = true;
            ImGui::Text("%s   Foot Y %.2f   VY %.2f", vertical_.grounded ? "Grounded" : "Airborne",
                        vertical_.footY,vertical_.velocityY);
            ImGui::SliderInt("Speed (m/s)", &speed_,0,24);
            ImGui::SliderFloat("Slope limit", &config_.maxSlopeDegrees,0.f,89.f,"%.1f deg");
            if (blocked_) ImGui::TextUnformatted("Steep slope blocking movement");
            if (ImGui::Button("West"))  { dx_ = -1; dz_ = 0; }
            ImGui::SameLine();
            if (ImGui::Button("East"))  { dx_ = 1; dz_ = 0; }
            ImGui::SameLine();
            if (ImGui::Button("North")) { dx_ = 0; dz_ = -1; }
            ImGui::SameLine();
            if (ImGui::Button("South")) { dx_ = 0; dz_ = 1; }
            ImGui::Checkbox("Distant start", &distant_);
            ImGui::InputInt("Seed", &seed_);
            if (ImGui::Button("Apply seed and start")) restart_ = true;
            ImGui::Separator();
            ImGui::Text("XZ  %.3f   %.3f", display_.x, display_.z);
            if (const auto cell = partition_.GetEntityCell(actor))
                ImGui::Text("Zone %d, %d   Cell %d, %d", cell->zone.worldX, cell->zone.worldZ,
                            int(cell->local.localX),int(cell->local.localZ));
            ImGui::Text("Tick %llu   Origin %llu", static_cast<unsigned long long>(clock_.CurrentTick()),
                        static_cast<unsigned long long>(origin_.generation));
            ImGui::Text("Tiles %d   Uploads %u", int(tiles_.size()),uploads_);
#if defined(SAGA_SANDBOX_JOLT)
            if (physics_)
            {
                ImGui::Text("Jolt tiles %d   Added %d   Reused %d",
                    int(physics_->stream.Size()),int(physics_->last.added),int(physics_->last.retained));
                if (ImGui::Button("Drop cube")) physics_->Drop(display_);
            }
#endif
        }
        ImGui::End();
    }

    void OnShutdown() override
    {
        if (!backend_) return;
#if defined(SAGA_SANDBOX_JOLT)
        physics_.reset();
#endif
        Release(tiles_);
        if (ground_ != MaterialId::kInvalid) backend_->DestroyMaterial(ground_);
        ground_ = MaterialId::kInvalid;
        Render::DestroyPlayableRenderSliceResources(*backend_, marker_);
        partition_.UnregisterEntity(actor);
        backend_ = nullptr;
    }

private:
#if defined(SAGA_SANDBOX_JOLT)
    struct PhysicsPreview
    {
        // A complete window swap needs room for nine old and nine new
        // colliders, plus the dynamic cube. Destruction releases terrain first.
        SagaEngine::Physics::RigidBodyWorld world{
            {.capacity=19, .collectContactEvents=false, .tickRateHz=64}};
        SagaEngine::Physics::TerrainColliderStream stream{world};
        SagaEngine::Physics::TerrainColliderUpdate last{};
        SagaEngine::Physics::BodyId cube{};

        std::optional<SagaEngine::Math::Mat4> CubeModel(const SagaEngine::Math::WorldOrigin& camera) const
        {
            const auto body = world.GetBody(cube);
            if (!body) return {};
            const auto absolute = stream.Origin().ToWorld(body->position);
            if (!absolute) return {};
            const auto p = camera.ToLocal(*absolute);
            if (!p) return {};
            return SagaEngine::Math::Mat4::FromTransform({*p,body->rotation,{.7f,.7f,.7f}});
        }

        void RemoveCube()
        {
            if (cube != SagaEngine::Physics::BodyId::kInvalid) world.RemoveBody(cube);
            cube = SagaEngine::Physics::BodyId::kInvalid;
        }

        void Drop(SagaEngine::Math::Vec3d actorPosition)
        {
            using namespace SagaEngine::Physics;
            const auto p = stream.Origin().ToLocal(actorPosition);
            if (!p) return;
            RemoveCube();
            RigidBodyDesc desc;
            desc.shape = CollisionShape::Box(.35f,.35f,.35f);
            desc.position = *p + SagaEngine::Math::Vec3{2,5,0};
            desc.restitution = .15f;
            cube = world.AddBody(desc);
        }

        void Tick(SagaEngine::Math::Vec3d actorPosition)
        {
            if (cube == SagaEngine::Physics::BodyId::kInvalid) return;
            const auto p = stream.Origin().ToLocal(actorPosition);
            const auto body = world.GetBody(cube);
            if (!p || !body || (body->position-*p).LengthSq() > side*side) RemoveCube();
            else world.Step();
        }
    };
    std::optional<PhysicsPreview> physics_;

    bool SyncPhysics(const Tiles& pending, TileKey centre, bool rebuild)
    {
        using namespace SagaEngine::Math;
        if (!physics_) physics_.emplace();
        auto& preview = *physics_;
        const auto [cx,cz] = centre;
        std::array<SagaEngine::Physics::TerrainColliderTile,9> window{};
        std::size_t n = 0;
        for (auto z = cz-1; z <= cz+1; ++z)
        for (auto x = cx-1; x <= cx+1; ++x)
        {
            const auto it = pending.find({x,z});
            const auto& tile = it != pending.end() ? it->second : tiles_.at({x,z});
            window[n++] = {&tile.terrain.Surface(),field_.seed};
        }
        // Camera rebases every 32 m. Keep a separate, less frequent physics
        // rebase to avoid rebuilding unchanged strips on camera movement.
        auto frame = preview.stream.Origin();
        const auto shift = RebaseNear(frame,{double(cx*side),0,double(cz*side)},1024.);
        const auto update = preview.stream.Sync(window,frame);
        if (!update) return false;
        preview.last = *update;
        if (rebuild) preview.RemoveCube();
        else if (shift)
        {
            if (const auto body = preview.world.GetBody(preview.cube))
            {
                const auto p = shift->Rebase(body->position);
                if (!p || !preview.world.SetTransform(preview.cube,*p,body->rotation))
                    preview.RemoveCube();
            }
        }
        return true;
    }
#endif

    bool Restart()
    {
        using SagaEngine::Math::Deterministic::Fixed32;
        const int base = distant_ ? 1024000000 : 0;
        partition_.UnregisterEntity(actor);
        motion_ = {};
        motion_.position = {Fixed32::FromInt(base+16),{},Fixed32::FromInt(16-base)};
        clock_.Reset();
        origin_ = {};
        field_.seed = static_cast<std::uint32_t>(seed_);
        field_.frequency = .018;
        return partition_.RegisterFixedEntity(actor,motion_.position) && Refresh(true);
    }

    void Release(Tiles& tiles)
    {
        for (const auto& entry : tiles) backend_->DestroyMesh(entry.second.mesh);
        tiles.clear();
    }

    bool Refresh(bool rebuild = false)
    {
        const auto zone = partition_.GetEntityZone(actor);
        if (!zone) return false;
        const TileKey centre{zone->worldX,zone->worldZ};
        if (rebuild || centre != centre_ || tiles_.empty())
        {
            // Stage only the missing strips. A failed upload leaves the old
            // window drawable and releases every newly created handle.
            Tiles pending;
            const auto [cx,cz] = centre;
            for (auto z = cz-1; z <= cz+1; ++z)
            for (auto x = cx-1; x <= cx+1; ++x)
            {
                const TileKey key{x,z};
                if (!rebuild && tiles_.contains(key)) continue;
                auto tile = SagaEngine::Render::TerrainMesh::Build(
                    field_,{x*side,z*side,side+1,side+1,1,0,6},nextMesh_++);
                if (!tile) { Release(pending); return false; }
                const auto handle = backend_->CreateMesh(tile->Asset());
                if (handle == MeshId::kInvalid) { Release(pending); return false; }
                ++uploads_;
                pending.emplace(key,Tile{std::move(*tile),handle});
            }
#if defined(SAGA_SANDBOX_JOLT)
            if (!SyncPhysics(pending,centre,rebuild)) { Release(pending); return false; }
#endif
            for (auto it = tiles_.begin(); it != tiles_.end(); )
            {
                const auto [x,z] = it->first;
                if (!rebuild && std::abs(x-cx) <= 1 && std::abs(z-cz) <= 1) { ++it; continue; }
                backend_->DestroyMesh(it->second.mesh);
                it = tiles_.erase(it);
            }
            tiles_.merge(pending);
            centre_ = centre;
        }
        const auto p = motion_.position.ToWorld();
        if (rebuild)
        {
            const auto ground = tiles_.at(centre).terrain.Surface().Sample(p.x,p.z);
            if (!ground) return false;
            vertical_ = {ground->height+2.,0,false};
            jump_ = blocked_ = false;
        }
        display_ = {p.x,vertical_.footY+.5,p.z};
        return true;
    }

    SagaEngine::Render::Backend::IRenderBackend* backend_{};
    Render::PlayableRenderSliceResources marker_{};
    MaterialId ground_ = MaterialId::kInvalid;
    SagaEngine::Simulation::SimulationTick clock_{64};
    SagaEngine::Simulation::WorldPartitionSystem partition_;
    SagaEngine::Simulation::FixedMotion motion_{};
    SagaEngine::Simulation::TerrainMotion vertical_{};
    SagaEngine::Simulation::TerrainMotionConfig config_{};
    bool jump_ = false, blocked_ = false;
    SagaEngine::Math::FractalNoise field_{};
    SagaEngine::Math::WorldOrigin origin_{};
    SagaEngine::Math::Vec3d display_{};
    Tiles tiles_;
    TileKey centre_{};
    std::uint64_t nextMesh_ = 2;
    unsigned uploads_ = 0;
    int dx_ = 1, dz_ = 0, speed_ = 8, seed_ = 871;
    bool paused_ = false, distant_ = true, restart_ = false, failed_ = false;
};
} // namespace SagaSandbox
