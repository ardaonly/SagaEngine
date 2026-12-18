// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "PhysicsActorLab.h"

namespace SagaSandbox
{
namespace
{
namespace PL = PhysicsLab;
using namespace SagaEngine::Physics;
using namespace SagaEngine::ServerAuthority::Simulation;
using SagaEngine::Math::Vec3;

struct VehicleRun
{
    static constexpr auto title = "Vehicle Lab";
    static constexpr float yaw = 1.03f, pitch = .42f;
    static constexpr SagaEngine::Math::Vec2 size{6, 3.8f};
    SagaEngine::Simulation::SimulationTick clock{64};
    PL::ActorWorld road;
    VehicleConfig config;
    PhysicsBinding car;
    std::array<PhysicsBinding, 4> bumps;
    ClientId driver{1};
    std::uint64_t epoch{};
    unsigned rejected{};
    VehicleInput manual;
    bool automatic = true, contacts = true;

    VehicleRun()
    {
        road.Box({0, -.25f, 0}, {200, .25f, 200});
        for (unsigned i = 0; i < bumps.size(); ++i)
            bumps[i] = road.Box({i % 2 ? .85f : -.85f, .035f, 6.f + 3.f * i}, {.55f, .035f, .45f});
        RigidBodyDesc chassis;
        chassis.mass = 1200;
        chassis.shape = CollisionShape::Box(.85f, .25f, 1.8f);
        chassis.restitution = 0;
        car = road.sim.AttachVehicle(road.Entity({0, 1, 0}), chassis, config).value();
        epoch = road.sim.SetDriver(car, driver);
    }

    void Transfer(ClientId next)
    {
        const auto old = driver;
        const auto prior = epoch;
        driver = next;
        epoch = road.sim.SetDriver(car, driver);
        manual = {};
        if (old && !road.sim.QueueDrive(old, car, {prior, road.sim.LastTick() + 1,
            road.sim.LastTick() + 1, {.throttle = 1}})) ++rejected;
    }

    void Tick()
    {
        const auto tick = road.sim.LastTick() + 1;
        auto input = manual;
        if (automatic)
            input = tick < 200 ? VehicleInput{.throttle = .55f} : VehicleInput{.brake = .8f};
        if (driver && !road.sim.QueueDrive(driver, car, {epoch, tick, tick, input}))
            throw std::logic_error("Drive input rejected");
        road.Step();
    }

    Vec3 Focus() const { return road.sim.State(car)->position; }

    void Draw(PL::DD::Recorder& draw) const
    {
        const auto body = road.sim.State(car).value();
        const auto state = road.sim.Vehicle(car).value();
        const auto p = body.position;
        const float x = std::floor(p.x), z = std::floor(p.z);
        const auto grid = PL::SolidStyle(PL::Muted);
        for (int i = -12; i <= 12; ++i)
        {
            draw.Line({x+i, 0, z-12}, {x+i, 0, z+12}, grid);
            draw.Line({x-12, 0, z+i}, {x+12, 0, z+i}, grid);
        }
        for (auto bump : bumps) road.Draw(draw, bump, PL::Gold);
        road.Draw(draw, car, driver == 1 ? PL::Blue : driver ? PL::Sensor : PL::Solid);
        draw.Box(p + body.rotation.Rotate({0, .42f, -.16f}), {.7f, .21f, .88f},
                 body.rotation, PL::SolidStyle(PL::Solid));
        draw.Arrow(p + Vec3{0, .8f, 0}, p + Vec3{0, .8f, 0} + body.rotation.Rotate({0, 0, 1.8f}),
                   PL::Overlay(PL::Gold));
        for (const auto& w : state.wheels)
        {
            const auto edge = w.axle * (.5f * config.width);
            draw.Cylinder(w.centre - edge, w.centre + edge, config.radius, PL::SolidStyle(PL::Muted));
            const auto hub = w.centre + (w.axle.Dot(w.centre - p) > 0 ? edge : -edge);
            draw.Line(hub, hub + w.spoke * config.radius, PL::Overlay({}, 2));
            if (contacts && w.grounded)
            {
                DrawContactPoint(draw, w.contactPoint, w.normal, .23f, PL::Overlay(PL::Sensor));
                draw.Line(w.centre, w.centre + body.rotation.Rotate({0, w.suspension, 0}), PL::Overlay(PL::Gold));
            }
        }
        draw.Text3D(p + Vec3{0, 1.3f, 0}, driver == 1 ? "DRIVER 1" : driver ? "DRIVER 2" : "PARKED",
                    PL::Overlay({}), 15, {-30, -6});
    }

    void Controls()
    {
        const auto vehicle = road.sim.Vehicle(car).value();
        ImGui::Text("%.1f km/h   %.0f rpm   Gear %d", road.sim.State(car)->velocity.Length() * 3.6f,
                    vehicle.rpm, vehicle.gear);
        if (ImGui::Button("Driver 1")) Transfer(1);
        ImGui::SameLine();
        if (ImGui::Button("Driver 2")) Transfer(2);
        ImGui::SameLine();
        if (ImGui::Button("Exit")) Transfer(0);
        ImGui::Text("Stale inputs rejected   %u", rejected);
        ImGui::Checkbox("Auto drive and brake", &automatic);
        if (!automatic)
        {
            ImGui::SliderFloat("Throttle", &manual.throttle, -1, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SliderFloat("Steer", &manual.steering, -1, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SliderFloat("Brake", &manual.brake, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SliderFloat("Handbrake", &manual.handbrake, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        }
        ImGui::Checkbox("Wheel contacts", &contacts);
        const char* names[]{"FL", "FR", "RL", "RR"};
        for (unsigned i = 0; i < vehicle.wheels.size(); ++i)
        {
            const auto& w = vehicle.wheels[i];
            ImGui::Text("%s  %s   %.2f m   %5.1f rad/s", names[i],
                        w.grounded ? "road" : " air", w.suspension, w.angularSpeed);
        }
    }
};

class VehicleLabScenario final : public PL::ActorLab<VehicleRun>
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "vehicle_lab", "Vehicle Lab", "Physics",
        "Inspect four-wheel suspension, steering, braking and driver handoff on a test lane."};
    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
};
} // namespace
SAGA_SANDBOX_REGISTER_SCENARIO(VehicleLabScenario);
} // namespace SagaSandbox
