// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Gizmos/TransformGizmo.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Viewport/ViewportRay.h"
#include "SagaEngine/Math/Geometry3.h"

#include <QPointF>
#include <QRectF>

#include <algorithm>
#include <array>
#include <cstdint>
#include <unordered_set>
#include <utility>
#include <vector>

namespace SagaEditor
{
/// The overlay and hit test share a rectangle in physical viewport pixels.
struct ViewportBoxSelection
{
    enum class Operation { Replace, Add, Remove };

    QRectF pixels;
    bool crossing;

    ViewportBoxSelection(QPointF start, QPointF end, double scale, int width, int height)
        : pixels(QRectF(start * scale, end * scale).normalized().intersected(
              QRectF(0, 0, width, height))), crossing(end.x() < start.x()) {}

    [[nodiscard]] std::vector<TransformGizmoLine> Overlay(float scale) const
    {
        if (pixels.isEmpty()) return {};
        const float x0 = static_cast<float>(pixels.left());
        const float x1 = static_cast<float>(pixels.right());
        const float y0 = static_cast<float>(pixels.top());
        const float y1 = static_cast<float>(pixels.bottom());
        const auto color = crossing ? 0xff48c5ffu : 0xffffbc58u;
        std::vector<TransformGizmoLine> lines;
        lines.reserve(8);
        const auto outline = [&](std::uint32_t ink, float thickness)
        {
            lines.push_back({{x0, y0}, {x1, y0}, ink, thickness});
            lines.push_back({{x1, y0}, {x1, y1}, ink, thickness});
            lines.push_back({{x1, y1}, {x0, y1}, ink, thickness});
            lines.push_back({{x0, y1}, {x0, y0}, ink, thickness});
        };
        outline(0xc0191513u, 3.5f * scale);
        outline(color, 1.5f * scale);
        return lines;
    }

    /// Four side rays and the camera's clip planes, computed once at release.
    /// Test world bounds through occluders, independent of triangle count.
    class Query
    {
        using Vec3 = SagaEngine::Math::Vec3;
        struct Plane { Vec3 origin, inward; };
        std::array<Plane, 6> planes_;
        bool crossing_;
        bool valid_;

    public:
        Query(const ViewportBoxSelection& box, const ViewportCamera& camera,
              float width, float height)
            : crossing_(box.crossing), valid_(!box.pixels.isEmpty() && width > 0 && height > 0)
        {
            if (!valid_) return;
            const auto side = [&](double x, double y, const Vec3& edge)
            {
                const auto ray = ScreenToWorldRay(camera, static_cast<float>(x),
                    static_cast<float>(y), width, height);
                return Plane{ray.origin, ray.direction.Cross(edge)};
            };
            const auto eye = camera.GetPosition();
            const auto forward = camera.GetForward();
            const auto up = camera.GetUp();
            const auto right = camera.GetRight();
            planes_[0] = side(box.pixels.left(), height * .5f, up);
            planes_[1] = side(box.pixels.right(), height * .5f, up * -1.f);
            planes_[2] = side(width * .5f, box.pixels.top(), right);
            planes_[3] = side(width * .5f, box.pixels.bottom(), right * -1.f);
            planes_[4] = {eye + forward * camera.nearPlane, forward};
            planes_[5] = {eye + forward * camera.farPlane, forward * -1.f};
        }

        [[nodiscard]] bool Matches(const SagaEngine::Math::Aabb3& bounds) const noexcept
        {
            if (!valid_ || !bounds.min.IsFinite() || !bounds.max.IsFinite()) return false;
            for (const auto& plane : planes_)
            {
                // Containment requires the least-inside corner to pass.
                // Crossing rejects only bounds entirely beyond a plane.
                const auto& low = crossing_ ? bounds.max : bounds.min;
                const auto& high = crossing_ ? bounds.min : bounds.max;
                const auto& n = plane.inward;
                const Vec3 corner{n.x >= 0 ? low.x : high.x, n.y >= 0 ? low.y : high.y,
                                  n.z >= 0 ? low.z : high.z};
                if ((corner - plane.origin).Dot(n) < 0.f) return false;
            }
            return true;
        }
    };

    /// Keep the existing primary first when adding. Notify observers at most once.
    static void Apply(SelectionManager& selection, Operation operation,
                      const std::vector<SelectableId>& hits)
    {
        std::vector<SelectableId> result;
        if (operation == Operation::Remove)
        {
            const std::unordered_set<SelectableId> removed(hits.begin(), hits.end());
            for (const auto id : selection.GetAll())
                if (!removed.contains(id)) result.push_back(id);
        }
        else
        {
            if (operation == Operation::Add) result = selection.GetAll();
            std::unordered_set<SelectableId> seen(result.begin(), result.end());
            for (const auto id : hits)
                if (id != kInvalidSelectableId && seen.insert(id).second) result.push_back(id);
        }
        if (result != selection.GetAll()) selection.SetSelection(std::move(result));
    }
};
} // namespace SagaEditor
