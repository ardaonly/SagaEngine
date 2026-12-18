// SPDX-License-Identifier: MPL-2.0
/// @file DiligentEnvironmentShaders.inl
/// @brief HLSL of the environment map passes, included from
///        DiligentEnvironmentMap.cpp. Each is built as the sky functions of
///        DiligentShaders.inl + kEnvironmentCommon + one body.
///
/// The passes run on the graphics adapter: the source cube is texture slot 0
/// with its sampler in slot 1, the constants are slot 2. Each draws the
/// fullscreen triangle into one face of one mip of a cube target.

namespace SagaEngine::Render::Backend::EnvironmentShaders
{

static constexpr char kEnvironmentCommon[] = R"(
#define SAGA_PI 3.14159265

cbuffer SagaConstants2
{
    float4 g_Zenith;   // rgb
    float4 g_Horizon;  // rgb
    float4 g_Ground;   // rgb
    float4 g_ToSun;    // xyz towards the sun, w 1 when there is one
    float4 g_Sun;      // rgb colour times intensity
    float4 g_Fog;      // rgb, w strength of the horizon fog
    float4 g_Pass;     // x face, y roughness, z source size, w source mips
};

struct FullscreenOutput
{
    float4 Pos : SV_POSITION;
    float2 UV  : TEXCOORD0;
};

// World direction through texel `uv` of cube face `face`, in the face order
// and orientation the cube is sampled with: +X, -X, +Y, -Y, +Z, -Z, with
// uv (0, 0) at the top left of each face.
float3 CubeDirection(float face, float2 uv)
{
    float2 p = uv * 2.0 - 1.0;
    int f = int(face + 0.5);
    float3 dir;
    if (f == 0)
        dir = float3(1.0, -p.y, -p.x);
    else if (f == 1)
        dir = float3(-1.0, -p.y, p.x);
    else if (f == 2)
        dir = float3(p.x, 1.0, p.y);
    else if (f == 3)
        dir = float3(p.x, -1.0, -p.y);
    else if (f == 4)
        dir = float3(p.x, -p.y, 1.0);
    else
        dir = float3(-p.x, -p.y, -1.0);
    return normalize(dir);
}

// Low-discrepancy point `i` of `count` (Hammersley).
float2 Hammersley(uint i, uint count)
{
    uint bits = i;
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float2(float(i) / float(count), float(bits) * 2.3283064365386963e-10);
}

// Turns a direction around +Z into one around `N`.
float3 AroundNormal(float3 local, float3 N)
{
    float3 up = abs(N.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 tangent = normalize(cross(up, N));
    float3 bitangent = cross(N, tangent);
    return tangent * local.x + bitangent * local.y + N * local.z;
}

// Mip of the source cube whose texels cover about the solid angle one
// sample stands for, so few samples still see the whole lobe smoothly
// (filtered importance sampling, GPU Gems 3 ch. 20).
float SourceMipFor(float pdf, uint sampleCount)
{
    float size = g_Pass.z;
    float texelAngle = 4.0 * SAGA_PI / (6.0 * size * size);
    float sampleAngle = 1.0 / (float(sampleCount) * pdf + 0.0001);
    return clamp(0.5 * log2(sampleAngle / texelAngle) + 1.0, 0.0, g_Pass.w - 1.0);
}

TextureCube  SagaTexture0;
SamplerState SagaTexture0_sampler;
)";

/// The sky as the sky pass draws it, without the sun disk: a disk a few
/// texels wide would only turn into bright speckles once filtered. Direct
/// sunlight already gives surfaces their sharp highlight.
static constexpr char kSkyFacePS[] = R"(
float4 main(in FullscreenOutput In) : SV_Target
{
    float3 dir = CubeDirection(g_Pass.x, In.UV);
    float3 color = SkyGradientOf(dir, g_Zenith.rgb, g_Horizon.rgb, g_Ground.rgb);
    if (g_ToSun.w > 0.5)
        color += SunGlow(dir, g_ToSun.xyz, g_Sun.rgb);
    color = lerp(color, g_Fog.rgb, HorizonFogAmount(dir, g_Fog.w));
    return float4(color, 1.0);
}
)";

/// GGX prefiltered light for one roughness (Karis 2013, "Real Shading in
/// Unreal Engine 4"), with the view taken along the normal.
static constexpr char kPrefilterPS[] = R"(
#define SAGA_PREFILTER_SAMPLES 32u

float4 main(in FullscreenOutput In) : SV_Target
{
    float3 N = CubeDirection(g_Pass.x, In.UV);
    float roughness = g_Pass.y;
    if (roughness <= 0.0)
        return float4(SagaTexture0.SampleLevel(SagaTexture0_sampler, N, 0.0).rgb, 1.0);

    float a = roughness * roughness;
    float a2 = a * a;
    float3 sum = float3(0.0, 0.0, 0.0);
    float weight = 0.0;
    for (uint i = 0u; i < SAGA_PREFILTER_SAMPLES; ++i)
    {
        float2 xi = Hammersley(i, SAGA_PREFILTER_SAMPLES);
        float phi = 2.0 * SAGA_PI * xi.x;
        float cosTheta = sqrt((1.0 - xi.y) / (1.0 + (a2 - 1.0) * xi.y));
        float sinTheta = sqrt(1.0 - cosTheta * cosTheta);
        float3 H = AroundNormal(float3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta), N);
        float3 L = 2.0 * dot(N, H) * H - N;
        float NdotL = dot(N, L);
        if (NdotL > 0.0)
        {
            // With V = N the GGX lobe's pdf over L is D(H) / 4.
            float NdotH = saturate(dot(N, H));
            float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
            float D = a2 / (SAGA_PI * d * d);
            float mip = SourceMipFor(D * 0.25, SAGA_PREFILTER_SAMPLES);
            sum += SagaTexture0.SampleLevel(SagaTexture0_sampler, L, mip).rgb * NdotL;
            weight += NdotL;
        }
    }
    return float4(sum / max(weight, 0.0001), 1.0);
}
)";

/// Cosine-weighted average of the light over the hemisphere around each
/// direction: diffuse irradiance divided by pi, so a white surface shows it
/// as is. The source mips are already blurred, so a small even grid is
/// enough.
static constexpr char kIrradiancePS[] = R"(
#define SAGA_IRRADIANCE_RINGS 8
#define SAGA_IRRADIANCE_STEPS 16

float4 main(in FullscreenOutput In) : SV_Target
{
    float3 N = CubeDirection(g_Pass.x, In.UV);
    // Each ring covers 1/8 of a quarter turn of elevation; read the mip
    // whose texels are about that wide.
    float mip = clamp(log2(g_Pass.z / 8.0), 0.0, g_Pass.w - 1.0);
    float3 sum = float3(0.0, 0.0, 0.0);
    float weight = 0.0;
    for (int ring = 0; ring < SAGA_IRRADIANCE_RINGS; ++ring)
    {
        float theta = (float(ring) + 0.5) * (0.5 * SAGA_PI / float(SAGA_IRRADIANCE_RINGS));
        float cosTheta = cos(theta);
        float sinTheta = sin(theta);
        for (int step = 0; step < SAGA_IRRADIANCE_STEPS; ++step)
        {
            float phi = (float(step) + 0.5) * (2.0 * SAGA_PI / float(SAGA_IRRADIANCE_STEPS));
            float3 L = AroundNormal(float3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta), N);
            float w = cosTheta * sinTheta;
            sum += SagaTexture0.SampleLevel(SagaTexture0_sampler, L, mip).rgb * w;
            weight += w;
        }
    }
    return float4(sum / weight, 1.0);
}
)";

} // namespace SagaEngine::Render::Backend::EnvironmentShaders
