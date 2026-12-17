// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Input/Networking/ClientPrediction.h"
#include "SagaEngine/Input/Networking/InputCommandStream.h"
#include "SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCore.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace SagaEngine::ServerAuthority::Simulation
{

// Predicted position of the local player. It lives outside MovementPrediction
// because GCC does not treat a nested struct with member initializers as
// default constructible until the enclosing class is complete, and
// ClientPrediction requires T{} where the member is declared.
struct MovementPredictionState
{
    Vector3 position{};
    Vector3 velocity{};
    std::uint32_t tick{};
};

// Local presentation state for one zone connection. The server still owns
// validation, action dispatch, physics and every replicated transform.
class MovementPrediction final
{
public:
    using State = MovementPredictionState;

    MovementPrediction(const AuthoritativeMovementCoreConfig& config, float fixedStep)
        : m_Prediction({[config, fixedStep](const State& from, const Input::InputCommand& command) {
                InputCommand move{};
                move.moveX = Input::FloatFromFixed(command.moveX);
                move.moveZ = Input::FloatFromFixed(command.moveY);
                State next;
                next.tick = command.simulationTick;
                // A gap consumes no motion budget and cancels acceleration.
                const Vector3 velocity = next.tick == from.tick + 1 ? from.velocity : Vector3{};
                next.position = ProposeMovement(config, from.position, velocity, move, fixedStep, next.velocity);
                return next;
            },
            [](const State& a, const State& b) {
                // Compare velocity too. Equal positions alone cannot guarantee
                // equal movement on the next acceleration-limited step.
                return Equal(a.position, b.position) && Equal(a.velocity, b.velocity);
            }})
    {
    }

    void Reset(std::uint64_t generation, Vector3 spawn = {})
    {
        m_Prediction.Reset();
        m_Generation = generation;
        m_State = State{spawn};
        m_Sequence = m_Confirmed = m_Corrections = 0;
        m_Replayed = 0;
    }

    void Predict(const Input::InputCommandStream& stream)
    {
        Synchronize(stream);
    }

    [[nodiscard]] bool Reconcile(Input::InputCommandStream& stream, const Networking::Packet& packet)
    {
        // Snapshot both outstanding queues before a cumulative ACK retires
        // commands. Keep the suffix in order even when the socket is blocked.
        const auto commands = Synchronize(stream);
        if (commands.empty()) return false;
        const auto motion = stream.ReceiveMotionAck(packet);
        if (!motion) return false;
        const auto confirmed = std::find_if(commands.begin(), commands.end(),
            [&](const auto& cmd) { return cmd.sequence == stream.LastAck(); });
        if (confirmed == commands.end()) return false;

        const auto& p = motion->position;
        const auto& v = motion->velocity;
        // The server's processing tick may be ahead of all local ticks.
        const State authoritative{{p[0], p[1], p[2]}, {v[0], v[1], v[2]}, confirmed->simulationTick};
        const auto suffix = commands.subspan(static_cast<std::size_t>(confirmed - commands.begin()) + 1);
        const auto result = m_Prediction.Reconcile(authoritative.tick, authoritative, suffix);
        m_State = m_Prediction.GetPredictedState();
        m_Confirmed = confirmed->sequence;
        if (result.corrected) ++m_Corrections;
        m_Replayed += result.replayed;
        return true;
    }

    [[nodiscard]] const State& Current() const noexcept { return m_State; }
    [[nodiscard]] std::uint32_t Sequence() const noexcept { return m_Sequence; }
    [[nodiscard]] std::uint32_t Confirmed() const noexcept { return m_Confirmed; }
    [[nodiscard]] std::uint32_t Corrections() const noexcept { return m_Corrections; }
    [[nodiscard]] std::uint64_t Replayed() const noexcept { return m_Replayed; }

private:
    static bool Equal(const Vector3& a, const Vector3& b) noexcept
    {
        return a.x == b.x && a.y == b.y && a.z == b.z;
    }

    std::span<const Input::InputCommand> Synchronize(const Input::InputCommandStream& stream)
    {
        if (stream.ZoneGeneration() != m_Generation) Reset(stream.ZoneGeneration());
        if (!m_Generation) return {};
        const auto count = stream.History().CopyOutstanding(m_Scratch);
        const std::span<const Input::InputCommand> commands{m_Scratch.data(), count};
        for (const auto& cmd : commands)
        {
            if (cmd.sequence <= m_Sequence) continue;
            m_Prediction.ApplyLocalCommand(cmd, m_State);
            m_State = m_Prediction.GetPredictedState();
            m_Sequence = cmd.sequence;
        }
        return commands;
    }

    Input::ClientPrediction<State> m_Prediction;
    std::array<Input::InputCommand, Input::kMaxUnackedCommands> m_Scratch{};
    State m_State{};
    std::uint64_t m_Generation{};
    std::uint32_t m_Sequence{}, m_Confirmed{}, m_Corrections{};
    std::uint64_t m_Replayed{};
};
} // namespace SagaEngine::ServerAuthority::Simulation
