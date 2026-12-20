/// @file DiligentMotionBlurShaders.inl
/// @brief Motion blur, included from DiligentMotionBlurPass.cpp. Bindings
///        follow SagaGraphics names: the constants as SagaConstants0,
///        texture slot N as SagaTextureN and storage slot N as SagaStorageN.

namespace MotionBlurShaders
{

static constexpr char kConstantsHLSL[] = R"(
cbuffer SagaConstants0
{
    float4x4 g_InvViewProj;        // this frame's clip to world, as drawn
    float4x4 g_UnjitteredViewProj; // this frame's world to clip, without jitter
    float4x4 g_PrevViewProj;       // last frame's world to clip, without jitter
    float4x4 g_InvProj;            // clip to view, as drawn
    float4   g_Size;               // xy scene size, zw tile grid size
    float4   g_Blur;               // x pixels per UV of motion, y longest radius, z tile size, w samples
};
)";

// Each pixel's blur: half the way it moved over the time the shutter is
// open, in pixels to either side, no longer than the longest radius, and
// its view depth. Pixels no opaque draw wrote, such as the sky, move with
// the camera alone.
static constexpr char kVelocityCS[] = R"(
Texture2D<float>    SagaTexture1; // the scene's depth
Texture2D<float4>   SagaTexture2; // motion: xy in UV, z drawn
RWTexture2D<float4> SagaStorage3; // blur in pixels and view depth

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_Size.xy)))
        return;
    int2 pixel = int2(id.xy);
    float depth = SagaTexture1.Load(int3(pixel, 0));
    float2 ndc = (float2(pixel) + 0.5) / g_Size.xy * float2(2.0, -2.0) + float2(-1.0, 1.0);
    float4 motion = SagaTexture2.Load(int3(pixel, 0));
    float2 moved = motion.xy;
    if (motion.z < 0.5)
    {
        float4 world = mul(g_InvViewProj, float4(ndc, depth, 1.0));
        world /= world.w;
        float4 now = mul(g_UnjitteredViewProj, world);
        float4 before = mul(g_PrevViewProj, world);
        moved = (now.xy / now.w - before.xy / before.w) * float2(0.5, -0.5);
    }
    float2 blur = moved * g_Size.xy * g_Blur.x;
    float length2 = dot(blur, blur);
    if (length2 > g_Blur.y * g_Blur.y)
        blur *= g_Blur.y * rsqrt(length2);
    float4 view = mul(g_InvProj, float4(ndc, depth, 1.0));
    SagaStorage3[pixel] = float4(blur, max(-view.z / view.w, 0.0001), 0.0);
}
)";

// The fastest blur of each tile, as wide as the longest radius.
static constexpr char kTileCS[] = R"(
Texture2D<float4>   SagaTexture1; // blur and view depth
RWTexture2D<float4> SagaStorage2; // the tile's fastest blur

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_Size.zw)))
        return;
    int size = int(g_Blur.z + 0.5);
    int2 first = int2(id.xy) * size;
    int2 last = min(first + size, int2(g_Size.xy)) - 1;
    float2 fastest = 0.0;
    float most = 0.0;
    for (int y = first.y; y <= last.y; ++y)
    {
        for (int x = first.x; x <= last.x; ++x)
        {
            float2 blur = SagaTexture1.Load(int3(x, y, 0)).xy;
            float length2 = dot(blur, blur);
            if (length2 > most)
            {
                most = length2;
                fastest = blur;
            }
        }
    }
    SagaStorage2[id.xy] = float4(fastest, sqrt(most), 0.0);
}
)";

// The fastest blur of a tile and the eight around it: a pixel's blur
// reaches no farther than one tile, so this is all that can cover it.
static constexpr char kNeighbourCS[] = R"(
Texture2D<float4>   SagaTexture1; // each tile's fastest blur
RWTexture2D<float4> SagaStorage2; // the fastest around it

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_Size.zw)))
        return;
    int2 last = int2(g_Size.zw) - 1;
    float4 fastest = 0.0;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            int2 tile = clamp(int2(id.xy) + int2(x, y), int2(0, 0), last);
            float4 blur = SagaTexture1.Load(int3(tile, 0));
            if (blur.z > fastest.z)
                fastest = blur;
        }
    }
    SagaStorage2[id.xy] = fastest;
}
)";

// McGuire's reconstruction filter: taps along the fastest blur around the
// pixel, each weighted by whether it is in front of the pixel and its own
// blur reaches back to it, or behind and the pixel's blur uncovers it, or
// both move together. What stands still in front of moving things keeps
// its edge; what moves in front of still things spreads over them. Where
// nothing around moves the pixel stays as drawn.
static constexpr char kGatherCS[] = R"(
Texture2D           SagaTexture1; // the scene's colour
Texture2D<float4>   SagaTexture2; // blur and view depth
Texture2D<float4>   SagaTexture3; // the fastest blur around each tile
RWTexture2D<float4> SagaStorage4; // the blurred scene

float Cone(float gap, float radius)
{
    return saturate(1.0 - gap / radius);
}

float Cylinder(float gap, float radius)
{
    return 1.0 - smoothstep(0.95 * radius, 1.05 * radius, gap);
}

// 1 where a lies in front of b, or at its depth, falling to 0 a little
// behind it.
float InFront(float a, float b)
{
    return saturate(1.0 - (a - b) / max(0.02 * b, 0.02));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_Size.xy)))
        return;
    int2 pixel = int2(id.xy);
    float4 color = SagaTexture1.Load(int3(pixel, 0));
    int2 tile = pixel / int(g_Blur.z + 0.5);
    float2 fastest = SagaTexture3.Load(int3(tile, 0)).xy;
    float reach = length(fastest);
    if (reach < 0.5)
    {
        SagaStorage4[pixel] = color;
        return;
    }
    float4 centre = SagaTexture2.Load(int3(pixel, 0));
    float centreRadius = max(length(centre.xy), 0.5);
    float total = 1.0 / centreRadius;
    float3 sum = color.rgb * total;
    // Interleaved gradient noise moves the taps by up to half a step.
    float jitter = frac(52.9829189 * frac(dot(float2(pixel), float2(0.06711056, 0.00583715)))) - 0.5;
    int samples = int(g_Blur.w + 0.5);
    int2 last = int2(g_Size.xy) - 1;
    for (int i = 0; i < samples; ++i)
    {
        float t = lerp(-1.0, 1.0, (float(i) + jitter + 1.0) / float(samples + 1));
        int2 at = clamp(pixel + int2(round(fastest * t)), int2(0, 0), last);
        if (all(at == pixel))
            continue;
        float4 tap = SagaTexture2.Load(int3(at, 0));
        float tapRadius = max(length(tap.xy), 0.5);
        float gap = length(float2(at - pixel));
        float weight = InFront(tap.z, centre.z) * Cone(gap, tapRadius) +
                       InFront(centre.z, tap.z) * Cone(gap, centreRadius) +
                       2.0 * Cylinder(gap, tapRadius) * Cylinder(gap, centreRadius);
        sum += weight * SagaTexture1.Load(int3(at, 0)).rgb;
        total += weight;
    }
    SagaStorage4[pixel] = float4(sum / total, color.a);
}
)";

// Copies the blurred scene back into its colour, pixel for pixel.
static constexpr char kCopyPS[] = R"(
struct FullscreenOutput
{
    float4 Pos : SV_POSITION;
    float2 UV  : TEXCOORD0;
};

Texture2D SagaTexture1;

float4 main(in FullscreenOutput In) : SV_Target
{
    return SagaTexture1.Load(int3(int2(In.Pos.xy), 0));
}
)";

} // namespace MotionBlurShaders
