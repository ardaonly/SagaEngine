/// @file DiligentTemporalAAShaders.inl
/// @brief The temporal anti-aliasing resolve and its sharpening, included
///        from DiligentTemporalAAPass.cpp. Bindings follow SagaGraphics
///        names: the constants as SagaConstants0, sampled texture slot N as
///        SagaTextureN with its sampler as SagaTextureN_sampler, and storage
///        slot N as SagaStorageN.

namespace TemporalAAShaders
{

static constexpr char kFullscreenInput[] = R"(
struct FullscreenOutput
{
    float4 Pos : SV_POSITION;
    float2 UV  : TEXCOORD0;
};
)";

// Colour is blended in a tone-mapped space, so one bright pixel cannot
// outweigh its neighbours, and turned back afterwards.
static constexpr char kCommonHLSL[] = R"(
float3 Compress(float3 c)
{
    return c / (1.0 + max(max(c.r, c.g), c.b));
}

float3 Expand(float3 c)
{
    c = clamp(c, 0.0, 0.999);
    return c / (1.0 - max(max(c.r, c.g), c.b));
}
)";

// Each pixel follows its motion back into the history, read with a
// Catmull-Rom filter so it stays sharp, clipped to the colours around the
// pixel this frame so what changed does not linger, and blended a tenth of
// the way towards this frame. The motion is taken from the nearest surface
// around the pixel, so edges move with what is in front; pixels no draw
// wrote move with the camera alone. History that was covered by something
// nearer last frame, or lies off screen, is dropped.
static constexpr char kResolveCS[] = R"(
cbuffer SagaConstants0
{
    float4x4 g_InvViewProj;        // this frame's clip to world, with its jitter
    float4x4 g_UnjitteredViewProj; // this frame's world to clip, without it
    float4x4 g_PrevViewProj;       // last frame's world to clip, without it
    float4   g_Size;               // xy size, zw one over it
    float4   g_Params;             // x history valid, y blend, z clip width
};

Texture2D           SagaTexture1;  // this frame's colour, alpha the coverage
Texture2D<float>    SagaTexture2;  // this frame's depth
Texture2D           SagaTexture3;  // motion: xy in UV, z drawn, w last view depth
Texture2D           SagaTexture4;  // history: colour and coverage
SamplerState        SagaTexture4_sampler;
Texture2D<float>    SagaTexture6;  // view depth of the history
RWTexture2D<float4> SagaStorage7;  // new history
RWTexture2D<float>  SagaStorage8;  // its view depth

float3 ToYCoCg(float3 c)
{
    return float3(0.25 * c.r + 0.5 * c.g + 0.25 * c.b,
                  0.5 * c.r - 0.5 * c.b,
                  -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);
}

float3 FromYCoCg(float3 c)
{
    return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

float4 CurrentAt(int2 p)
{
    p = clamp(p, int2(0, 0), int2(g_Size.xy) - 1);
    float4 c = SagaTexture1.Load(int3(p, 0));
    return float4(ToYCoCg(Compress(max(c.rgb, 0.0))), saturate(c.a));
}

// Catmull-Rom from nine bilinear taps, the corners left out.
float4 HistoryAt(float2 uv)
{
    float2 position = uv * g_Size.xy;
    float2 center = floor(position - 0.5) + 0.5;
    float2 f = position - center;
    float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    float2 w3 = f * f * (-0.5 + 0.5 * f);
    float2 w12 = w1 + w2;
    float2 tc0 = (center - 1.0) * g_Size.zw;
    float2 tc12 = (center + w2 / w12) * g_Size.zw;
    float2 tc3 = (center + 2.0) * g_Size.zw;

    float4 sum = 0.0;
    float weight = 0.0;
    float4 taps[5] = {float4(tc12.x, tc0.y, w12.x * w0.y, 0.0),
                      float4(tc0.x, tc12.y, w0.x * w12.y, 0.0),
                      float4(tc12.x, tc12.y, w12.x * w12.y, 0.0),
                      float4(tc3.x, tc12.y, w3.x * w12.y, 0.0),
                      float4(tc12.x, tc3.y, w12.x * w3.y, 0.0)};
    [unroll]
    for (int i = 0; i < 5; ++i)
    {
        sum += SagaTexture4.SampleLevel(SagaTexture4_sampler, taps[i].xy, 0.0) * taps[i].z;
        weight += taps[i].z;
    }
    return max(sum / max(weight, 1e-4), 0.0);
}

// Moves `history` towards the box's centre until it lies inside the box.
float4 ClipToBox(float4 history, float4 low, float4 high)
{
    float4 center = 0.5 * (high + low);
    float4 extent = 0.5 * (high - low) + 1e-5;
    float4 offset = history - center;
    float4 units = abs(offset / extent);
    float most = max(max(units.x, units.y), max(units.z, units.w));
    return most > 1.0 ? center + offset / most : history;
}

float4 WorldAt(float2 uv, float depth)
{
    float4 world = mul(g_InvViewProj, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0));
    return float4(world.xyz / world.w, 1.0);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= (uint2)g_Size.xy))
        return;
    int2 pixel = int2(id.xy);
    float2 uv = (float2(pixel) + 0.5) * g_Size.zw;

    // The colours around the pixel and its nearest neighbour.
    float4 mean = 0.0;
    float4 square = 0.0;
    float nearest = 2.0;
    int2 nearestPixel = pixel;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            int2 p = clamp(pixel + int2(x, y), int2(0, 0), int2(g_Size.xy) - 1);
            float4 c = CurrentAt(p);
            mean += c;
            square += c * c;
            float depth = SagaTexture2.Load(int3(p, 0));
            if (depth < nearest)
            {
                nearest = depth;
                nearestPixel = p;
            }
        }
    }
    mean /= 9.0;
    float4 deviation = sqrt(max(square / 9.0 - mean * mean, 0.0));
    float4 low = mean - g_Params.z * deviation;
    float4 high = mean + g_Params.z * deviation;
    float4 current = CurrentAt(pixel);

    // Where this pixel was last frame, and how far away it was then.
    float depth = SagaTexture2.Load(int3(pixel, 0));
    float4 world = WorldAt(uv, depth);
    float4 now = mul(g_UnjitteredViewProj, world);
    float4 before = mul(g_PrevViewProj, world);
    float4 motion = SagaTexture3.Load(int3(nearestPixel, 0));
    float4 own = SagaTexture3.Load(int3(pixel, 0));
    float2 moved = motion.xy;
    if (motion.z < 0.5)
    {
        float4 nearestWorld = WorldAt((float2(nearestPixel) + 0.5) * g_Size.zw, nearest);
        float4 a = mul(g_UnjitteredViewProj, nearestWorld);
        float4 b = mul(g_PrevViewProj, nearestWorld);
        moved = (a.xy / a.w - b.xy / b.w) * float2(0.5, -0.5);
    }
    float wasAt = own.z > 0.5 ? own.w : before.w;
    float2 historyUV = uv - moved;

    float blend = g_Params.y;
    if (g_Params.x < 0.5 || any(historyUV < 0.0) || any(historyUV > 1.0))
        blend = 1.0;
    else
    {
        // Dropped only when every texel around where the history is read
        // was nearer than this surface was: the jitter moves edges back and
        // forth by a pixel, which must not count.
        int2 base = int2(floor(historyUV * g_Size.xy));
        float farthest = 0.0;
        [unroll]
        for (int i = 0; i < 9; ++i)
        {
            int2 p = clamp(base + int2(i % 3 - 1, i / 3 - 1), int2(0, 0), int2(g_Size.xy) - 1);
            farthest = max(farthest, SagaTexture6.Load(int3(p, 0)));
        }
        if (farthest < wasAt * 0.95 - 0.02)
            blend = 1.0;
    }

    float4 result = current;
    if (blend < 1.0)
    {
        float4 sampled = HistoryAt(historyUV);
        float4 history = float4(ToYCoCg(Compress(max(sampled.rgb, 0.0))), saturate(sampled.a));
        history = ClipToBox(history, low, high);
        result = lerp(history, current, blend);
        if (any(isnan(result)) || any(isinf(result)))
            result = current;
    }
    SagaStorage7[pixel] = float4(Expand(FromYCoCg(result.xyz)), saturate(result.w));
    SagaStorage8[pixel] = now.w;
}
)";

// Contrast-adaptive sharpening: each pixel is pushed away from its four
// neighbours, less where they already differ much, so the blend's softness
// is taken back without ringing.
static constexpr char kSharpenPS[] = R"(
cbuffer SagaConstants0
{
    float4 g_Sharpen; // x most negative neighbour weight
};

Texture2D SagaTexture1;

float3 At(int2 p)
{
    int2 size;
    SagaTexture1.GetDimensions(size.x, size.y);
    p = clamp(p, int2(0, 0), size - 1);
    return Compress(max(SagaTexture1.Load(int3(p, 0)).rgb, 0.0));
}

float4 main(in FullscreenOutput In) : SV_Target
{
    int2 p = int2(In.Pos.xy);
    float3 c = At(p);
    float3 n = At(p + int2(0, -1));
    float3 s = At(p + int2(0, 1));
    float3 e = At(p + int2(1, 0));
    float3 w = At(p + int2(-1, 0));
    float3 low = min(c, min(min(n, s), min(e, w)));
    float3 high = max(c, max(max(n, s), max(e, w)));
    float3 amount = sqrt(saturate(min(low, 1.0 - high) / max(high, 1e-4)));
    float3 weight = amount * g_Sharpen.x;
    float3 sharpened = (c + weight * (n + s + e + w)) / (1.0 + 4.0 * weight);
    return float4(Expand(sharpened), SagaTexture1.Load(int3(p, 0)).a);
}
)";

} // namespace TemporalAAShaders
