// SPDX-License-Identifier: MPL-2.0
/// @file CullingPipeline.cpp
/// @brief Walks RenderWorld, applies hidden/mask/distance/frustum gates,
///        selects LOD, and appends draw items to the RenderView.

#include "SagaEngine/Render/Culling/CullingPipeline.h"

#include <algorithm>

namespace SagaEngine::Render::Culling
{

namespace
{

[[nodiscard]] inline float DistanceSq(const ::SagaEngine::Math::Vec3& a,
                                        const ::SagaEngine::Math::Vec3& b) noexcept
{
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    const float dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}

} // namespace

// ─── CullingPipeline::Run ─────────────────────────────────────────────

void CullingPipeline::Run(const World::RenderWorld& world,
                            const Scene::Camera&      camera,
                            const CullingConfig&      config,
                            Scene::RenderView&        outView) const
{
    outView.Reset();

    if (config.reserveHint > 0)
        outView.drawItems.reserve(config.reserveHint);

    const float maxDistSq = camera.maxDrawDistance * camera.maxDrawDistance;
    const bool  hasDistLimit = camera.maxDrawDistance > 0.0f;

    const auto& entities = world.EntitiesView();
    const auto& alive    = world.AliveSlotsView();

    for (std::size_t i = 0; i < entities.size(); ++i)
    {
        if (!alive[i]) continue;

        const World::RenderEntity& e = entities[i];
        ++outView.visited;

        // 1. Hidden flag.
        if (!e.visible)
        {
            ++outView.culledHidden;
            continue;
        }

        // 2. Visibility mask — empty intersection means this camera
        //    does not render this layer.
        if ((e.visibilityMask & camera.filter) == 0u)
        {
            ++outView.culledVisibility;
            continue;
        }

        // 3. Distance.
        const float distSq = DistanceSq(camera.position, e.transform.position);
        if (hasDistLimit && distSq > maxDistSq)
        {
            ++outView.culledDistance;
            continue;
        }

        // 4. Frustum (conservative sphere test).
        if (!camera.frustum.IntersectsSphere(e.transform.position, e.boundsRadius))
        {
            ++outView.culledFrustum;
            continue;
        }

        if (e.mesh == World::MeshId::kInvalid ||
            e.material == World::MaterialId::kInvalid)
        {
            continue;
        }

        // ── Survivor: pick LOD + emit draw item. ─────────────────
        std::uint8_t lod = 0;
        if (e.lodOverride != World::kLodOverrideAuto)
        {
            lod = e.lodOverride;
        }
        else if (m_LodLookup)
        {
            const auto thresholds = m_LodLookup(e.mesh);
            lod = ::SagaEngine::Render::LOD::SelectLodSq(
                thresholds, distSq, config.quality, camera.lodBias);
        }

        Scene::DrawItem item;
        item.entity     = static_cast<World::RenderEntityId>(i);
        item.mesh       = e.mesh;
        item.material   = e.material;
        item.model      = ::SagaEngine::Math::Mat4::FromTransform(e.transform);
        item.lod        = lod;
        item.distanceSq = distSq;
        outView.drawItems.push_back(item);
    }
}

// ─── Reflection probe ─────────────────────────────────────────────────

ProbeBounds CollectProbeDrawItems(const World::RenderWorld& world,
                                  World::VisibilityMask filter,
                                  std::vector<Scene::DrawItem>& outItems)
{
    using ::SagaEngine::Math::Vec3;
    ProbeBounds bounds;
    const auto& entities = world.EntitiesView();
    const auto& alive = world.AliveSlotsView();
    for (std::size_t i = 0; i < entities.size(); ++i)
    {
        const World::RenderEntity& e = entities[i];
        if (!alive[i] || !e.visible || (e.visibilityMask & filter) == 0u ||
            e.mesh == World::MeshId::kInvalid || e.material == World::MaterialId::kInvalid)
            continue;

        Scene::DrawItem item;
        item.entity = static_cast<World::RenderEntityId>(i);
        item.mesh = e.mesh;
        item.material = e.material;
        item.model = ::SagaEngine::Math::Mat4::FromTransform(e.transform);
        outItems.push_back(item);

        const Vec3 extent{e.boundsRadius, e.boundsRadius, e.boundsRadius};
        const Vec3 low = e.transform.position - extent;
        const Vec3 high = e.transform.position + extent;
        if (bounds.empty)
        {
            bounds.min = low;
            bounds.max = high;
            bounds.empty = false;
            continue;
        }
        bounds.min = {std::min(bounds.min.x, low.x),
                      std::min(bounds.min.y, low.y),
                      std::min(bounds.min.z, low.z)};
        bounds.max = {std::max(bounds.max.x, high.x),
                      std::max(bounds.max.y, high.y),
                      std::max(bounds.max.z, high.z)};
    }
    return bounds;
}

Scene::ReflectionProbeData FitReflectionProbe(const ProbeBounds& bounds) noexcept
{
    Scene::ReflectionProbeData probe;
    if (bounds.empty)
        return probe;
    probe.enabled = true;
    probe.boxMin = bounds.min;
    probe.boxMax = bounds.max;
    probe.position = (bounds.min + bounds.max) * 0.5f;
    return probe;
}

} // namespace SagaEngine::Render::Culling
