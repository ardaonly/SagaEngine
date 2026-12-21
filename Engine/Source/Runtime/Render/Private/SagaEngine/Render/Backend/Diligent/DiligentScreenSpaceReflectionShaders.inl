/// @file DiligentScreenSpaceReflectionShaders.inl
/// @brief Shaders of screen-space reflections, included from
///        DiligentScreenSpaceReflectionPass.cpp: the depth pyramid (Hi-Z)
///        in compute, then a copy of the scene, the trace and the composite
///        as fullscreen pixel shaders.
///
/// Bindings follow SagaGraphics names: the constants as SagaConstants0,
/// sampled texture slot N as SagaTextureN with its sampler, where it has
/// one, as SagaTextureN_sampler, and storage slot N as SagaStorageN.

namespace ScreenSpaceReflectionShaders
{

// Mip 0 of the pyramid: the scene's depth as it is.
static constexpr char kHiZCopyCS[] = R"(
cbuffer SagaConstants0
{
    float4 g_Size; // xy size of the mip written
};

Texture2D<float>   SagaTexture1;
RWTexture2D<float> SagaStorage2;

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    if (any(id >= (uint2)g_Size.xy))
        return;
    SagaStorage2[id] = SagaTexture1.Load(int3(id, 0));
}
)";

// Each texel of a mip keeps the nearest depth of the texels below it. A
// mip of odd size also takes the extra row or column of the one below, so
// nothing is left out.
static constexpr char kHiZDownCS[] = R"(
cbuffer SagaConstants0
{
    float4 g_Size; // xy size of the mip read, zw size of the mip written
};

RWTexture2D<float> SagaStorage2;
RWTexture2D<float> SagaStorage3;

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    const uint2 below = (uint2)g_Size.xy;
    const uint2 size = (uint2)g_Size.zw;
    if (any(id >= size))
        return;
    const uint2 extent = uint2((below.x & 1u) != 0u && id.x == size.x - 1u ? 3u : 2u,
                               (below.y & 1u) != 0u && id.y == size.y - 1u ? 3u : 2u);
    float nearest = 1.0;
    for (uint y = 0; y < extent.y; ++y)
    {
        for (uint x = 0; x < extent.x; ++x)
        {
            const uint2 texel = min(id * 2u + uint2(x, y), below - 1u);
            nearest = min(nearest, SagaStorage2[texel]);
        }
    }
    SagaStorage3[id] = nearest;
}
)";

static constexpr char kFullscreenInput[] = R"(
struct FullscreenOutput
{
    float4 Pos : SV_POSITION;
    float2 UV  : TEXCOORD0;
};
)";

// The lit scene as it stands, copied so its mips can be made and the
// composite can write the scene while reading it.
static constexpr char kCopyPS[] = R"(
Texture2D SagaTexture0;

float4 main(in FullscreenOutput In) : SV_Target
{
    return SagaTexture0.Load(int3(In.Pos.xy, 0));
}
)";

// One ray per pixel along the mirror direction, through the depth pyramid:
// above the nearest depth of a cell the ray skips the whole cell and moves
// to a coarser mip; below it, it moves to a finer one, down to a hit in one
// pixel. Behind a pixel's surface the ray hits only where it crossed the
// surface since the pixel before, or lies just behind it, so a ray passing
// behind an object goes on to what lies beyond. The hit's colour is read
// from the scene's mips, blurred more for rougher surfaces and longer rays.
// Written premultiplied by how much the hit can be trusted.
static constexpr char kTracePS[] = R"(
cbuffer SagaConstants0
{
    float4x4 g_Proj;    // view to clip
    float4x4 g_InvProj; // clip to view
    float4x4 g_View;    // world to view
    float4   g_Size;    // xy scene size, zw trace size
    float4   g_Trace;   // x steps, y coarsest mip, z longest ray in metres, w roughest surface
    float4   g_Scene;   // x mips of the scene copy minus 1, y scene pixels per traced pixel
};

Texture2D<float> SagaTexture1;      // depth pyramid
Texture2D        SagaTexture2;      // world normal, roughness
Texture2D        SagaTexture3;      // reflection weight
Texture2D        SagaTexture4;      // scene copy with mips
SamplerState     SagaTexture4_sampler;

float3 ViewPosition(float2 uv, float depth)
{
    float4 view = mul(g_InvProj, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0));
    return view.xyz / view.w;
}

float3 ScreenPosition(float3 view)
{
    float4 clip = mul(g_Proj, float4(view, 1.0));
    clip.xyz /= clip.w;
    return float3(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5, clip.z);
}

float ViewDistance(float depth)
{
    return -ViewPosition(float2(0.5, 0.5), depth).z;
}

float2 MipSize(int level)
{
    return max(floor(g_Size.xy / exp2((float)level)), 1.0);
}

// Parameter along `dir` where the ray from `start` leaves the cell it is in.
float CellExit(float3 start, float3 dir, float2 cell, float2 cells)
{
    float2 bound = (cell + step(0.0, dir.xy)) / cells;
    float2 t = float2(abs(dir.x) > 1e-7 ? (bound.x - start.x) / dir.x : 1e9,
                      abs(dir.y) > 1e-7 ? (bound.y - start.y) / dir.y : 1e9);
    return min(t.x, t.y);
}

bool Trace(float3 start, float3 dir, float tStart, float pixels, out float3 hit)
{
    const int coarsest = (int)g_Trace.y;
    const int steps = (int)g_Trace.x;
    int level = 0;
    float t = tStart;
    hit = start;
    for (int i = 0; i < steps; ++i)
    {
        float3 p = start + dir * t;
        if (t > 1.0 || any(p.xy < 0.0) || any(p.xy > 1.0) || p.z <= 0.0)
            return false;
        float2 cells = MipSize(level);
        float2 cell = min(floor(p.xy * cells), cells - 1.0);
        float nearest = SagaTexture1.Load(int3(cell, level));
        // A little past the edge, so the next cell is the one looked at.
        float exitT = CellExit(start, dir, cell, cells) + 0.25 / max(cells.x, cells.y);
        if (p.z < nearest)
        {
            // Nothing was drawn where the depth is still at the far plane.
            float surfaceT = dir.z > 1e-7 && nearest < 1.0 ? (nearest - start.z) / dir.z : 1e9;
            if (surfaceT < exitT)
            {
                t = max(surfaceT, t);
                if (level == 0)
                {
                    hit = start + dir * t;
                    return true;
                }
                --level;
            }
            else
            {
                t = exitT;
                level = min(level + 1, coarsest);
            }
        }
        else if (level > 0)
        {
            --level;
        }
        else
        {
            // Behind the surface of this pixel. Where the surface runs on
            // from the pixel the ray came from and the ray was in front of
            // it there, the ray went through it. Otherwise, as where the
            // surface jumps forward at an object's edge or the ray was
            // already behind it, the ray may be passing behind an object,
            // so it counts only close behind it.
            float here = ViewDistance(nearest);
            float3 back = p - dir / pixels;
            float before = ViewDistance(SagaTexture1.Load(int3(clamp(back.xy * g_Size.xy, 0.0, g_Size.xy - 1.0), 0)));
            float behind = ViewDistance(p.z) - here;
            bool continuous = abs(here - before) < max(0.25, 0.05 * here);
            bool crossed = ViewDistance(back.z) < before;
            if ((continuous && crossed) || behind < max(0.15, 0.02 * here))
            {
                hit = p;
                return true;
            }
            t = exitT;
        }
    }
    return false;
}

float4 main(in FullscreenOutput In) : SV_Target
{
    const float scale = g_Scene.y;
    const int2 pixel = int2(floor(In.Pos.xy) * scale);
    const float4 normalRoughness = SagaTexture2.Load(int3(pixel, 0));
    const float3 weight = SagaTexture3.Load(int3(pixel, 0)).rgb;
    const float roughness = normalRoughness.a;
    if (max(weight.r, max(weight.g, weight.b)) <= 0.0 || roughness >= g_Trace.w)
        return float4(0.0, 0.0, 0.0, 0.0);
    const float depth = SagaTexture1.Load(int3(pixel, 0));
    if (depth >= 1.0)
        return float4(0.0, 0.0, 0.0, 0.0);

    const float2 uv = (float2(pixel) + 0.5 * scale) / g_Size.xy;
    const float3 position = ViewPosition(uv, depth);
    const float3 normal = normalize(mul((float3x3)g_View, normalRoughness.xyz));
    const float3 ray = reflect(normalize(position), normal);

    // The ray ends at its longest length or just before the near plane.
    const float nearDistance = ViewDistance(0.0);
    float rayLength = g_Trace.z;
    if (ray.z > 1e-5)
        rayLength = min(rayLength, (-nearDistance * 1.01 - position.z) / ray.z);
    if (rayLength <= 0.0)
        return float4(0.0, 0.0, 0.0, 0.0);
    const float3 start = float3(uv, depth);
    const float3 dir = ScreenPosition(position + ray * rayLength) - start;
    const float pixels = max(abs(dir.x) * g_Size.x, abs(dir.y) * g_Size.y);
    if (pixels < 1.0)
        return float4(0.0, 0.0, 0.0, 0.0);

    float3 hit;
    if (!Trace(start, dir, 1.5 * scale / pixels, pixels, hit))
        return float4(0.0, 0.0, 0.0, 0.0);

    // A hit on the back of a surface shows what cannot be seen.
    const float3 hitNormal = SagaTexture2.Load(int3(hit.xy * g_Size.xy, 0)).xyz;
    if (dot(hitNormal, hitNormal) > 0.0 &&
        dot(normalize(mul((float3x3)g_View, hitNormal)), ray) > 0.1)
        return float4(0.0, 0.0, 0.0, 0.0);

    const float2 edges = min(hit.xy, 1.0 - hit.xy);
    const float edgeFade = saturate(min(edges.x, edges.y) / 0.1);
    const float facingFade = saturate(1.0 - max(ray.z, 0.0) * 2.0);
    // A ray cannot come back to the plane it left. A hit there is the
    // surface itself, found because a pixel's depth stands for all of it.
    const float3 hitPosition = ViewPosition(hit.xy, hit.z);
    if (abs(dot(hitPosition - position, normal)) < 0.01 * -position.z)
        return float4(0.0, 0.0, 0.0, 0.0);
    const float travelled = distance(hitPosition, position);
    const float distanceFade = 1.0 - saturate((travelled / g_Trace.z - 0.8) / 0.2);
    const float roughnessFade = saturate((g_Trace.w - roughness) / 0.2);
    const float confidence = edgeFade * facingFade * distanceFade * roughnessFade;

    const float footprint = roughness * distance(hit.xy * g_Size.xy, uv * g_Size.xy) * 0.25;
    const float mip = min(log2(1.0 + footprint), g_Scene.x);
    const float3 color = SagaTexture4.SampleLevel(SagaTexture4_sampler, hit.xy, mip).rgb;
    return float4(color * confidence, confidence);
}
)";

// Swaps the ambient reflection the opaque draws added for the traced one,
// as far as the trace can be trusted: colour + weight * (traced - ambient).
static constexpr char kCompositePS[] = R"(
Texture2D    SagaTexture0;          // scene copy
Texture2D    SagaTexture1;          // traced reflection, premultiplied
SamplerState SagaTexture1_sampler;
Texture2D    SagaTexture3;          // reflection weight
Texture2D    SagaTexture4;          // ambient reflection

float4 main(in FullscreenOutput In) : SV_Target
{
    const int3 pixel = int3(In.Pos.xy, 0);
    const float4 scene = SagaTexture0.Load(pixel);
    const float4 traced = SagaTexture1.SampleLevel(SagaTexture1_sampler, In.UV, 0.0);
    if (traced.a <= 0.0)
        return scene;
    const float3 weight = SagaTexture3.Load(pixel).rgb;
    const float3 ambient = SagaTexture4.Load(pixel).rgb;
    return float4(scene.rgb + weight * (traced.rgb - traced.a * ambient), scene.a);
}
)";

} // namespace ScreenSpaceReflectionShaders
