// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"

#include <cmath>

namespace SagaEngine::ServerAuthority::Simulation
{
std::optional<PhysicsAssembly> PhysicsAuthority::SpawnAssembly(PhysicsBinding anchor,
    std::span<const AssemblyPiece> pieces, bool replicate)
{
    const auto* support = Find(anchor);
    if (!support || (replicate && !support->replicated) || pieces.empty() ||
        pieces.size() >= Physics::kMaxBodies) return {};
    const auto pose = m_physics.GetBody(support->id);
    if (!pose || pose->type != Physics::BodyType::Static || pose->isTrigger) return {};

    // Parent-before-child order rules out cycles and also gives teardown order.
    for (std::size_t i = 0; i < pieces.size(); ++i)
    {
        const auto& part = pieces[i];
        const auto& weld = part.weld;
        const auto norm = part.rotation.NormSq();
        if ((part.parent && *part.parent >= i) || !part.position.IsFinite() ||
            !std::isfinite(norm) || norm < 1.e-8f || !Physics::IsPrimitive(part.shape.type) ||
            !part.filter.layer || !std::isfinite(part.mass) || part.mass <= 0 ||
            !weld.pivot.IsFinite() || !std::isfinite(weld.breakForce) || weld.breakForce < 0 ||
            !std::isfinite(weld.breakTorque) || weld.breakTorque < 0) return {};
    }

    PhysicsAssembly result;
    result.m_session = m_assemblySession;
    result.m_anchor = anchor;
    result.m_parts.reserve(pieces.size());
    result.m_parents.reserve(pieces.size());
    const auto point = [&](Math::Vec3 p) { return pose->position + pose->rotation.Rotate(p); };
    const auto add = [&](const AssemblyPiece& part) {
        const auto entity = m_world.CreateEntity();
        if (!entity.IsValid()) return false;
        auto& t = m_world.AddComponent<ECS::TransformComponent>(entity).transform;
        t.position = point(part.position);
        t.rotation = pose->rotation * part.rotation.Normalized();
        Physics::RigidBodyDesc d;
        d.type = Physics::BodyType::Dynamic;
        d.shape = part.shape;
        d.mass = part.mass;
        d.collisionLayer = part.filter.layer;
        d.collisionMask = part.filter.mask;
        d.restitution = .05f;
        const auto child = Attach(entity, d);
        if (!child)
        {
            (void)m_world.DestroyEntity(entity);
            return false;
        }

        const auto parent = part.parent ? result.m_parts[*part.parent] : anchor;
        result.m_parts.push_back(*child);
        result.m_parents.push_back(part.parent);
        auto weld = part.weld;
        weld.pivot = point(weld.pivot);
        return Connect(parent, *child, weld) && (!replicate || SetReplicated(*child, true));
    };
    for (const auto& piece : pieces)
    {
        if (add(piece)) continue;
        DestroyAssembly(result);
        return {};
    }
    return result;
}

void PhysicsAuthority::AssemblyRoots(const PhysicsAssembly& assembly,
                                     std::vector<PhysicsBinding>& roots) const
{
    roots.clear();
    if (assembly.m_session != m_assemblySession)
    {
        roots.resize(assembly.m_parts.size());
        return;
    }
    roots.reserve(assembly.m_parts.size());
    const bool anchored = Find(assembly.m_anchor) != nullptr;
    for (std::size_t i = 0; i < assembly.m_parts.size(); ++i)
    {
        const auto body = assembly.m_parts[i];
        const auto* entry = Find(body);
        if (!entry)
        {
            roots.emplace_back();
            continue;
        }
        const auto parent = assembly.m_parents[i];
        const auto expected = parent ? assembly.m_parts[*parent] : assembly.m_anchor;
        const auto& link = entry->connection;
        // A freed subassembly can stay welded internally. Only follow a live
        // edge to its original parent, never a reused entity or a new hinge.
        if (link && !link->image.broken && link->image.kind == Physics::JointKind::Fixed &&
            link->parent == expected && (parent ? roots[*parent].generation != 0 : anchored))
            roots.push_back(parent ? roots[*parent] : assembly.m_anchor);
        else
            roots.push_back(body);
    }
}

void PhysicsAuthority::DestroyAssembly(const PhysicsAssembly& assembly)
{
    if (assembly.m_session != m_assemblySession) return;
    for (auto it = assembly.m_parts.rbegin(); it != assembly.m_parts.rend(); ++it)
        if (Detach(*it)) (void)m_world.DestroyEntity(it->entity);
}
} // namespace SagaEngine::ServerAuthority::Simulation
