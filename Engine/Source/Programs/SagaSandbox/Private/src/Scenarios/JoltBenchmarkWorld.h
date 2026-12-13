// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaEngine/Physics/PhysicsTypes.h>
#include <memory>
#include <span>

namespace SagaSandbox::Bench
{
struct Pose
{
    SagaEngine::Math::Vec3 position;
    SagaEngine::Math::Quat rotation;
    bool active;
};

/// Sandbox-only adapter for the fixed set of benchmark fixtures.
/// All Jolt types and SIMD-specific code stay in its own translation unit.
class JoltBenchmarkWorld
{
public:
    JoltBenchmarkWorld(std::span<const SagaEngine::Physics::RigidBodyDesc> bodies, int workers);
    ~JoltBenchmarkWorld();
    void Step(float dt);
    [[nodiscard]] Pose Read(std::size_t index) const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace SagaSandbox::Bench
