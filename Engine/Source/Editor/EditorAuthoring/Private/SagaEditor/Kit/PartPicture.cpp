// SPDX-License-Identifier: MPL-2.0
/// @file PartPicture.cpp
/// @brief A small software renderer for card pictures.

#include "SagaEditor/Kit/PartPicture.h"

#include "SagaEditor/Documents/Document.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEngine/Resources/Formats/StaticModel.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <fstream>
#include <limits>
#include <numbers>
#include <sstream>
#include <system_error>
#include <utility>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::json;
namespace fs = std::filesystem;

/// Each picture pixel is this many drawn pixels a side, averaged.
constexpr int kSupersample = 3;
/// How much of the picture the part fills.
constexpr float kFill = 0.86f;
constexpr float kFieldOfViewDegrees = 30.0f;

struct Vec3
{
    float x = 0, y = 0, z = 0;
};

Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 Cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec3 Normalize(Vec3 a)
{
    const float length = std::sqrt(Dot(a, a));
    return length > 1e-12f ? a * (1.0f / length) : Vec3{0, 1, 0};
}

using Mat4 = std::array<float, 16>; // column-major

Vec3 TransformPoint(const Mat4& m, Vec3 p)
{
    return {m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12], m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
            m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]};
}

/// The normal matrix: the inverse transpose of the upper 3x3, up to scale,
/// which is the cofactor matrix.
std::array<float, 9> NormalMatrix(const Mat4& m)
{
    const Vec3 a{m[0], m[1], m[2]}, b{m[4], m[5], m[6]}, c{m[8], m[9], m[10]};
    const Vec3 x = Cross(b, c), y = Cross(c, a), z = Cross(a, b);
    return {x.x, x.y, x.z, y.x, y.y, y.z, z.x, z.y, z.z};
}

Vec3 TransformNormal(const std::array<float, 9>& n, Vec3 v)
{
    return Normalize({n[0] * v.x + n[3] * v.y + n[6] * v.z, n[1] * v.x + n[4] * v.y + n[7] * v.z,
                      n[2] * v.x + n[5] * v.y + n[8] * v.z});
}

Mat4 Multiply(const Mat4& a, const Mat4& b)
{
    Mat4 out{};
    for (int column = 0; column < 4; ++column)
        for (int row = 0; row < 4; ++row)
        {
            float sum = 0;
            for (int k = 0; k < 4; ++k) sum += a[k * 4 + row] * b[column * 4 + k];
            out[column * 4 + row] = sum;
        }
    return out;
}

/// Translation, rotation (quaternion x y z w) and scale as one matrix.
Mat4 Compose(Vec3 t, std::array<float, 4> q, Vec3 s)
{
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float xx = x * x, yy = y * y, zz = z * z, xy = x * y, xz = x * z, yz = y * z, wx = w * x,
                wy = w * y, wz = w * z;
    return {(1 - 2 * (yy + zz)) * s.x, 2 * (xy + wz) * s.x, 2 * (xz - wy) * s.x, 0,
            2 * (xy - wz) * s.y, (1 - 2 * (xx + zz)) * s.y, 2 * (yz + wx) * s.y, 0,
            2 * (xz + wy) * s.z, 2 * (yz - wx) * s.z, (1 - 2 * (xx + yy)) * s.z, 0,
            t.x, t.y, t.z, 1};
}

std::optional<std::string> ReadText(const fs::path& path, std::uintmax_t maxBytes)
{
    std::error_code error;
    if (!fs::is_regular_file(path, error) || fs::file_size(path, error) > maxBytes || error) return std::nullopt;
    std::ifstream file(path, std::ios::binary);
    if (!file) return std::nullopt;
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

std::unique_ptr<PictureMesh> Box(Vec3 size, std::array<float, 4> color)
{
    auto mesh = std::make_unique<PictureMesh>();
    mesh->color = color;
    const Vec3 h = size * 0.5f;
    const Vec3 normals[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (const auto& n : normals)
    {
        // Two axes across the face.
        const Vec3 u = std::fabs(n.y) > 0.5f ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
        const Vec3 v = Cross(n, u);
        const auto base = static_cast<std::uint32_t>(mesh->vertices.size());
        for (const auto& [a, b] : {std::pair{-1.f, -1.f}, std::pair{1.f, -1.f}, std::pair{1.f, 1.f},
                                   std::pair{-1.f, 1.f}})
        {
            const Vec3 p{(n.x + u.x * a + v.x * b) * h.x, (n.y + u.y * a + v.y * b) * h.y,
                         (n.z + u.z * a + v.z * b) * h.z};
            mesh->vertices.push_back({p.x, p.y, p.z, n.x, n.y, n.z, (a + 1) / 2, (b + 1) / 2});
        }
        mesh->indices.insert(mesh->indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
    return mesh;
}

std::unique_ptr<PictureMesh> Plane(float width, float depth, std::array<float, 4> color)
{
    auto mesh = std::make_unique<PictureMesh>();
    mesh->color = color;
    const float x = width / 2, z = depth / 2;
    mesh->vertices = {{-x, 0, -z, 0, 1, 0, 0, 0}, {x, 0, -z, 0, 1, 0, 1, 0},
                      {x, 0, z, 0, 1, 0, 1, 1}, {-x, 0, z, 0, 1, 0, 0, 1}};
    mesh->indices = {0, 2, 1, 0, 3, 2};
    return mesh;
}

/// Saga's own shapes, as the packager builds them.
std::unique_ptr<PictureMesh> Primitive(const std::string& id)
{
    if (id == "saga.primitive.cube.mesh") return Box({1, 1, 1}, {0.8f, 0.8f, 0.8f, 1});
    if (id == "saga.primitive.plane.mesh") return Plane(10, 10, {0.6f, 0.6f, 0.6f, 1});
    if (id == "saga.primitive.tile-floor.mesh") return Box({1, 1, 0.1f}, {0.86f, 0.88f, 0.9f, 1});
    if (id == "saga.primitive.tile-wall.mesh") return Box({1, 1, 1}, {0.42f, 0.47f, 0.55f, 1});
    if (id == "saga.primitive.tile-barrier.mesh") return Box({1, 1, 1}, {0.45f, 0.6f, 0.8f, 1});
    if (id == "saga.primitive.tile-metal.mesh") return Box({1, 1, 1}, {0.55f, 0.58f, 0.62f, 1});
    if (id == "saga.primitive.tile-grid.mesh") return Box({1, 1, 0.1f}, {0.93f, 0.94f, 0.95f, 1});
    return nullptr;
}

std::unique_ptr<PictureMesh> FromStaticModel(const SagaEngine::Resources::StaticModel& model,
                                             SagaModelDecoder decodePng)
{
    auto mesh = std::make_unique<PictureMesh>();
    mesh->vertices = model.vertices;
    mesh->indices = model.indices;
    for (int lane = 0; lane < 4; ++lane) mesh->color[lane] = float(model.baseColor[lane]);
    if (!model.albedoImage.empty() && decodePng)
        if (auto image = decodePng(model.albedoImage)) mesh->texture = std::move(*image);
    return mesh;
}

/// The same vertex and image layout for a v1 source and compiled profiles.
std::unique_ptr<PictureMesh> FromModelData(const Json& geometry, const Json& material)
{
    SagaEngine::Resources::StaticModel model;
    const auto status = SagaEngine::Resources::DecodeStaticModelGeometry(
        geometry.at("verticesF32").get_ref<const std::string&>(),
        geometry.at("indicesU32").get_ref<const std::string&>(), model);
    if (status != SagaEngine::Resources::StaticGeometryResult::Success) return nullptr;
    auto mesh = std::make_unique<PictureMesh>();
    mesh->vertices = std::move(model.vertices);
    mesh->indices = std::move(model.indices);
    if (material.is_object())
    {
        if (material.contains("baseColor") && material["baseColor"].is_array() && material["baseColor"].size() == 4)
            for (int lane = 0; lane < 4; ++lane) mesh->color[lane] = material["baseColor"][lane].get<float>();
        if (material.contains("albedo"))
        {
            const auto& albedo = material.at("albedo");
            const auto width = albedo.at("width").get_ref<const Json::number_unsigned_t&>();
            const auto height = albedo.at("height").get_ref<const Json::number_unsigned_t&>();
            mesh->texture.rgba8 = SagaEngine::Resources::DecodeStaticModelAlbedo(
                width, height, albedo.at("rgba8").get_ref<const std::string&>());
            if (mesh->texture.rgba8.empty()) return nullptr;
            mesh->texture.width = static_cast<std::uint32_t>(width);
            mesh->texture.height = static_cast<std::uint32_t>(height);
        }
    }
    return mesh;
}

std::array<float, 4> Sample(const PictureMesh& mesh, float u, float v)
{
    std::array<float, 4> color = mesh.color;
    const auto& image = mesh.texture;
    if (image.width == 0 || image.height == 0) return color;
    u -= std::floor(u);
    v -= std::floor(v);
    const auto x = std::min(image.width - 1, std::uint32_t(u * float(image.width)));
    const auto y = std::min(image.height - 1, std::uint32_t(v * float(image.height)));
    const auto* texel = &image.rgba8[(std::size_t(y) * image.width + x) * 4];
    for (int lane = 0; lane < 4; ++lane) color[lane] *= float(texel[lane]) / 255.0f;
    return color;
}

struct Projected
{
    float x = 0, y = 0;   ///< Drawn pixels.
    float invZ = 0;       ///< 1 / view depth, for depth and perspective.
    Vec3 normal;          ///< In view space.
    float u = 0, v = 0;
};
} // namespace

PictureObject TransformedPicture(const PictureMesh& mesh, const SceneTransformReadModel& transform)
{
    const auto& p = transform.position;
    const auto& q = transform.rotation;
    const auto& s = transform.scale;
    return {&mesh, Compose({float(p[0]), float(p[1]), float(p[2])},
                           {float(q[0]), float(q[1]), float(q[2]), float(q[3])},
                           {float(s[0]), float(s[1]), float(s[2])})};
}

std::optional<PictureBounds> MeasurePicture(const PictureObject& object)
{
    if (!object.mesh || object.mesh->indices.empty() || object.mesh->vertices.empty()) return {};
    PictureBounds bounds;
    bounds.low.fill(std::numeric_limits<double>::max());
    bounds.high.fill(std::numeric_limits<double>::lowest());
    for (const auto& vertex : object.mesh->vertices)
    {
        const auto p = TransformPoint(object.world, {vertex[0], vertex[1], vertex[2]});
        const std::array<double, 3> point{p.x, p.y, p.z};
        for (int axis = 0; axis < 3; ++axis)
        {
            bounds.low[axis] = std::min(bounds.low[axis], point[axis]);
            bounds.high[axis] = std::max(bounds.high[axis], point[axis]);
        }
    }
    return bounds;
}

SagaModelImage RenderPicture(const std::vector<PictureObject>& objects, const PictureView& view)
{
    return RenderPicture(objects, view, nullptr);
}

SagaModelImage RenderPicture(const std::vector<PictureObject>& objects, const PictureView& view,
                             PicturePicking* picking)
{
    return RenderPicture(objects, view, picking, {});
}

namespace
{
struct PictureAxes
{
    Vec3 right, up, forward;
};

PictureAxes SnapAxes(AxisSnap axis)
{
    ViewportCamera camera;
    camera.SnapToAxis(axis);
    // The orbit camera stops just short of the poles. An elevation drawing
    // needs exact axes, both for projection and to prevent depth drift.
    const auto exact = [](ViewportCamera::Vec3 v)
    { return Vec3{std::round(v.x), std::round(v.y), std::round(v.z)}; };
    return {exact(camera.GetRight()), exact(camera.GetUp()), exact(camera.GetForward())};
}
} // namespace

void PictureFraming::ZoomAt(double ratio, double x, double y)
{
    if (!(ratio > 0) || !std::isfinite(ratio) || !std::isfinite(x) || !std::isfinite(y)) return;
    const double next = std::clamp(zoom * ratio, 0.25, 16.0);
    if (next == zoom) return;
    panX += (x - 0.5 - panX) * (1 - next / zoom);
    panY += (y - 0.5 - panY) * (1 - next / zoom);
    zoom = next;
}

std::array<double, 3> PictureFraming::PlaneDelta(double right, double up) const
{
    if (!axis) return {};
    const auto basis = SnapAxes(*axis);
    const auto& r = basis.right;
    const auto& u = basis.up;
    return {r.x * right + u.x * up, r.y * right + u.y * up, r.z * right + u.z * up};
}

SagaModelImage RenderPicture(const std::vector<PictureObject>& objects, const PictureView& view,
                             PicturePicking* picking, const PictureFraming& framing)
{
    if (picking) picking->hits.clear();
    SagaModelImage picture;
    if (view.size <= 0 || view.size > 1024) return picture;
    const bool ortho = !view.flatLayers && framing.axis.has_value();

    // World bounds of everything drawn.
    Vec3 low{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    Vec3 high = low * -1.0f;
    bool any = false;
    for (const auto& object : objects)
    {
        if (!object.mesh || object.mesh->indices.empty()) continue;
        for (const auto& vertex : object.mesh->vertices)
        {
            const Vec3 p = TransformPoint(object.world, {vertex[0], vertex[1], vertex[2]});
            low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
            any = true;
        }
    }
    if (!any) return picture;
    const Vec3 centre = (low + high) * 0.5f;
    const float radius = std::max(0.05f, std::sqrt(Dot(high - low, high - low)) * 0.5f);

    // The camera looks at the centre from the front right, a little above.
    const float yaw = view.yawDegrees * std::numbers::pi_v<float> / 180.0f;
    const float pitch = view.pitchDegrees * std::numbers::pi_v<float> / 180.0f;
    const auto axes = ortho ? SnapAxes(*framing.axis) : PictureAxes{};
    const Vec3 back = ortho ? axes.forward * -1.0f :
        Normalize({std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)});
    const float fov = kFieldOfViewDegrees * std::numbers::pi_v<float> / 180.0f;
    const float distance = radius / std::sin(fov / 2) * 1.1f;
    const bool held = picking && picking->holdFrame && picking->scale > 0;
    const auto* fixedEye = held ? &picking->eye : framing.eye ? &*framing.eye : nullptr;
    const Vec3 eye = fixedEye ? Vec3{(*fixedEye)[0], (*fixedEye)[1], (*fixedEye)[2]} : centre + back * distance;
    const Vec3 forward = back * -1.0f;
    const Vec3 right = ortho ? axes.right : Normalize(Cross(forward, {0, 1, 0}));
    const Vec3 up = ortho ? axes.up : Cross(right, forward);
    const auto toView = [&](Vec3 p)
    {
        const Vec3 d = p - eye;
        if (view.flatLayers) return Vec3{d.x, d.y, 1.0f};
        return Vec3{Dot(d, right), Dot(d, up), Dot(d, forward)};
    };
    const auto normalToView = [&](Vec3 n) { return Vec3{Dot(n, right), Dot(n, up), Dot(n, forward)}; };

    // Project once to find the part's extent on the picture, then fit it.
    const bool manual = !view.flatLayers && !ortho && framing.eye && framing.perspectiveScale > 0;
    float minX = std::numeric_limits<float>::max(), minY = minX, maxX = -minX, maxY = -minX;
    const auto& fit = framing.fit.empty() ? objects : framing.fit;
    for (const auto& object : fit)
    {
        if (held || manual) break;
        if (!object.mesh) continue;
        for (const auto& vertex : object.mesh->vertices)
        {
            const Vec3 v = toView(TransformPoint(object.world, {vertex[0], vertex[1], vertex[2]}));
            if (v.z <= 1e-4f) continue;
            const float divisor = ortho ? 1.f : v.z;
            minX = std::min(minX, v.x / divisor);
            maxX = std::max(maxX, v.x / divisor);
            minY = std::min(minY, v.y / divisor);
            maxY = std::max(maxY, v.y / divisor);
        }
    }
    const int size = view.size * kSupersample;
    if (!held && !manual && minX > maxX) return picture;
    const float extent = held || manual ? 1.f : std::max({maxX - minX, maxY - minY, 1e-5f});
    const float scale = held ? size * picking->scale : manual ? float(size * framing.perspectiveScale * framing.zoom)
        : float(size) * kFill / extent * float(framing.zoom);
    const float shiftX = manual || held ? 0.f : (minX + maxX) / 2 * scale;
    const float shiftY = manual || held ? 0.f : (minY + maxY) / 2 * scale;
    const float offsetX = held ? size * picking->offsetX : size * float(0.5 + framing.panX) - shiftX;
    const float offsetY = held ? size * picking->offsetY : size * float(0.5 + framing.panY) + shiftY;
    if (!(scale > 0) || !std::isfinite(scale) || !std::isfinite(offsetX) || !std::isfinite(offsetY)) return picture;
    if (picking)
    {
        picking->hits.resize(std::size_t(view.size) * view.size);
        if (!held)
        {
            picking->eye = {eye.x, eye.y, eye.z};
            picking->scale = scale / size;
            picking->offsetX = offsetX / size;
            picking->offsetY = offsetY / size;
        }
    }
    const auto project = [&](Vec3 v)
    {
        const float divisor = ortho ? 1.f : v.z;
        return std::pair{v.x / divisor * scale + offsetX, -v.y / divisor * scale + offsetY};
    };

    std::vector<float> depth(std::size_t(size) * size, 0.0f); // 1/z, larger is nearer
    std::vector<std::array<float, 4>> color(std::size_t(size) * size, {0, 0, 0, 0});

    // A soft shadow under the part, on the ground it stands on.
    if (view.shadow && !view.flatLayers && !ortho)
    {
        const float rx = std::max(high.x - low.x, 0.2f) * 0.62f;
        const float rz = std::max(high.z - low.z, 0.2f) * 0.62f;
        const Vec3 ground{centre.x, low.y, centre.z};
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x)
            {
                // The ground point under this pixel: cast the pixel's ray onto y = low.y.
                const float px = (float(x) + 0.5f - offsetX) / scale;
                const float py = -(float(y) + 0.5f - offsetY) / scale;
                const Vec3 ray = Normalize(right * px + up * py + forward);
                if (std::fabs(ray.y) < 1e-5f) continue;
                const float t = (ground.y - eye.y) / ray.y;
                if (t <= 0) continue;
                const Vec3 at = eye + ray * t;
                const float dx = (at.x - ground.x) / rx, dz = (at.z - ground.z) / rz;
                const float d = dx * dx + dz * dz;
                if (d >= 1) continue;
                const float alpha = 0.22f * (1 - d) * (1 - d);
                color[std::size_t(y) * size + x] = {0, 0, 0, alpha};
            }
    }

    const Vec3 key = Normalize({-0.45f, 0.75f, -0.5f});  // view space: from the upper left, toward the viewer
    const Vec3 fill = Normalize({0.7f, 0.1f, -0.6f});
    for (std::size_t index = 0; index < objects.size(); ++index)
    {
        const auto& object = objects[index];
        if (!object.mesh) continue;
        const auto& mesh = *object.mesh;
        const auto normals = NormalMatrix(object.world);
        const auto drawTriangle = [&](const Projected& a, const Projected& b, const Projected& c)
        {
            const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            if (std::fabs(area) < 1e-9f) return;
            // Focusing a tiny part can project other triangles far outside
            // the frame. Clip in floating point before converting to pixels.
            const auto first = [size](float v) { return int(std::clamp(std::floor(v), 0.f, float(size))); };
            const auto last = [size](float v) { return int(std::clamp(std::ceil(v), -1.f, float(size - 1))); };
            const int x0 = first(std::min({a.x, b.x, c.x})), x1 = last(std::max({a.x, b.x, c.x}));
            const int y0 = first(std::min({a.y, b.y, c.y})), y1 = last(std::max({a.y, b.y, c.y}));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                {
                    const float px = float(x) + 0.5f, py = float(y) + 0.5f;
                    float w0 = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) / area;
                    float w1 = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) / area;
                    float w2 = 1 - w0 - w1;
                    if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                    // Exactly equal depth keeps the first covered layer, including
                    // at triangle seams. The same ordering drives pixel picking.
                    const float invZ = view.flatLayers ? 1.0f : ortho ?
                        1.f / (w0 / a.invZ + w1 / b.invZ + w2 / c.invZ) :
                        w0 * a.invZ + w1 * b.invZ + w2 * c.invZ;
                    const std::size_t at = std::size_t(y) * size + x;
                    if (invZ <= depth[at]) continue;
                    // Perspective-correct texture place.
                    const float u = ortho ? w0 * a.u + w1 * b.u + w2 * c.u :
                        (w0 * a.u * a.invZ + w1 * b.u * b.invZ + w2 * c.u * c.invZ) / invZ;
                    const float v = ortho ? w0 * a.v + w1 * b.v + w2 * c.v :
                        (w0 * a.v * a.invZ + w1 * b.v * b.invZ + w2 * c.v * c.invZ) / invZ;
                    Vec3 n = Normalize(a.normal * w0 + b.normal * w1 + c.normal * w2);
                    // A face seen from behind is lit from the front.
                    if (Dot(n, {0, 0, -1}) < 0) n = n * -1.0f;
                    auto albedo = Sample(mesh, u, v);
                    // A transparent texel cannot cover or pick in front of another layer.
                    if (albedo[3] <= 0) continue;
                    depth[at] = invZ;
                    // Only the centre subsample writes a hit. Other samples
                    // smooth the contour without needing a second depth pass.
                    if (picking && x % kSupersample == kSupersample / 2 && y % kSupersample == kSupersample / 2)
                    {
                        auto& hit = picking->hits[std::size_t(y / kSupersample) * view.size + x / kSupersample];
                        hit = {int(index), ortho ? size / scale : size / (scale * invZ)};
                    }
                    for (int lane = 0; lane < 3; ++lane) albedo[lane] *= view.tint[lane];
                    const float light = 0.40f + 0.62f * std::max(0.0f, Dot(n, key)) +
                                        0.16f * std::max(0.0f, Dot(n, fill)) + 0.08f * (n.y * 0.5f + 0.5f);
                    color[at] = {std::min(1.0f, albedo[0] * light), std::min(1.0f, albedo[1] * light),
                                 std::min(1.0f, albedo[2] * light), albedo[3]};
                }
        };

        constexpr float nearZ = 1e-4f;
        struct Corner { Vec3 position, normal; float u, v; };
        const auto corner = [&](std::size_t i) -> Corner
        {
            const auto& v = mesh.vertices[i];
            return {toView(TransformPoint(object.world, {v[0], v[1], v[2]})),
                    normalToView(TransformNormal(normals, {v[3], v[4], v[5]})), v[6], v[7]};
        };
        const auto projected = [&](const Corner& v) -> Projected
        {
            const auto [x, y] = project(v.position);
            return {x, y, 1.f / v.position.z, v.normal, v.u, v.v};
        };
        std::vector<Projected> points(mesh.vertices.size());
        for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
        {
            const auto v = corner(i);
            if (v.position.z > nearZ) points[i] = projected(v);
        }
        for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3)
        {
            const auto ia = mesh.indices[t], ib = mesh.indices[t + 1], ic = mesh.indices[t + 2];
            if (ia >= points.size() || ib >= points.size() || ic >= points.size()) continue;
            const auto &a = points[ia], &b = points[ib], &c = points[ic];
            if (a.invZ > 0 && b.invZ > 0 && c.invZ > 0)
            {
                drawTriangle(a, b, c);
                continue;
            }
            if (!manual || (a.invZ == 0 && b.invZ == 0 && c.invZ == 0)) continue;

            // Walking past a face can put one or two corners behind the eye.
            // Clip in view space before projecting, including UVs and normals.
            std::array<Projected, 4> clipped;
            int count = 0;
            auto prev = corner(ic);
            for (auto i : {ia, ib, ic})
            {
                const auto at = corner(i);
                const bool inside = at.position.z > nearZ;
                if (inside != (prev.position.z > nearZ))
                {
                    const float f = (nearZ - prev.position.z) / (at.position.z - prev.position.z);
                    auto p = prev.position + (at.position - prev.position) * f;
                    p.z = nearZ;
                    clipped[count++] = projected({p, prev.normal + (at.normal - prev.normal) * f,
                        prev.u + (at.u - prev.u) * f, prev.v + (at.v - prev.v) * f});
                }
                if (inside) clipped[count++] = points[i];
                prev = at;
            }
            for (int i = 2; i < count; ++i) drawTriangle(clipped[0], clipped[i - 1], clipped[i]);
        }
    }

    // Average each block of drawn pixels into one picture pixel.
    picture.width = picture.height = std::uint32_t(view.size);
    picture.rgba8.resize(std::size_t(view.size) * view.size * 4);
    const float samples = float(kSupersample * kSupersample);
    for (int y = 0; y < view.size; ++y)
        for (int x = 0; x < view.size; ++x)
        {
            float r = 0, g = 0, b = 0, alpha = 0;
            for (int sy = 0; sy < kSupersample; ++sy)
                for (int sx = 0; sx < kSupersample; ++sx)
                {
                    const auto& c = color[std::size_t(y * kSupersample + sy) * size + x * kSupersample + sx];
                    r += c[0] * c[3];
                    g += c[1] * c[3];
                    b += c[2] * c[3];
                    alpha += c[3];
                }
            auto* out = &picture.rgba8[(std::size_t(y) * view.size + x) * 4];
            const float a = alpha / samples;
            const float unpremultiply = alpha > 0 ? 1.0f / alpha : 0.0f;
            out[0] = std::uint8_t(std::lround(std::clamp(r * unpremultiply, 0.0f, 1.0f) * 255));
            out[1] = std::uint8_t(std::lround(std::clamp(g * unpremultiply, 0.0f, 1.0f) * 255));
            out[2] = std::uint8_t(std::lround(std::clamp(b * unpremultiply, 0.0f, 1.0f) * 255));
            out[3] = std::uint8_t(std::lround(std::clamp(a, 0.0f, 1.0f) * 255));
        }
    return picture;
}

/// Read only the generation published by the viewport. Never guess from
/// timestamps: a newer directory may belong to a cancelled build.
struct PictureMeshes::Profiles
{
    struct Entry { std::string type, sourceHash, fileHash; };
    std::map<std::string, Entry> files;

    void Load(const fs::path& root)
    {
        if (root.empty()) return;
        const auto bytes = ReadText(root / "manifests/current.json", 16 * 1024 * 1024);
        if (!bytes) return;
        const Json manifest = Json::parse(*bytes, nullptr, false);
        if (!manifest.is_object() || manifest.at("schemaVersion") != 1 || manifest.at("domain") != "assets" ||
            !manifest.at("artifacts").is_array()) return;
        std::map<std::string, Entry> index;
        for (const auto& entry : manifest.at("artifacts"))
        {
            const auto hash = entry.at("fileHash").get<std::string>();
            if (hash.size() != 71 || !hash.starts_with("sha256:") ||
                hash.find_first_not_of("0123456789abcdef", 7) != std::string::npos ||
                entry.at("path") != "objects/" + hash.substr(7) + ".json") continue;
            const auto key = entry.at("artifactId").get<std::string>();
            const Entry file{entry.at("artifactType").get<std::string>(),
                             entry.at("sourceHash").get<std::string>(), hash};
            if (!index.emplace(key, file).second) return;
        }
        files = std::move(index);
    }

    Json Payload(const fs::path& root, const std::string& key, const std::string& type,
                 const std::string& sourceHash) const
    {
        const auto it = files.find(key);
        if (it == files.end() || it->second.type != type || it->second.sourceHash != sourceHash) return {};
        const auto& hash = it->second.fileHash;
        const auto bytes = ReadText(root / "objects" / (hash.substr(7) + ".json"), 32 * 1024 * 1024);
        if (!bytes || HashDocumentBytes(*bytes) != hash) return {};
        Json artifact = Json::parse(*bytes, nullptr, false);
        if (!artifact.is_object() || artifact.at("schemaVersion") != 1 || artifact.at("artifactId") != key ||
            artifact.at("artifactType") != type || artifact.at("sourceHash") != sourceHash) return {};
        return std::move(artifact.at("payload"));
    }
};

std::unique_ptr<PictureMesh> PictureMeshes::ProjectModel(const fs::path& file, const std::string& id)
{
    const auto bytes = ReadText(file, 64 * 1024 * 1024);
    if (!bytes) return nullptr;
    try
    {
        const Json model = Json::parse(*bytes, nullptr, false);
        if (!model.is_object() || !model.contains("geometry")) return nullptr;
        if (model.at("schemaVersion") == 1)
        {
            const Json empty;
            return FromModelData(model.at("geometry"), model.contains("material") ? model.at("material") : empty);
        }
        if (model.at("schemaVersion") != 2 || model.at("kind") != "static-model" || model.at("assetId") != id ||
            (!model.at("geometry").contains("profile") && !model.at("geometry").contains("paint") &&
             !model.at("geometry").contains("quadMesh"))) return nullptr;
        if (!profiles_)
        {
            profiles_ = std::make_unique<Profiles>();
            profiles_->Load(publishedContent_);
        }
        const auto source = HashDocumentBytes(*bytes);
        if (source.empty()) return nullptr;
        const auto geometry = profiles_->Payload(publishedContent_, id + ".mesh", "renderer.mesh", source);
        if (!geometry.is_object() || geometry.at("primitive") != "triangles") return nullptr;
        const auto material = profiles_->Payload(publishedContent_, id + ".material", "renderer.material", source);
        if (!material.is_object() || material.at("shader") != "renderer.solid") return nullptr;
        return FromModelData(geometry, material);
    }
    catch (const Json::exception&)
    {
        return nullptr;
    }
}

PictureMeshes::PictureMeshes(const SagaAssetCatalog* catalog, fs::path projectRoot, SagaModelDecoder decodePng,
                             fs::path publishedContent)
    : catalog_(catalog), projectRoot_(std::move(projectRoot)), decodePng_(decodePng),
      publishedContent_(std::move(publishedContent))
{
}

PictureMeshes::~PictureMeshes() = default;

const PictureMesh* PictureMeshes::Find(const std::string& meshAssetId)
{
    if (const auto found = meshes_.find(meshAssetId); found != meshes_.end()) return found->second.get();
    std::unique_ptr<PictureMesh> mesh = Primitive(meshAssetId);
    const std::string suffix = ".mesh";
    if (!mesh && meshAssetId.size() > suffix.size() && meshAssetId.ends_with(suffix))
    {
        const auto id = meshAssetId.substr(0, meshAssetId.size() - suffix.size());
        if (id.front() == '.' || id.back() == '.' ||
            id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") != std::string::npos)
            return nullptr;
        // The project's own copy first: it is what the game shows.
        std::error_code error;
        const auto copy = projectRoot_ / "Content" / "Models" / id / "model.asset.json";
        const bool inProject = !projectRoot_.empty() && fs::is_regular_file(copy, error);
        if (inProject) mesh = ProjectModel(copy, id);
        const auto* item = !inProject && catalog_ ? catalog_->Find(id) : nullptr;
        if (item && !item->models.empty())
        {
            std::ifstream file(catalog_->root / item->models.front().file, std::ios::binary);
            const std::vector<std::uint8_t> glb{std::istreambuf_iterator<char>(file), {}};
            std::string problem;
            if (auto model = SagaEngine::Resources::ImportStaticModel(glb, problem))
                mesh = FromStaticModel(*model, decodePng_);
        }
    }
    const auto* result = mesh.get();
    meshes_.emplace(meshAssetId, std::move(mesh));
    return result;
}

std::optional<SagaModelImage> RenderModelPicture(const std::string& id, PictureMeshes& meshes, int size)
{
    const auto* mesh = meshes.Find(id + ".mesh");
    if (!mesh) return std::nullopt;
    const bool flat = std::all_of(mesh->vertices.begin(), mesh->vertices.end(),
                                  [](const auto& vertex) { return vertex[2] == 0; });
    const auto view = flat ? PictureView{size, 0, 0, false} : PictureView{size};
    auto picture = RenderPicture({PictureObject{mesh}}, view);
    if (picture.rgba8.empty()) return std::nullopt;
    return picture;
}

std::vector<PictureObject> PartPictureObjects(const KitItem& part, PictureMeshes& meshes)
{
    std::vector<Mat4> worlds(part.objects.size());
    std::vector<bool> done(part.objects.size());
    std::vector<const PictureMesh*> shown(part.objects.size());
    std::vector<Mat4> locals(part.objects.size());
    for (std::size_t i = 0; i < part.objects.size(); ++i)
    {
        locals[i] = Compose({}, {0, 0, 0, 1}, {1, 1, 1});
        const Json components = Json::parse(part.objects[i].componentsJson, nullptr, false);
        if (!components.is_array()) continue;
        for (const auto& component : components)
        {
            if (!component.is_object()) continue;
            const auto type = component.value("type", std::string{});
            if (type == "Transform")
            {
                const auto read = [&component](const char* name, std::size_t count, std::array<float, 4> fallback)
                {
                    if (component.contains(name) && component[name].is_array() && component[name].size() == count)
                        for (std::size_t lane = 0; lane < count; ++lane)
                            if (component[name][lane].is_number()) fallback[lane] = component[name][lane].get<float>();
                    return fallback;
                };
                const auto p = read("position", 3, {0, 0, 0, 0});
                const auto r = read("rotation", 4, {0, 0, 0, 1});
                const auto s = read("scale", 3, {1, 1, 1, 0});
                locals[i] = Compose({p[0], p[1], p[2]}, r, {s[0], s[1], s[2]});
            }
            else if (type == "MeshRenderer")
                shown[i] = meshes.Find(component.value("meshAssetId", std::string{}));
        }
    }
    // Parents come before their children in a saved part, but follow the
    // chain anyway, and stop at a loop.
    const std::function<Mat4(std::size_t, int)> world = [&](std::size_t i, int hops) -> Mat4
    {
        if (done[i]) return worlds[i];
        const auto parent = part.objects[i].parent;
        Mat4 result = locals[i];
        if (parent && *parent < part.objects.size() && *parent != i && hops < 64)
            result = Multiply(world(*parent, hops + 1), locals[i]);
        worlds[i] = result;
        done[i] = true;
        return result;
    };
    std::vector<PictureObject> objects;
    for (std::size_t i = 0; i < part.objects.size(); ++i)
        if (shown[i]) objects.push_back({shown[i], world(i, 0)});
    return objects;
}

std::optional<SagaModelImage> RenderPartPicture(const KitItem& part, PictureMeshes& meshes, const PictureView& view)
{
    const auto objects = PartPictureObjects(part, meshes);
    if (objects.empty()) return std::nullopt;
    auto picture = RenderPicture(objects, view);
    if (picture.rgba8.empty()) return std::nullopt;
    return picture;
}

} // namespace SagaEditor
