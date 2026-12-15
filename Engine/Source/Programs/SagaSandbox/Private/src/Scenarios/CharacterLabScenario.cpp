// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/Input/Commands/InputCommand.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplication.h"
#include "SagaEngine/Simulation/SimulationTick.h"

#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace SagaSandbox
{
namespace
{
using namespace SagaEngine::Physics;
using namespace SagaEngine::ServerAuthority::Simulation;
using SagaEngine::Math::Vec3;
using SagaEngine::Math::Quat;
namespace ECS = SagaEngine::ECS;

enum Course { Stairs, Tunnel, Ramp, Steep, Corner, Platform };
constexpr const char* kCourses[] = {
    "Stairs", "Low ceiling", "20 degree ramp", "70 degree ramp", "Corner", "Rotating platform"
};

struct Block
{
    PhysicsBinding binding;
    Vec3 half;
};

struct CourseRun
{
    ECS::WorldState world;
    PhysicsAuthority sim{world, {.capacity = 32, .tickRateHz = 64}};
    SagaEngine::Simulation::SimulationTick clock{64};
    std::vector<Block> blocks;
    PhysicsBinding player, platform;
    int course;
    unsigned rejected{}, jumps{}, climbs{};
    BodyId lastTread = BodyId::kInvalid;
    bool autoRun{true}, foreign{}, jumpPending{};
    float moveX{}, moveZ{};

    ECS::EntityHandle Entity(Vec3 position, Quat rotation = Quat::Identity())
    {
        const auto entity = world.CreateEntity();
        auto& pose = world.AddComponent<ECS::TransformComponent>(entity).transform;
        pose.position = position;
        pose.rotation = rotation;
        return entity;
    }

    PhysicsBinding Box(Vec3 p, Vec3 half, Quat rotation = Quat::Identity(),
                       BodyType type = BodyType::Static)
    {
        RigidBodyDesc desc;
        desc.type = type;
        desc.shape = CollisionShape::Box(half.x, half.y, half.z);
        auto binding = sim.Attach(Entity(p, rotation), desc).value();
        blocks.push_back({binding, half});
        return binding;
    }

    explicit CourseRun(int selected) : course(selected)
    {
        Vec3 spawn{-4.5f, .91f, 0};
        if (course != Platform) Box({0, -.5f, 0}, {7, .5f, 5});
        if (course == Stairs)
        {
            for (int i = 0; i < 4; ++i)
            {
                const float h = .125f * float(i + 1);
                Box({-2.f + float(i), h, 0}, {.5f, h, 2});
            }
            Box({2.5f, .5f, 0}, {1, .5f, 2});
        }
        else if (course == Tunnel)
        {
            Box({.5f, .15f, 0}, {2, .15f, 2});
            Box({0, 2.05f, 0}, {3, .1f, 2});
        }
        else if (course == Ramp || course == Steep)
        {
            const auto q = Quat::FromAxisAngle({0, 0, 1}, course == Ramp ? .349066f : 1.22173f);
            Box(Vec3{-2, 0, 0} + q.Rotate({2.5f, -.25f, 0}), {2.5f, .25f, 2}, q);
        }
        else if (course == Corner)
        {
            spawn = {-2, .91f, -2};
            Box({1, 1, 0}, {.2f, 1, 3});
            Box({-1, 1, 2.5f}, {2, 1, .2f});
        }
        else
        {
            spawn = {1.3f, .91f, 0};
            Box({0, -2.5f, 0}, {7, .5f, 5});
            platform = Box({0, -.25f, 0}, {2, .25f, 1.5f}, Quat::Identity(), BodyType::Kinematic);
        }
        player = sim.AttachCharacter(Entity(spawn), 1).value();
        if (!sim.SetReplicated(player, true)) throw std::logic_error("Character publication failed");
    }

    void Tick()
    {
        const auto tick = sim.LastTick() + 1;
        if (sim.State(player)->position.y < -6)
        {
            const Vec3 spawn = course == Platform ? Vec3{0, 3, 0} : Vec3{-4.5f, .91f, 0};
            if (!sim.Teleport(player, spawn, Quat::Identity()))
                throw std::logic_error("Character reset failed");
        }
        InputCommand cmd;
        cmd.sequence = cmd.clientTick = tick;
        cmd.moveX = moveX;
        cmd.moveZ = moveZ;
        if (autoRun)
        {
            cmd.moveX = course == Platform || tick > 160 ? 0.f : .65f;
            cmd.moveZ = course == Corner && tick <= 160 ? .6f : 0.f;
            if (course == Platform && tick == 120) jumpPending = true;
        }
        if (jumpPending) cmd.buttonMask = SagaEngine::Input::kButtonJump;
        jumpPending = false;
        if (!sim.QueueMove(foreign ? 2 : 1, player, cmd)) ++rejected;
        if (course == Platform)
        {
            const float t = float(tick) / 64.f;
            const auto q = Quat::FromAxisAngle({0, 1, 0}, t);
            if (!sim.SetTarget(platform, {1.2f * std::sin(t), -.25f, 0}, q))
                throw std::logic_error("Platform motion failed");
        }
        if (sim.Step(tick, clock.FixedDelta()) != PhysicsTickResult::Advanced)
            throw std::logic_error("Server tick rejected");
        const auto state = sim.Character(player).value();
        if (state.jumped) ++jumps;
        if (course == Stairs && state.move.grounded && state.move.groundBody != lastTread)
        {
            const auto before = sim.Queries().GetBody(lastTread);
            const auto after = sim.Queries().GetBody(state.move.groundBody);
            if (before && after && after->position.y > before->position.y) ++climbs;
            lastTread = state.move.groundBody;
        }
    }

    void View(bool top, float width, const CharacterState& state) const
    {
        const auto start = ImGui::GetCursorScreenPos();
        const float height = 274.f;
        const float scale = std::min(width / 12.f, height / (top ? 10.f : 7.f));
        auto* draw = ImGui::GetWindowDrawList();
        const ImVec2 end{start.x + width, start.y + height};
        const auto pixel = [&](Vec3 p) {
            return ImVec2{start.x + width * .5f + scale * p.x,
                start.y + (top ? height * .5f + scale * p.z : height * .67f - scale * p.y)};
        };
        draw->AddRectFilled(start, end, IM_COL32(17, 26, 40, 255), 5);
        draw->PushClipRect(start, end, true);
        for (int i = -6; i <= 6; ++i)
        {
            const auto p = pixel({float(i), float(i), float(i)});
            draw->AddLine({p.x, start.y}, {p.x, end.y}, IM_COL32(38, 53, 72, 255));
            draw->AddLine({start.x, p.y}, {end.x, p.y}, IM_COL32(38, 53, 72, 255));
        }
        for (const auto& block : blocks)
        {
            const auto body = sim.State(block.binding).value();
            if (top && block.half.x >= 7) continue;
            const auto h = block.half;
            Vec3 u = body.rotation.Rotate({h.x, 0, 0});
            Vec3 v = body.rotation.Rotate(top ? Vec3{0, 0, h.z} : Vec3{0, h.y, 0});
            if (!top && block.binding == platform)
                u = {std::abs(u.x) + std::abs(body.rotation.Rotate({0, 0, h.z}).x), 0, 0};
            const auto p = body.position;
            const auto color = block.binding == platform ? IM_COL32(39, 155, 146, 235)
                                                         : IM_COL32(80, 110, 149, 200);
            draw->AddQuadFilled(pixel(p-u-v), pixel(p+u-v), pixel(p+u+v), pixel(p-u+v), color);
        }
        const Vec3 p = state.move.position;
        const Vec3 axis{0, .5f, 0};
        const float radius = scale * .4f;
        const auto color = state.move.grounded ? IM_COL32(100, 225, 174, 255)
                                                : IM_COL32(250, 175, 76, 255);
        if (!top)
        {
            auto lo = pixel(p + axis), hi = pixel(p - axis);
            draw->AddRectFilled({lo.x - radius, lo.y}, {hi.x + radius, hi.y}, color);
            draw->AddCircleFilled(hi, radius, color, 32);
        }
        draw->AddCircleFilled(pixel(p + axis), radius, color, 32);
        draw->AddLine(pixel(p), pixel(p + state.velocity * .22f), IM_COL32_WHITE, 2);
        draw->AddText({start.x + 9, start.y + 8}, IM_COL32_WHITE, top ? "TOP   X / Z" : "SIDE   X / Y");
        draw->PopClipRect();
        ImGui::Dummy({width, height});
    }

    void Draw()
    {
        const auto state = sim.Character(player).value();
        const auto& m = state.move;
        ImGui::Text("64 Hz   tick %llu   |   owner 1   |   accepted sequence %llu   |   rejected %u",
            static_cast<unsigned long long>(sim.LastTick()),
            static_cast<unsigned long long>(state.lastInputSequence), rejected);
        const float w = std::max(1.f, (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2);
        View(false, w, state);
        ImGui::SameLine();
        View(true, w, state);
        ImGui::Text("%s   |   wall %s   |   ceiling %s   |   stairs climbed %u   |   jumps %u",
            m.grounded ? "Grounded" : "Airborne", m.hitWall ? "yes" : "no",
            m.hitCeiling ? "yes" : "no", climbs, jumps);
        ImGui::Text("Position   %6.2f %6.2f %6.2f m      Velocity   %6.2f %6.2f %6.2f m/s",
            m.position.x, m.position.y, m.position.z, state.velocity.x, state.velocity.y, state.velocity.z);
        ImGui::Text("Ground Y %.3f   |   platform travel %.3f m   |   inherited horizontal speed %.3f m/s",
            m.groundNormal.y, m.supportTravel.Length(), state.inheritedVelocity.Length());
        ImGui::Checkbox("Auto run", &autoRun);
        ImGui::SameLine();
        ImGui::Checkbox("Send as client 2", &foreign);
        ImGui::SameLine();
        if (ImGui::Button("Jump")) jumpPending = true;
        ImGui::SameLine();
        ImGui::TextDisabled("WASD to move   /   Space to jump   /   White line shows velocity");
        moveX = moveZ = 0;
        if (ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput)
        {
            moveX = float(ImGui::IsKeyDown(ImGuiKey_D)) - float(ImGui::IsKeyDown(ImGuiKey_A));
            moveZ = float(ImGui::IsKeyDown(ImGuiKey_S)) - float(ImGui::IsKeyDown(ImGuiKey_W));
            if (moveX || moveZ) autoRun = false;
            if (moveX && moveZ) { moveX *= .7071067f; moveZ *= .7071067f; }
            if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) jumpPending = true;
        }
    }
};

class CharacterLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "character_lab", "Character Controller Lab", "Physics",
        "Drive an authoritative capsule through stairs, slopes, corners, ceilings and a moving platform."};
    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
    bool OnInit() override { Reset(); return true; }
    void OnShutdown() override { m_run.reset(); }

    void OnUpdate(float dt, uint64_t) override
    {
        if (m_run && !m_paused) Advance(dt);
    }

    void OnRenderDebugUI() override
    {
        ImGui::SetNextWindowSize({868, 515}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Character Controller Lab"))
        {
            ImGui::SetNextItemWidth(212);
            if (ImGui::Combo("Course", &m_selected, kCourses, IM_ARRAYSIZE(kCourses))) Reset();
            ImGui::SameLine();
            if (ImGui::Button("Restart")) Reset();
            ImGui::SameLine();
            if (ImGui::Button(m_paused ? "Resume" : "Pause")) m_paused = !m_paused;
            ImGui::SameLine();
            ImGui::BeginDisabled(!m_paused || !m_run);
            if (ImGui::Button("Step") && m_run) Advance(m_run->clock.FixedDelta());
            ImGui::EndDisabled();
            if (m_run) m_run->Draw();
            else ImGui::TextWrapped("%s", m_error.c_str());
        }
        ImGui::End();
    }

private:
    void Reset()
    {
        m_run.reset();
        m_paused = false;
        try
        {
            RegisterPhysicsReplication();
            m_run = std::make_unique<CourseRun>(m_selected);
        }
        catch (const std::exception& e) { m_error = e.what(); }
    }

    void Advance(double seconds)
    {
        try
        {
            const auto steps = m_run->clock.Advance(seconds);
            for (unsigned i = 0; i < steps; ++i) m_run->Tick();
        }
        catch (const std::exception& e) { m_error = e.what(); m_run.reset(); }
    }

    std::unique_ptr<CourseRun> m_run;
    int m_selected{};
    bool m_paused{};
    std::string m_error;
};
} // namespace
SAGA_SANDBOX_REGISTER_SCENARIO(CharacterLabScenario);
} // namespace SagaSandbox
