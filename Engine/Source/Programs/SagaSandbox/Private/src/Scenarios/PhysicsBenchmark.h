// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaEngine/Physics/RigidBodyWorld.h>
#include <SagaEngine/Physics/PhysicsWorld.h>
#include <array>
#include <string>
#include <vector>

namespace SagaSandbox::Bench
{
struct Pose
{
    SagaEngine::Math::Vec3 position;
    SagaEngine::Math::Quat rotation;
    bool active;
};

struct Settings
{
    int count = 100;
    int workers = 0;
    bool mixed = false;
    bool sleep = true;
    int collisionSteps = 1;
};

struct Result
{
    double medianMs{}, p95Ms{}, p99Ms{}, peakMs{};
    float lowestCentre{};
    int active{};
    bool complete{};
};

/// One fixed simulation step per host update. The same descriptors are replayed
/// sequentially, so only one engine's world occupies memory during a timed run.
class Comparison
{
public:
    static constexpr int Warmup = 30;
    static constexpr int Samples = 120;
    static constexpr float StepSeconds = float(SagaEngine::Physics::RigidBodyWorld::FixedSeconds);

    void Start(Settings settings);
    void Tick();
    void Stop();
    [[nodiscard]] bool Running() const { return m_saga || m_jolt; }
    [[nodiscard]] bool InJolt() const { return bool(m_jolt); }
    [[nodiscard]] int Steps() const { return m_steps; }
    [[nodiscard]] const std::string& Error() const { return m_error; }
    [[nodiscard]] const Result& Saga() const { return m_results[0]; }
    [[nodiscard]] const Result& Jolt() const { return m_results[1]; }
    [[nodiscard]] const Settings& Config() const { return m_settings; }
    [[nodiscard]] const auto& Heights() const { return m_heights; }

private:
    void FinishRun();
    [[nodiscard]] Pose Read(std::size_t index) const;
    std::array<float, 40> m_heights{};

    Settings m_settings;
    std::vector<SagaEngine::Physics::RigidBodyDesc> m_bodies;
    std::vector<SagaEngine::Physics::BodyId> m_ids;
    std::unique_ptr<SagaEngine::Physics::PhysicsWorld> m_saga;
    std::unique_ptr<SagaEngine::Physics::RigidBodyWorld> m_jolt;
    int m_steps{};
    std::array<double, Samples> m_times{};
    std::array<Result, 2> m_results{};
    std::string m_error;
};
} // namespace SagaSandbox::Bench
