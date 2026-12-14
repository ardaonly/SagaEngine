// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/DebugDraw/DebugDrawBatch.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace SagaEngine::DebugDraw
{
namespace
{
constexpr unsigned kSides = 24;
constexpr unsigned kRings = 6;
constexpr std::size_t kMaxVertices = 524288;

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
        const auto clip = vp.TransformPointHomogeneous(p);
        return {clip[0], clip[1], clip[2], clip[3], c};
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
                    const float light = z.TryNormalize().value_or(Vec3::Up()).Dot({-.45f,.8f,.38f}) * sign;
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
        // Coincident endpoints describe a sphere. Preserve a right-handed
        // frame even when there is no axis to normalize.
        const Vec3 delta = cmd.b - cmd.a;
        if (!delta.IsFinite()) return;
        const bool sphere = delta.x == 0 && delta.y == 0 && delta.z == 0;
        const auto basis = Math::OrthonormalBasis(delta).value_or(
            Math::Basis3{Vec3::Right(), Vec3::Forward(), Vec3::Up()});
        const auto& axis = basis.normal;
        const auto& u = basis.tangent;
        const auto& v = basis.bitangent;
        const auto radial = [&](unsigned i) {
            const Vec2 p = Circle()[i % kSides];
            return u*p.x + v*p.y;
        };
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

    // Cylinder and cone share the same radial samples and cap winding.
    // A cone has a single tip, so no top ring or degenerate quads are emitted.
    void Axial(Vec3 base, Vec3 end, float radius, bool cone)
    {
        const Vec3 axis = end-base;
        const auto basis = Math::OrthonormalBasis(axis);
        if (!basis) return;
        const auto radial = [&](unsigned i) {
            const auto p = Circle()[i % kSides];
            return basis->tangent*p.x + basis->bitangent*p.y;
        };
        const auto shade = [](Vec3 n) {
            return .42f + .58f * std::max(0.f, n.Dot({-.45f,.8f,.38f}));
        };
        const float length = axis.Length();
        const float bottom = shade(-basis->normal), top = shade(basis->normal);
        for (unsigned i = 0; i < kSides; ++i)
        {
            const Vec3 u = radial(i), v = radial(i+1);
            const Vec3 a = base+u*radius, b = base+v*radius;
            const Vec3 c = end+v*radius, d = end+u*radius;
            if (!style.filled)
            {
                Stroke(a,b);
                if (!cone) Stroke(d,c);
                if (i % (kSides/4) == 0) Stroke(a,cone ? end : d);
                continue;
            }
            Triangle(Project(base,bottom),Project(b,bottom),Project(a,bottom));
            const auto side = [&](Vec3 n) {
                return shade(cone ? (n*length + basis->normal*radius).NormalizedOrZero(0.f) : n);
            };
            const float s = side(u), t = side(v);
            if (cone)
                Triangle(Project(a,s),Project(b,t),Project(end,(s+t)*.5f));
            else
            {
                Triangle(Project(a,s),Project(b,t),Project(c,t));
                Triangle(Project(a,s),Project(c,t),Project(d,s));
                Triangle(Project(end,top),Project(d,top),Project(c,top));
            }
        }
    }

    void Arrow(Vec3 start, Vec3 tip)
    {
        const Vec3 delta = tip-start;
        const float length = delta.Length();
        const Vec3 neck = start + delta*.76f;
        if (style.filled) Axial(start,neck,length*.023f,false);
        else Stroke(start,neck);
        Axial(neck,tip,length*.085f,true);
    }

    void Append(const Command& c)
    {
        switch (c.shape)
        {
        case Shape::Line:
        case Shape::Line2D: Stroke(c.a,c.b); break;
        case Shape::Triangle:
            if (style.filled) Triangle(Project(c.a), Project(c.b), Project(c.third));
            else { Stroke(c.a,c.b); Stroke(c.b,c.third); Stroke(c.third,c.a); }
            break;
        case Shape::Box: Box(c); break;
        case Shape::Capsule: Capsule(c); break;
        case Shape::Cylinder: Axial(c.a,c.b,c.radius,false); break;
        case Shape::Cone: Axial(c.a,c.b,c.radius,true); break;
        case Shape::Arrow: Arrow(c.a,c.b); break;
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

void Batches::Build(const Frame& frame, const Math::Mat4& vp,
                    std::uint32_t width, std::uint32_t height, const Font* font)
{
    tested.clear();
    hidden.clear();
    overlay.clear();
    screen.clear();
    dropped = frame.dropped;
    if (!width || !height)
    {
        text.Build(frame, vp, {}, nullptr, 0);
        return;
    }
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
    dropped += text.Build(frame, vp, canvas, font, kMaxVertices - used);
}
} // namespace SagaEngine::DebugDraw
