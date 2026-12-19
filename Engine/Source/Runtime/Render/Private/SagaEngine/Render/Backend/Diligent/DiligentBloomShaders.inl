/// @file DiligentBloomShaders.inl
/// @brief Pixel shaders of the bloom passes, included from
///        DiligentBloomPass.cpp. They follow Jimenez, "Next Generation Post
///        Processing in Call of Duty: Advanced Warfare" (SIGGRAPH 2014): a
///        13-tap filter on the way down, a 3x3 tent on the way up.
///
/// Bindings follow SagaGraphics names: texture slot N as SagaTextureN with
/// its sampler SagaTextureN_sampler, the constants as SagaConstants4.

namespace BloomShaders
{

static constexpr char kCommon[] = R"(
cbuffer SagaConstants4
{
    float4 g_Bloom; // xy texel size of SagaTexture0, z 1 on the first halving
};

Texture2D    SagaTexture0;
SamplerState SagaTexture0_sampler;

struct FullscreenOutput
{
    float4 Pos : SV_POSITION;
    float2 UV  : TEXCOORD0;
};

float3 Tap(float2 uv, float2 offset)
{
    return max(SagaTexture0.SampleLevel(SagaTexture0_sampler, uv + offset * g_Bloom.xy, 0).rgb, 0.0);
}
)";

// Halves the source. Each of the five 2x2 groups is a box of four bilinear
// taps; the groups are weighted 0.5 for the middle one and 0.125 for the
// corners. On the first halving each group is also weighted down by its
// brightness (Karis' average), so one very bright pixel cannot flicker as
// a large blot.
static constexpr char kDownsamplePS[] = R"(
float Luma(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

float4 main(in FullscreenOutput In) : SV_Target
{
    float2 uv = In.UV;
    float3 a = Tap(uv, float2(-2.0, -2.0));
    float3 b = Tap(uv, float2( 0.0, -2.0));
    float3 c = Tap(uv, float2( 2.0, -2.0));
    float3 d = Tap(uv, float2(-2.0,  0.0));
    float3 e = Tap(uv, float2( 0.0,  0.0));
    float3 f = Tap(uv, float2( 2.0,  0.0));
    float3 g = Tap(uv, float2(-2.0,  2.0));
    float3 h = Tap(uv, float2( 0.0,  2.0));
    float3 i = Tap(uv, float2( 2.0,  2.0));
    float3 j = Tap(uv, float2(-1.0, -1.0));
    float3 k = Tap(uv, float2( 1.0, -1.0));
    float3 l = Tap(uv, float2(-1.0,  1.0));
    float3 m = Tap(uv, float2( 1.0,  1.0));

    float3 groups[5] = {
        (j + k + l + m) * 0.25,
        (a + b + d + e) * 0.25,
        (b + c + e + f) * 0.25,
        (d + e + g + h) * 0.25,
        (e + f + h + i) * 0.25,
    };
    const float weights[5] = {0.5, 0.125, 0.125, 0.125, 0.125};

    float3 sum = 0.0;
    float  total = 0.0;
    [unroll]
    for (int n = 0; n < 5; ++n)
    {
        float w = weights[n];
        if (g_Bloom.z > 0.5)
            w /= 1.0 + Luma(groups[n]);
        sum += groups[n] * w;
        total += w;
    }
    return float4(sum / total, 1.0);
}
)";

// Doubles the smaller level with a 3x3 tent and adds the level of this
// size, so each level carries the sum of itself and everything below it.
static constexpr char kUpsamplePS[] = R"(
Texture2D    SagaTexture2;
SamplerState SagaTexture2_sampler;

float4 main(in FullscreenOutput In) : SV_Target
{
    float2 uv = In.UV;
    float3 tent = Tap(uv, float2(-1.0, -1.0)) + Tap(uv, float2(1.0, -1.0)) +
                  Tap(uv, float2(-1.0,  1.0)) + Tap(uv, float2(1.0,  1.0));
    tent += (Tap(uv, float2(0.0, -1.0)) + Tap(uv, float2(-1.0, 0.0)) +
             Tap(uv, float2(1.0,  0.0)) + Tap(uv, float2(0.0,  1.0))) * 2.0;
    tent += Tap(uv, float2(0.0, 0.0)) * 4.0;
    float3 level = SagaTexture2.SampleLevel(SagaTexture2_sampler, uv, 0).rgb;
    return float4(level + tent / 16.0, 1.0);
}
)";

} // namespace BloomShaders
