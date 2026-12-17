// SPDX-License-Identifier: MPL-2.0
#include "ColliderAssetInternal.h"
#include "SagaEngine/Math/HeightField.h"
#include "SagaEngine/Physics/PhysicsDebugDraw.h"

#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>

#include <bit>
#include <cmath>
#include <limits>

namespace SagaEngine::Physics
{
namespace
{
using Math::Vec3;
using Math::Quat;

// Bump when changing cooking semantics or the canonical source encoding.
constexpr std::uint32_t kFormat = 1;

// FNV-1a over little-endian fields, independent of padding and signed zero.
struct Fingerprint
{
    std::uint64_t value = 14695981039346656037ull;

    void Word(std::uint32_t v)
    {
        for (int i = 0; i < 4; ++i, v >>= 8)
            value = (value ^ (v & 255u)) * 1099511628211ull;
    }
    void Scalar(float v) { Word(std::bit_cast<std::uint32_t>(v == 0 ? 0.f : v)); }
    void Point(Vec3 v) { Scalar(v.x); Scalar(v.y); Scalar(v.z); }
};

bool Valid(Quat q)
{
    const float n = q.NormSq();
    return std::isfinite(n) && n > 1.e-10f;
}

bool CookSurface(Detail::ColliderData& data, JPH::VertexList vertices,
                 JPH::IndexedTriangleList triangles)
{
    const auto count = triangles.size();
    JPH::MeshShapeSettings settings(std::move(vertices), std::move(triangles));
    // Sanitization must not silently remove triangles from the authored surface.
    if (settings.mIndexedTriangles.size() != count) return false;
    const auto result = settings.Create();
    if (result.HasError()) return false;
    data.shape = result.Get();
    return true;
}
} // namespace

bool Detail::ColliderData::Fits(Vec3 position) const
{
    // Preserve AddTerrain's missing-rebase check when reusing the cooked grid.
    const auto distinct = [](float offset, const std::vector<float>& axis) {
        float previous = -std::numeric_limits<float>::infinity();
        for (float value : axis)
        {
            const float next = offset + value;
            if (!std::isfinite(next) || next <= previous) return false;
            previous = next;
        }
        return true;
    };
    if (gridX.empty()) return true;
    const auto bounds = shape->GetLocalBounds();
    return std::isfinite(position.y + bounds.mMin.GetY()) &&
        std::isfinite(position.y + bounds.mMax.GetY()) &&
        distinct(position.x, gridX) && distinct(position.z, gridZ);
}

ColliderVersion ColliderAsset::Version() const noexcept
{
    return m_data ? m_data->version : ColliderVersion{};
}

bool ColliderAsset::Supports(BodyType type) const noexcept
{
    if (!m_data) return false;
    if (type == BodyType::Static) return true;
    if (m_data->version.type == ShapeType::Terrain || m_data->version.type == ShapeType::Mesh)
        return false;
    return (type == BodyType::Kinematic || type == BodyType::Dynamic) &&
        !m_data->shape->MustBeStatic();
}

ColliderAsset ColliderAsset::Mesh(std::span<const Vec3> points,
    std::span<const std::uint32_t> indices, std::uint32_t revision)
{
    if (!revision || points.size() < 3 || points.size() > 4'194'304 ||
        indices.empty() || indices.size() % 3 || indices.size() / 3 > 4'194'304) return {};
    Detail::EnsureJolt();
    Fingerprint hash;
    hash.Word(std::uint32_t(points.size()));
    JPH::VertexList vertices;
    vertices.reserve(points.size());
    for (auto p : points)
    {
        if (!p.IsFinite()) return {};
        hash.Point(p);
        vertices.emplace_back(p.x, p.y, p.z);
    }
    JPH::IndexedTriangleList triangles;
    triangles.reserve(indices.size() / 3);
    for (std::size_t i = 0; i < indices.size(); i += 3)
    {
        const auto a = indices[i], b = indices[i+1], c = indices[i+2];
        if (a >= points.size() || b >= points.size() || c >= points.size()) return {};
        const auto area = (points[b] - points[a]).Cross(points[c] - points[a]).LengthSq();
        if (!std::isfinite(area) || area <= 0) return {};
        hash.Word(a);
        hash.Word(b);
        hash.Word(c);
        triangles.emplace_back(a, b, c, 0);
    }
    auto data = std::make_shared<Detail::ColliderData>();
    if (!CookSurface(*data, std::move(vertices), std::move(triangles))) return {};
    data->version = {kFormat, revision, hash.value, ShapeType::Mesh};
    return ColliderAsset(data);
}

ColliderAsset ColliderAsset::HeightField(const Math::HeightField& field, std::uint32_t revision)
{
    const auto width = field.Width(), depth = field.Depth();
    if (!revision || width < 2 || depth < 2 || field.Heights().size() != width * depth) return {};
    Detail::EnsureJolt();
    auto data = std::make_shared<Detail::ColliderData>();
    Fingerprint hash;
    hash.Word(std::uint32_t(width));
    hash.Word(std::uint32_t(depth));
    JPH::VertexList vertices;
    vertices.reserve(width * depth);
    for (std::size_t z = 0; z < depth; ++z)
    for (std::size_t x = 0; x < width; ++x)
    {
        const auto p = field.Vertex(x, z);
        if (!p.IsFinite()) return {};
        if (!z) data->gridX.push_back(p.x);
        if (!x) data->gridZ.push_back(p.z);
        hash.Point(p);
        vertices.emplace_back(p.x, p.y, p.z);
    }
    JPH::IndexedTriangleList triangles;
    triangles.reserve(2 * (width-1) * (depth-1));
    for (std::size_t z = 0; z+1 < depth; ++z)
    for (std::size_t x = 0; x+1 < width; ++x)
    {
        const auto indices = field.CellIndices(x, z);
        for (int i : {0, 3})
            triangles.emplace_back(indices[i], indices[i+1], indices[i+2], 0);
    }
    if (!CookSurface(*data, std::move(vertices), std::move(triangles))) return {};
    data->version = {kFormat, revision, hash.value, ShapeType::Terrain};
    return ColliderAsset(data);
}

ColliderAsset ColliderAsset::ConvexHull(std::span<const Vec3> points, std::uint32_t revision)
{
    if (!revision || points.size() < 4 || points.size() > 65536) return {};
    Detail::EnsureJolt();
    Fingerprint hash;
    JPH::ConvexHullShapeSettings settings;
    settings.mMaxConvexRadius = 0;
    settings.mPoints.reserve(points.size());
    for (auto p : points)
    {
        if (!p.IsFinite()) return {};
        hash.Point(p);
        settings.mPoints.emplace_back(p.x, p.y, p.z);
    }
    const auto result = settings.Create();
    if (result.HasError()) return {};
    const float volume = result.Get()->GetVolume();
    if (!std::isfinite(volume) || volume <= 0) return {};
    auto data = std::make_shared<Detail::ColliderData>();
    data->shape = result.Get();
    data->version = {kFormat, revision, hash.value, ShapeType::ConvexHull};
    return ColliderAsset(data);
}

ColliderAsset ColliderAsset::Compound(std::span<const ColliderPart> parts, std::uint32_t revision)
{
    if (!revision || parts.size() < 2 || parts.size() > 1024) return {};
    Detail::EnsureJolt();
    auto data = std::make_shared<Detail::ColliderData>();
    Fingerprint hash;
    JPH::StaticCompoundShapeSettings settings;
    for (auto part : parts)
    {
        if (!part.position.IsFinite() || !Valid(part.rotation)) return {};
        auto child = Detail::MakePrimitive(part.shape);
        if (!child) return {};
        hash.Word(std::uint32_t(part.shape.type));
        hash.Point(part.shape.params);
        hash.Point(part.shape.offset);
        hash.Point(part.position);
        hash.Point({part.rotation.x, part.rotation.y, part.rotation.z});
        hash.Scalar(part.rotation.w);
        const auto q = part.rotation.Normalized();
        const auto p = part.position;
        settings.AddShape({p.x, p.y, p.z}, {q.x, q.y, q.z, q.w}, child.GetPtr());
        part.rotation = q;
        data->parts.push_back(part);
    }
    const auto result = settings.Create();
    if (result.HasError()) return {};
    data->shape = result.Get();
    data->version = {kFormat, revision, hash.value, ShapeType::Compound};
    return ColliderAsset(data);
}

bool DrawAsset(DebugDraw::Recorder& draw, const ColliderAsset& asset, Vec3 origin,
               Quat rotation, DebugDraw::Style style)
{
    if (!asset || !origin.IsFinite() || !Valid(rotation)) return false;
    rotation = rotation.Normalized();
    style.category = DebugDraw::Category::Physics;
    const auto& data = *asset.m_data;
    if (!data.parts.empty())
    {
        for (const auto& part : data.parts)
            if (!DrawCollider(draw, part.shape, origin + rotation.Rotate(part.position),
                              rotation * part.rotation, style)) return false;
        return true;
    }
    // Read actual cooked faces, including hull triangulation and COM offset.
    const auto& shape = *data.shape;
    const JPH::Quat q(rotation.x, rotation.y, rotation.z, rotation.w);
    const auto com = JPH::Vec3(origin.x, origin.y, origin.z) + q * shape.GetCenterOfMass();
    JPH::Shape::GetTrianglesContext context;
    shape.GetTrianglesStart(context, JPH::AABox::sBiggest(), com, q, JPH::Vec3::sReplicate(1));
    constexpr int batch = JPH::Shape::cGetTrianglesMinTrianglesRequested;
    JPH::Float3 vertices[3 * batch];
    const auto point = [&](int i) { return Vec3{vertices[i].x, vertices[i].y, vertices[i].z}; };
    while (const int count = shape.GetTrianglesNext(context, batch, vertices))
        for (int i = 0; i < count * 3; i += 3)
            if (!draw.Triangle(point(i), point(i+1), point(i+2), style)) return false;
    return true;
}
} // namespace SagaEngine::Physics
