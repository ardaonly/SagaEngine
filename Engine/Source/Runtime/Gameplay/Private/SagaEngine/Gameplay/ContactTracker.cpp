// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Gameplay/ContactTracker.h"

#include "SagaEngine/Physics/PhysicsWorld.h"

#include <algorithm>
#include <iterator>

namespace SagaEngine::Gameplay
{
namespace
{
/// The shape grown by `skin` on every side.
Physics::CollisionShape Grown(Physics::CollisionShape shape, const float skin)
{
    switch (shape.type)
    {
    case Physics::ShapeType::Sphere:
        shape.params.x += skin;
        break;
    case Physics::ShapeType::Box:
        shape.params.x += skin;
        shape.params.y += skin;
        shape.params.z += skin;
        break;
    case Physics::ShapeType::Capsule:
        shape.params.x += skin;
        break;
    default:
        break;
    }
    return shape;
}
} // namespace

ContactTracker::ContactTracker(const float skin) : skin_(skin > 0.0F ? skin : 0.0F) {}
ContactTracker::~ContactTracker() = default;
ContactTracker::ContactTracker(ContactTracker&&) noexcept = default;
ContactTracker& ContactTracker::operator=(ContactTracker&&) noexcept = default;

void ContactTracker::Update(const std::span<const ContactBody> bodies)
{
    // Every body is a still kinematic trigger in a world without gravity:
    // nothing moves or pushes, and every overlapping pair is reported.
    if (!world_)
    {
        Physics::PhysicsWorldConfig config;
        config.gravity = 0.0F;
        config.enableSleeping = false;
        world_ = std::make_unique<Physics::PhysicsWorld>(config);
    }
    auto& world = *world_;

    std::set<std::uint32_t> seen;
    for (const auto& body : bodies)
    {
        if (!seen.insert(body.key).second) continue;
        const auto shape = Grown(body.shape, skin_);
        const auto found = bodies_.find(body.key);
        if (found != bodies_.end())
        {
            if (auto* live = world.GetBody(found->second))
            {
                live->position = body.position;
                live->rotation = body.rotation;
                live->shape = shape;
                continue;
            }
        }
        Physics::RigidBodyDesc desc;
        desc.type = Physics::BodyType::Kinematic;
        desc.isTrigger = true;
        desc.allowSleep = false;
        desc.shape = shape;
        desc.position = body.position;
        desc.rotation = body.rotation;
        desc.userData = body.key;
        bodies_[body.key] = world.AddBody(desc);
    }
    for (auto it = bodies_.begin(); it != bodies_.end();)
    {
        if (seen.contains(it->first))
        {
            ++it;
            continue;
        }
        world.RemoveBody(it->second);
        it = bodies_.erase(it);
    }

    world.Step(1.0F / 60.0F);
    std::set<ContactPair> current;
    for (const auto& contact : world.GetContacts())
    {
        const auto* a = world.GetBody(contact.bodyA);
        const auto* b = world.GetBody(contact.bodyB);
        if (a == nullptr || b == nullptr || a->userData == b->userData) continue;
        current.emplace(std::min(a->userData, b->userData), std::max(a->userData, b->userData));
    }

    began_.clear();
    ended_.clear();
    std::set_difference(current.begin(), current.end(), touching_.begin(), touching_.end(),
                        std::back_inserter(began_));
    std::set_difference(touching_.begin(), touching_.end(), current.begin(), current.end(),
                        std::back_inserter(ended_));
    touching_ = std::move(current);
}

std::vector<std::uint32_t> ContactTracker::TouchingOf(const std::uint32_t key) const
{
    std::vector<std::uint32_t> keys;
    for (const auto& [a, b] : touching_)
    {
        if (a == key) keys.push_back(b);
        else if (b == key) keys.push_back(a);
    }
    std::sort(keys.begin(), keys.end());
    return keys;
}

bool ContactTracker::AreTouching(const std::uint32_t a, const std::uint32_t b) const
{
    return touching_.contains({std::min(a, b), std::max(a, b)});
}

void ContactTracker::Reset() noexcept
{
    world_.reset();
    bodies_.clear();
    touching_.clear();
    began_.clear();
    ended_.clear();
}

} // namespace SagaEngine::Gameplay
