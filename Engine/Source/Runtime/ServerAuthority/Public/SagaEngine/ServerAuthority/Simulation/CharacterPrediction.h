// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"

#include <deque>

namespace SagaEngine::ServerAuthority::Simulation
{
enum class Correction { Ignored, Confirmed, Replayed, Snapped };

struct CharacterCorrection
{
    Correction action{Correction::Ignored};
    std::size_t replayed{};
    Math::Vec3 adjustment{}; // Change to the displayed end pose, in metres.
};

/// One local owner. Build the static collision scene before Reset, using the
/// server's tick rate, gravity and capsule settings. Rebuild it on map changes.
/// Prediction never steps a solver, publishes ECS state or dispatches contacts.
class CharacterPrediction final
{
public:
    explicit CharacterPrediction(Physics::RigidBodyWorldConfig world,
        CharacterConfig character = {}, std::size_t history = 128);

    [[nodiscard]] bool AddStatic(const Physics::RigidBodyDesc& body);
    [[nodiscard]] bool AddStatic(const Physics::RigidBodyDesc& body,
        const Physics::ColliderAsset& asset, Physics::ColliderVersion expected);
    /// Explicit spawn/rebind. Reconcile never switches entity generations.
    [[nodiscard]] bool Reset(const CharacterCheckpoint& start);
    /// Submit one intent per fixed tick (including idle ticks). A non-static
    /// support suspends prediction until the server reports detachment.
    [[nodiscard]] bool Predict(const InputCommand& command);
    /// After a snap resume at Current().tick + 1, or rebase from a newer update.
    [[nodiscard]] CharacterCorrection Reconcile(const CharacterCheckpoint& server);
    [[nodiscard]] const CharacterCheckpoint& Current() const noexcept { return m_current; }
    [[nodiscard]] std::size_t Pending() const noexcept { return m_history.size(); }

private:
    struct Frame
    {
        InputCommand input;
        CharacterCheckpoint end;
    };
    void Advance(const InputCommand& input);
    Physics::RigidBodyWorld m_queries;
    CharacterConfig m_config;
    Physics::CollisionShape m_shape;
    float m_gravity;
    std::size_t m_capacity;
    std::deque<Frame> m_history;
    CharacterCheckpoint m_current{};
    std::uint64_t m_confirmedTick{}, m_confirmedSequence{};
};
} // namespace SagaEngine::ServerAuthority::Simulation
