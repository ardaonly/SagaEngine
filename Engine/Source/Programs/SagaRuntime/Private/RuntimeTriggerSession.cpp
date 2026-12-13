// SPDX-License-Identifier: MPL-2.0
#include "RuntimeTriggerSession.h"

#include "RuntimeScriptSession.h"

#include <SagaEngine/Physics/PhysicsWorld.h>

#include <algorithm>
#include <iterator>

namespace SagaRuntimeApp
{
namespace Play = SagaRuntime::Play;
namespace Physics = SagaEngine::Physics;

void RuntimeTriggerSession::Reset() noexcept
{
    physics_.reset();
    bodies_.clear();
    overlaps_.clear();
    dispatcher_.Reset();
}

std::vector<Play::RuntimeDiagnostic> RuntimeTriggerSession::Tick()
{
    if (!physics_) physics_.emplace(Physics::PhysicsWorldConfig{.gravity = 0.0F});
    auto& physics = *physics_;
    const auto& entities = world_.Definitions();
    // These proxies track world entity slots. Identity and categories come
    // from the definitions; position and activity from the live world state.
    for (auto i = entities.size(); i < bodies_.size(); ++i)
    {
        physics.RemoveBody(bodies_[i].volume);
        physics.RemoveBody(bodies_[i].participant);
    }
    bodies_.resize(entities.size());
    for (std::size_t i = 0; i < entities.size(); ++i)
    {
        const auto& entity = entities[i];
        const auto handle = world_.Script().EcsEntity(RuntimeWorld::HandleAt(i));
        const auto live = handle && (entity.triggerVolume || entity.triggerParticipant) && world_.IsActive(i)
            ? world_.State().WorldTransform(*handle) : std::nullopt;
        const auto sync = [&](BodyId& id, Physics::BodyType type, const auto* bounds)
        {
            if (!live || bounds == nullptr)
            {
                if (id != BodyId::kInvalid) physics.RemoveBody(id);
                id = BodyId::kInvalid;
                return;
            }
            const SagaEngine::Math::Vec3 position = live->position;
            const auto shape = Physics::CollisionShape::Box(static_cast<float>((*bounds)[0] * 0.5),
                static_cast<float>((*bounds)[1] * 0.5), static_cast<float>((*bounds)[2] * 0.5));
            if (auto* body = physics.GetBody(id))
            {
                if (body->position != position) body->position = position;
                if (body->shape.params != shape.params) body->shape = shape;
                return;
            }
            Physics::RigidBodyDesc desc;
            desc.type = type;
            desc.isTrigger = true;
            desc.position = position;
            desc.shape = shape;
            desc.userData = static_cast<std::uint32_t>(i);
            id = physics.AddBody(desc);
        };
        const auto& volume = entity.triggerVolume;
        const auto& participant = entity.triggerParticipant;
        sync(bodies_[i].volume, Physics::BodyType::Static,
             volume && volume->enabled ? &volume->bounds : nullptr);
        sync(bodies_[i].participant, Physics::BodyType::Kinematic,
             participant ? &participant->bounds : nullptr);
    }
    physics.Step(1.0F / 60.0F);
    std::set<std::pair<std::string, std::string>> current;
    for (const auto& contact : physics.GetContacts())
    {
        const auto* a = physics.GetBody(contact.bodyA);
        const auto* b = physics.GetBody(contact.bodyB);
        if (a->type == b->type) continue;
        if (a->type != Physics::BodyType::Static) std::swap(a, b);
        const auto& volume = entities[a->userData];
        const auto& participant = entities[b->userData];
        if (volume.triggerVolume->acceptedCategory == participant.triggerParticipant->category)
            current.emplace(volume.entityId, participant.entityId);
    }

    std::vector<std::pair<std::string, std::string>> entered;
    std::vector<std::pair<std::string, std::string>> exited;
    std::set_difference(current.begin(), current.end(),
        overlaps_.begin(), overlaps_.end(), std::back_inserter(entered));
    std::set_difference(overlaps_.begin(), overlaps_.end(),
        current.begin(), current.end(), std::back_inserter(exited));
    overlaps_ = std::move(current);

    std::vector<Play::RuntimeDiagnostic> diagnostics;
    for (const auto& [source, _] : entered)
    {
        auto dispatched = dispatcher_.Dispatch("TriggerEnter", source);
        diagnostics.insert(diagnostics.end(),
            std::make_move_iterator(dispatched.begin()),
            std::make_move_iterator(dispatched.end()));
    }
    for (const auto& [source, _] : exited)
    {
        auto dispatched = dispatcher_.Dispatch("TriggerExit", source);
        diagnostics.insert(diagnostics.end(),
            std::make_move_iterator(dispatched.begin()),
            std::make_move_iterator(dispatched.end()));
    }
    return diagnostics;
}
} // namespace SagaRuntimeApp
