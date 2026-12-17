// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Physics/PhysicsTypes.h"
#include <memory>
#include <span>
#include <utility>

namespace SagaEngine::Math { class HeightField; }
namespace SagaEngine::DebugDraw { class Recorder; struct Style; }

namespace SagaEngine::Physics
{
namespace Detail { struct ColliderData; }

/// Compare fields, never raw struct bytes. The content hash detects divergent
/// input geometry within a revision. It is not an authentication mechanism.
struct ColliderVersion
{
    std::uint32_t format{}, revision{};
    std::uint64_t content{};
    ShapeType type{};
    bool operator==(const ColliderVersion&) const = default;
};

struct ColliderPart
{
    CollisionShape shape;
    Math::Vec3 position{};
    Math::Quat rotation = Math::Quat::Identity();
};

/// Immutable, shared Jolt geometry. Cook once before loading bodies. A failed
/// cook returns an empty asset. Source spans need only live through the call.
class ColliderAsset final
{
public:
    ColliderAsset() = default;
    /// Local vertices and counter-clockwise index triples, static only.
    [[nodiscard]] static ColliderAsset Mesh(std::span<const Math::Vec3> points,
        std::span<const std::uint32_t> indices, std::uint32_t revision = 1);
    /// Local grid geometry. Place its body at the rebased field anchor.
    [[nodiscard]] static ColliderAsset HeightField(const Math::HeightField& field,
        std::uint32_t revision = 1);
    /// 4..65536 non-coplanar input points. Interior points are allowed.
    [[nodiscard]] static ColliderAsset ConvexHull(std::span<const Math::Vec3> points,
        std::uint32_t revision = 1);
    /// Fixed, body-local primitive children (2..1024). The body itself may move.
    [[nodiscard]] static ColliderAsset Compound(std::span<const ColliderPart> parts,
        std::uint32_t revision = 1);

    [[nodiscard]] explicit operator bool() const noexcept { return bool(m_data); }
    [[nodiscard]] ColliderVersion Version() const noexcept;
    [[nodiscard]] bool Supports(BodyType type) const noexcept;

private:
    explicit ColliderAsset(std::shared_ptr<const Detail::ColliderData> data) : m_data(std::move(data)) {}
    std::shared_ptr<const Detail::ColliderData> m_data;
    friend class RigidBodyWorld;
    friend bool DrawAsset(DebugDraw::Recorder&, const ColliderAsset&, Math::Vec3,
                          Math::Quat, DebugDraw::Style);
};

/// Debug geometry uses the same body origin as AddAsset. Stops at recorder budget.
bool DrawAsset(DebugDraw::Recorder& draw, const ColliderAsset& asset,
               Math::Vec3 origin, Math::Quat rotation, DebugDraw::Style style);
} // namespace SagaEngine::Physics
