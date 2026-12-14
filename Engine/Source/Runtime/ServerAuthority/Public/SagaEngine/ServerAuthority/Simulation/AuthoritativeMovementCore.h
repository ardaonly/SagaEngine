// SPDX-License-Identifier: MPL-2.0
/// @file AuthoritativeMovementCore.h
/// @brief Narrow server-owned movement authority core for fixed-tick validation.

#pragma once

#include "SagaEngine/ServerAuthority/Simulation/InputCommandQueue.h"
#include "SagaEngine/ServerAuthority/Simulation/MovementValidator.h"

#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace SagaEngine::ServerAuthority::Simulation
{

// Horizontal response to a resolved command. Immediate preserves digital
// press/release edges. AccelerationLimited changes velocity by at most a * dt.
enum class MovementResponse : std::uint8_t { Immediate, AccelerationLimited };

/// Continue retains the accepted sequence range while the client has no actor.
/// End discards it as well, including when the actor was already detached.
enum class InputSession : std::uint8_t { Continue, End };

/// Configuration for the authoritative movement core.
struct AuthoritativeMovementCoreConfig
{
    InputQueueConfig          inputQueue;
    MovementValidatorConfig   movementValidator;
    float                     movementUnitsPerSecond{6.0f};
    float                     maxInputMagnitude{1.0f};
    std::size_t               maxCommandsPerClientPerTick{4};
    MovementResponse          response{MovementResponse::Immediate};
};

/// Shared intent integration. Only the authority may validate or commit this proposal.
[[nodiscard]] Vector3 ProposeMovement(const AuthoritativeMovementCoreConfig& config,
                                      const Vector3& position, const Vector3& velocity,
                                      const InputCommand& command, float step, Vector3& nextVelocity) noexcept;

/// High-level decision emitted by AuthoritativeMovementCore.
enum class AuthoritativeMovementDecision : std::uint8_t
{
    Queued = 0,
    RejectUnknownClient,
    RejectOwnership,
    RejectInput,
    RejectQueue,
    Accepted,
    Clamped,
    RejectedByValidator,
    RejectBinding
};

/// Observable result for enqueue rejection/acceptance or tick-time mutation.
struct AuthoritativeMovementResult
{
    ClientId                      clientId{0};
    EntityId                      entityId{0};
    std::uint64_t                 inputSequence{0};
    std::uint64_t                 serverTick{0};
    AuthoritativeMovementDecision decision{AuthoritativeMovementDecision::Queued};
    Vector3                       previousPosition{};
    Vector3                       proposedPosition{};
    Vector3                       finalPosition{};
    bool                          mutated{false};
    bool                          dirty{false};
    MovementDecision              validatorDecision{MovementDecision::Accept};
    std::uint32_t                 buttonMask{0};
    float                         lookYaw{0.f};
    float                         lookPitch{0.f};
    bool                          requestAck{false};
    std::uint64_t                 inputGeneration{0};
    Vector3                       finalVelocity{};
};

/// Per-tick output in the exact order commands were evaluated.
struct AuthoritativeMovementTickReport
{
    std::vector<AuthoritativeMovementResult> results;
    std::vector<EntityId>                    dirtyEntityIds;
};

/// Server-owned movement state for client-controlled actors.
class AuthoritativeMovementCore final
{
public:
    explicit AuthoritativeMovementCore(AuthoritativeMovementCoreConfig config = {});
    ~AuthoritativeMovementCore() = default;

    AuthoritativeMovementCore(const AuthoritativeMovementCore&)            = delete;
    AuthoritativeMovementCore& operator=(const AuthoritativeMovementCore&) = delete;

    /// Repeating a binding is a no-op. Switching actors continues the input session.
    [[nodiscard]] bool RegisterActor(ClientId clientId,
                                     EntityId entityId,
                                     Vector3  initialPosition);
    void UnregisterActor(ClientId clientId, InputSession session = InputSession::End);

    [[nodiscard]] AuthoritativeMovementResult EnqueueInput(ClientId            clientId,
                                                            EntityId            entityId,
                                                            const InputCommand& command);

    [[nodiscard]] AuthoritativeMovementTickReport Tick(std::uint64_t serverTick,
                                                        float         dtSeconds);

    /// Feed the resolved position back before the next input is validated.
    /// Keeps queued commands and violation history intact.
    bool CommitPhysicsPosition(ClientId clientId, EntityId entityId, Vector3 position,
                               std::uint64_t serverTick);

    [[nodiscard]] std::optional<Vector3> GetActorPosition(EntityId entityId) const;
    [[nodiscard]] std::vector<EntityId>  ConsumeDirtyEntities();

private:
    struct ClientState
    {
        std::optional<EntityId> actor;
        // Inputs can arrive out of order within one binding. Only a change
        // of control promotes the highest accepted sequence to a cutoff.
        std::optional<std::uint64_t> highestAccepted;
        std::optional<std::uint64_t> retiredThrough;
    };

    void DetachActorLocked(ClientId clientId, ClientState& client);

    struct ActorState
    {
        ClientId owner{0};
        Vector3  position{};
        Vector3  velocity{};
    };

    [[nodiscard]] AuthoritativeMovementResult MakeResult(
        ClientId                      clientId,
        EntityId                      entityId,
        const InputCommand&           command,
        AuthoritativeMovementDecision decision,
        const Vector3&                position) const;

    [[nodiscard]] bool IsInputFinite(const InputCommand& command) const noexcept;
    [[nodiscard]] bool IsInputWithinMagnitude(const InputCommand& command) const noexcept;
    void MarkDirtyLocked(EntityId entityId, AuthoritativeMovementTickReport& report);

    AuthoritativeMovementCoreConfig m_Config;
    InputCommandRouter              m_InputRouter;
    MovementValidator               m_MovementValidator;

    // A repeated call for the same tick must not spend another movement budget.
    std::optional<std::uint64_t>    m_LastProcessedTick;
    mutable std::mutex              m_Mutex;
    std::unordered_map<ClientId, ClientState> m_Clients;
    std::unordered_map<EntityId, ActorState> m_Actors;
    std::vector<ClientId>           m_ClientOrder;
    std::vector<EntityId>           m_DirtyEntities;
    std::unordered_set<EntityId>    m_DirtyEntitySet;
};

} // namespace SagaEngine::ServerAuthority::Simulation
