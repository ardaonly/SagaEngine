// SPDX-License-Identifier: MPL-2.0
/// @file ContactTracker.h
/// @brief Which objects touch each other, and which pairs began or stopped
///        touching since the last update.
///
/// Layer  : SagaEngine / Gameplay
/// Purpose: Gameplay asks "is the player touching the coin?" about any two
///          objects with a collider, whatever moves them: physics, a script
///          or nothing. The physics world itself never tests two static
///          bodies against each other, and a solved contact can leave a hair
///          of space between resting bodies, so the tracker keeps its own
///          copy of the shapes, grown by a small skin, and tests every pair.
///
/// Design rules:
///   - Callers name bodies by their own 32-bit key, such as an entity index.
///   - Update() replaces the whole set of bodies; a key missing from the new
///     set is removed, and its pairs end.
///   - Pairs are reported once each, smaller key first, sorted.
///   - Deterministic: the same bodies in the same order give the same pairs.
#pragma once

#include "SagaEngine/Math/Quat.h"
#include "SagaEngine/Math/Vec3.h"
#include "SagaEngine/Physics/PhysicsTypes.h"

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace SagaEngine::Physics
{
class PhysicsWorld;
} // namespace SagaEngine::Physics

namespace SagaEngine::Gameplay
{

/// One shape whose contacts are tracked.
struct ContactBody
{
    std::uint32_t key = 0;
    Physics::CollisionShape shape;
    Math::Vec3 position{0.0F, 0.0F, 0.0F};
    Math::Quat rotation = Math::Quat::Identity();
};

using ContactPair = std::pair<std::uint32_t, std::uint32_t>;

class ContactTracker
{
public:
    /// Shapes closer than this many meters count as touching.
    static constexpr float kDefaultSkin = 0.02F;

    explicit ContactTracker(float skin = kDefaultSkin);
    ~ContactTracker();
    ContactTracker(const ContactTracker&) = delete;
    ContactTracker& operator=(const ContactTracker&) = delete;
    ContactTracker(ContactTracker&&) noexcept;
    ContactTracker& operator=(ContactTracker&&) noexcept;

    /// Takes the bodies as they are now and finds which pairs touch. A key
    /// may appear once; later duplicates are ignored.
    void Update(std::span<const ContactBody> bodies);

    /// Pairs that touch now and did not at the previous update.
    [[nodiscard]] const std::vector<ContactPair>& Began() const noexcept { return began_; }
    /// Pairs that touched at the previous update and do not now.
    [[nodiscard]] const std::vector<ContactPair>& Ended() const noexcept { return ended_; }
    /// Every pair that touches now.
    [[nodiscard]] const std::set<ContactPair>& Touching() const noexcept { return touching_; }

    /// Keys of the bodies `key` touches now, smallest first.
    [[nodiscard]] std::vector<std::uint32_t> TouchingOf(std::uint32_t key) const;
    [[nodiscard]] bool AreTouching(std::uint32_t a, std::uint32_t b) const;

    /// Forgets every body and pair.
    void Reset() noexcept;

private:
    float skin_;
    std::unique_ptr<Physics::PhysicsWorld> world_;
    std::map<std::uint32_t, Physics::BodyId> bodies_;
    std::set<ContactPair> touching_;
    std::vector<ContactPair> began_;
    std::vector<ContactPair> ended_;
};

} // namespace SagaEngine::Gameplay
