/// @file DiligentDepthOfFieldShaders.inl
/// @brief Depth of field, included from DiligentDepthOfFieldPass.cpp.
///        Bindings follow SagaGraphics names: the constants as
///        SagaConstants0, texture slot N as SagaTextureN and storage slot N
///        as SagaStorageN.

namespace DepthOfFieldShaders
{

// Each blur pixel takes the scene's colour and its circle of confusion: the
// radius, in pixels of the scene, of the disc a point at that depth blurs
// into, negative in front of the focus and positive behind it. At half size
// the four pixels' colours are averaged and the nearest depth is kept, so
// what is in front keeps its edge.
static constexpr char kPrepareCS[] = R"(
cbuffer SagaConstants0
{
    float4x4 g_InvProj; // clip to view
    float4   g_Lens;    // x radius scale, y focus distance, z widest radius, w scene pixels a blur pixel
    float4   g_Size;    // xy blur size, zw scene size
    float4   g_Gather;  // x samples
};

Texture2D<float4>   SagaTexture1; // the scene's colour
Texture2D<float>    SagaTexture2; // its depth
RWTexture2D<float4> SagaStorage3; // colour and radius

float ViewDistance(int2 pixel)
{
    float depth = SagaTexture2.Load(int3(pixel, 0));
    float2 ndc = (float2(pixel) + 0.5) / g_Size.zw * float2(2.0, -2.0) + float2(-1.0, 1.0);
    float4 view = mul(g_InvProj, float4(ndc, depth, 1.0));
    return max(-view.z / view.w, 0.0001);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_Size.xy)))
        return;
    int scale = int(g_Lens.w + 0.5);
    int2 first = int2(id.xy) * scale;
    int2 last = int2(g_Size.zw) - 1;
    float3 color = 0.0;
    float distance = 1.0e30;
    for (int y = 0; y < scale; ++y)
    {
        for (int x = 0; x < scale; ++x)
        {
            int2 p = min(first + int2(x, y), last);
            color += SagaTexture1.Load(int3(p, 0)).rgb;
            distance = min(distance, ViewDistance(p));
        }
    }
    color /= float(scale * scale);
    float radius = g_Lens.x * (distance - g_Lens.y) / distance;
    SagaStorage3[id.xy] = float4(max(color, 0.0), clamp(radius, -g_Lens.z, g_Lens.z));
}
)";

// Gathers each pixel's blur from taps on a golden-angle spiral that reach
// the widest radius (after Gustafsson's single-pass bokeh). A tap counts
// where its own disc reaches back to the pixel. A tap behind the pixel
// may spread no wider than twice the pixel's own disc, so a blurred
// background does not run over a sharp object in front of it; a blurred
// object in front spreads freely. Alpha keeps how wide the blur that lands
// on the pixel is, which the composite uses to blend it in.
static constexpr char kGatherCS[] = R"(
cbuffer SagaConstants0
{
    float4x4 g_InvProj;
    float4   g_Lens;
    float4   g_Size;
    float4   g_Gather;
};

Texture2D<float4>   SagaTexture1; // colour and radius
RWTexture2D<float4> SagaStorage2; // blurred colour and the blur's radius

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(g_Size.xy)))
        return;
    int2 last = int2(g_Size.xy) - 1;
    float pixel = g_Lens.w; // scene pixels a blur pixel spans
    float4 center = SagaTexture1.Load(int3(id.xy, 0));
    float centerSize = abs(center.a) / pixel;
    float3 color = center.rgb;
    float total = 1.0;
    float cover = abs(center.a);
    float reach = g_Lens.z / pixel;
    int samples = int(g_Gather.x + 0.5);
    for (int i = 0; i < samples; ++i)
    {
        float r = reach * sqrt((float(i) + 0.5) / float(samples));
        float angle = float(i) * 2.39996323;
        int2 at = clamp(int2(id.xy) + int2(round(float2(cos(angle), sin(angle)) * r)),
                        int2(0, 0), last);
        float4 tap = SagaTexture1.Load(int3(at, 0));
        float size = abs(tap.a) / pixel;
        if (tap.a > center.a)
            size = min(size, centerSize * 2.0);
        float m = saturate(size - r + 0.5);
        color += lerp(color / total, tap.rgb, m);
        total += 1.0;
        if (tap.a < center.a)
            cover = max(cover, m * abs(tap.a));
    }
    SagaStorage2[id.xy] = float4(color / total, cover);
}
)";

// Blends the blur over the sharp scene where the blur is wider than about
// a pixel; elsewhere the scene stays as drawn, at its full size.
static constexpr char kCompositePS[] = R"(
struct FullscreenOutput
{
    float4 Pos : SV_POSITION;
    float2 UV  : TEXCOORD0;
};

Texture2D    SagaTexture1;
SamplerState SagaTexture1_sampler;

float4 main(in FullscreenOutput In) : SV_Target
{
    float4 blur = SagaTexture1.SampleLevel(SagaTexture1_sampler, In.UV, 0.0);
    return float4(blur.rgb, saturate(blur.a - 0.5));
}
)";

} // namespace DepthOfFieldShaders
