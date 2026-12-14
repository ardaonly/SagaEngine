// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Render/Debug/DebugDrawBatch.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace SagaEngine::Render::Debug
{
namespace
{
using namespace DebugDraw;
constexpr unsigned kSides = 24;
constexpr unsigned kRings = 6;
constexpr std::size_t kMaxVertices = 524288;

Vec3 Unit(Vec3 d)
{
    const float length = d.Length();
    return length > 0 ? d / length : Vec3::Up();
}

const auto& Circle()
{
    static const auto points = [] {
        std::array<Vec2, kSides> p{};
        for (unsigned i = 0; i < kSides; ++i)
        {
            const float t = 2 * std::numbers::pi_v<float> * i / kSides;
            p[i] = {std::cos(t), std::sin(t)};
        }
        return p;
    }();
    return points;
}

bool Valid(const Vertex& v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
}

struct Builder
{
    const Math::Mat4& vp;
    Vec2 size;
    Vertices& dst;
    const Style& style;
    bool screen;

    Vertex Project(Vec3 p, float shade = 1.f) const
    {
        Color c = style.color;
        c.r *= shade;
        c.g *= shade;
        c.b *= shade;
        if (screen) return {2*p.x/size.x - 1, 1 - 2*p.y/size.y, 0, 1, c};
        const auto component = [&](int row) {
            return vp.At(row,0)*p.x + vp.At(row,1)*p.y + vp.At(row,2)*p.z + vp.At(row,3);
        };
        return {component(0), component(1), component(2), component(3), c};
    }

    void Triangle(Vertex a, Vertex b, Vertex c)
    {
        if (Valid(a) && Valid(b) && Valid(c))
            dst.insert(dst.end(), {a,b,c});
    }

    void Stroke(Vec3 a, Vec3 b)
    {
        Vertex p = Project(a), q = Project(b);
        if (!Valid(p) || !Valid(q) || (p.z < 0 && q.z < 0)) return;
        // Clip to the ZO near plane before dividing by w. Let the GPU
        // clip the extruded edges against the sides and far plane.
        if (p.z < 0) std::swap(p, q);
        if (q.z < 0)
        {
            const float t = p.z / (p.z - q.z);
            q = {std::lerp(p.x,q.x,t), std::lerp(p.y,q.y,t), 0,
                 std::lerp(p.w,q.w,t), q.color};
        }
        if (!(p.w > 0 && q.w > 0)) return;
        const float dx = (q.x/q.w - p.x/p.w) * size.x;
        const float dy = (q.y/q.w - p.y/p.w) * size.y;
        const float len = std::hypot(dx, dy);
        if (!(len > 1.e-6f)) return;
        const auto edge = [&](Vertex v, float width) {
            v.x -= dy / len * width / size.x * v.w;
            v.y += dx / len * width / size.y * v.w;
            return v;
        };
        const auto l = edge(p, style.width), r = edge(p, -style.width);
        const auto u = edge(q, style.width), v = edge(q, -style.width);
        Triangle(l,r,u);
        Triangle(u,r,v);
    }

    void Quad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, float shade = 1)
    {
        auto p = Project(a,shade), q = Project(b,shade);
        auto r = Project(c,shade), s = Project(d,shade);
        Triangle(p,q,r);
        Triangle(p,r,s);
    }

    void Box(const Command& cmd)
    {
        const Vec3 u = cmd.rotation.Rotate({cmd.b.x,0,0});
        const Vec3 v = cmd.rotation.Rotate({0,cmd.b.y,0});
        const Vec3 w = cmd.rotation.Rotate({0,0,cmd.b.z});
        const auto sides = [&](Vec3 x, Vec3 y, Vec3 z) {
            for (float sign : {-1.f, 1.f})
            {
                const Vec3 p = cmd.a + z*sign;
                if (style.filled)
                {
                    const float light = Unit(z).Dot({-.45f,.8f,.38f}) * sign;
                    Quad(p-x-y,p+x-y,p+x+y,p-x+y,.42f + .58f * std::max(0.f,light));
                }
                else
                {
                    Stroke(p-x-y,p+x-y);
                    Stroke(p-x+y,p+x+y);
                }
            }
        };
        sides(u,v,w);
        sides(v,w,u);
        sides(w,u,v);
    }

    void Capsule(const Command& cmd)
    {
        const Vec3 axis = Unit(cmd.b - cmd.a);
        const Vec3 u = Unit(axis.Cross(std::abs(axis.y) < .9f ? Vec3::Up() : Vec3::Right()));
        const Vec3 v = axis.Cross(u);
        const auto radial = [&](unsigned i) {
            const Vec2 p = Circle()[i % kSides];
            return u*p.x + v*p.y;
        };
        const bool sphere = (cmd.b-cmd.a).Dot(cmd.b-cmd.a) == 0;
        if (!style.filled)
        {
            for (unsigned i = 0; i < kSides; ++i)
            {
                const Vec3 p = radial(i)*cmd.radius, q = radial(i+1)*cmd.radius;
                Stroke(cmd.a+p,cmd.a+q);
                if (!sphere) Stroke(cmd.b+p,cmd.b+q);
            }
            for (unsigned i = 0; i < kSides; i += kSides/4)
            {
                const auto dir = radial(i)*cmd.radius;
                if (!sphere) Stroke(cmd.a+dir,cmd.b+dir);
                for (float sign : {-1.f,1.f})
                {
                    const auto centre = sign < 0 ? cmd.a : cmd.b;
                    auto last = centre + dir;
                    for (unsigned j = 1; j <= kRings; ++j)
                    {
                        const Vec2 p = Circle()[j];
                        const auto next = centre + dir*p.x + axis*(sign*p.y*cmd.radius);
                        Stroke(last,next);
                        last = next;
                    }
                }
            }
            return;
        }

        // Latitude rings around the capsule axis. Apply simple directional
        // shading without any scene material, texture or light dependency.
        std::array<Vertex,kSides> previous{}, current{};
        for (int j = -int(kRings); j <= int(kRings)+1; ++j)
        {
            if (sphere && j == 1) continue;
            const bool upper = j > 0;
            const Vec2 lat = Circle()[upper ? j-1 : -j];
            for (unsigned i = 0; i < kSides; ++i)
            {
                const Vec3 normal = radial(i)*lat.x + axis*(upper ? lat.y : -lat.y);
                const float shade = .42f + .58f * std::max(0.f, normal.Dot({-.45f,.8f,.38f}));
                current[i] = Project((upper ? cmd.b : cmd.a) + normal*cmd.radius, shade);
            }
            if (j > -int(kRings))
            {
                for (unsigned i = 0; i < kSides; ++i)
                {
                    const unsigned next = (i+1)%kSides;
                    if (j != 1-int(kRings)) Triangle(previous[i], previous[next], current[i]);
                    if (j != int(kRings)+1) Triangle(current[i], previous[next], current[next]);
                }
            }
            previous = current;
        }
    }

    void Append(const Command& c)
    {
        switch (c.shape)
        {
        case Shape::Line:
        case Shape::Line2D: Stroke(c.a,c.b); break;
        case Shape::Box: Box(c); break;
        case Shape::Capsule: Capsule(c); break;
        case Shape::Rect2D:
        {
            const Vec3 u{c.b.x,c.a.y,0}, v{c.a.x,c.b.y,0};
            if (style.filled) Quad(c.a,u,c.b,v);
            else { Stroke(c.a,u); Stroke(u,c.b); Stroke(c.b,v); Stroke(v,c.a); }
            break;
        }
        case Shape::Circle2D:
        {
            auto last = c.a + Vec3{c.radius,0,0};
            for (unsigned i = 1; i <= kSides; ++i)
            {
                const auto p = Circle()[i%kSides];
                const auto next = c.a + Vec3{p.x,p.y,0} * c.radius;
                if (style.filled) Triangle(Project(c.a),Project(last),Project(next));
                else Stroke(last,next);
                last = next;
            }
            break;
        }
        }
    }
};
} // namespace

void Batches::Build(const DebugDraw::Frame& frame, const Math::Mat4& vp,
                    std::uint32_t width, std::uint32_t height)
{
    tested.clear();
    hidden.clear();
    overlay.clear();
    screen.clear();
    dropped = frame.dropped;
    if (!width || !height) return;
    const Vec2 pixels{float(width),float(height)};
    const Vec2 canvas = frame.canvas.x > 0 && frame.canvas.y > 0 ? frame.canvas : pixels;
    std::size_t used = 0;
    for (const auto& cmd : frame.commands)
    {
        const bool flat = cmd.shape == Shape::Line2D || cmd.shape == Shape::Circle2D || cmd.shape == Shape::Rect2D;
        const bool xray = !flat && cmd.style.depth == Depth::XRay;
        auto& dst = flat ? screen : cmd.style.depth == Depth::Overlay ? overlay : tested;
        const auto start = dst.size();
        if (used < kMaxVertices) Builder{vp,flat ? canvas : pixels,dst,cmd.style,flat}.Append(cmd);
        const auto count = (dst.size()-start) * (xray ? 2u : 1u);
        if (used >= kMaxVertices || count > kMaxVertices-used)
        {
            dst.resize(start);
            ++dropped;
            continue;
        }
        used += count;
        if (xray)
        {
            for (std::size_t i = start; i < dst.size(); ++i)
            {
                auto v = dst[i];
                v.color.a *= .22f;
                hidden.push_back(v);
            }
        }
    }
}
} // namespace SagaEngine::Render::Debug
