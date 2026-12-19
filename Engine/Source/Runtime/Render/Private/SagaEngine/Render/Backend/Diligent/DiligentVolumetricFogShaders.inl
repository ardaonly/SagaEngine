/// @file DiligentVolumetricFogShaders.inl
/// @brief The volumetric fog compute shaders, included from
///        DiligentVolumetricFogPass.cpp. Both follow the scene shaders'
///        common source, so they read the frame constants as
///        SagaConstants0; the grid's own constants are SagaConstants2.
///        Sampled texture slot N is SagaTextureN with its sampler, where it
///        has one, as SagaTextureN_sampler, and storage slot N is
///        SagaStorageN.

namespace VolumetricFogShaders
{

// What the two passes share: the grid's constants and where a cell lies.
// Cells cover the view from the camera out to g_Grid.w metres of view
// depth, closer together near the camera: slice boundary w (0 to 1) sits
// at g_Grid.w * w * w.
static constexpr char kGridHLSL[] = R"(
cbuffer SagaConstants2
{
    float4 g_Grid;  // xyz cells, w range in metres of view depth
    float4 g_Light; // x anisotropy, y share of the fog's light from the sun
};

// Unit direction from the camera through the cell column at `uv`.
float3 ColumnDirection(float2 uv)
{
    float4 onPlane = mul(g_InvViewProj, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.5, 1.0));
    return normalize(onPlane.xyz / onPlane.w - g_CameraPosition.xyz);
}

float SliceDepth(float w)
{
    return g_Grid.w * w * w;
}
)";

// Each cell's extinction, and the light it sends towards the camera per
// metre: the fog's colour, part from the sky and part from the sun, which
// the shadow map blocks and the phase function (Henyey-Greenstein) aims.
// The phase is scaled so that it is 1 everywhere when the fog scatters
// alike every way.
static constexpr char kInjectCS[] = R"(
#define g_ShadowMap         SagaTexture3
#define g_ShadowMap_sampler SagaTexture3_sampler

Texture2DArray         g_ShadowMap;
SamplerComparisonState g_ShadowMap_sampler;
RWTexture3D<float4>    SagaStorage5;

float SunVisibility(float3 worldPos)
{
    int count = int(g_CameraForward.w + 0.5);
    if (count < 1)
        return 1.0;
    float viewDepth = dot(worldPos - g_CameraPosition.xyz, g_CameraForward.xyz);
    int cascade = 0;
    while (cascade < count - 1 && viewDepth > g_CascadeSplits[cascade])
        ++cascade;
    float4 lightClip = mul(g_CascadeViewProj[cascade], float4(worldPos, 1.0));
    float3 ndc = lightClip.xyz / lightClip.w;
    float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    if (any(uv < 0.0) || any(uv > 1.0) || ndc.z < 0.0 || ndc.z > 1.0)
        return 1.0;
    return g_ShadowMap.SampleCmpLevelZero(g_ShadowMap_sampler,
                                          float3(uv, float(cascade)),
                                          ndc.z - g_CascadeDepthBias[cascade]);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id >= (uint3)g_Grid.xyz))
        return;
    const float2 uv = (float2(id.xy) + 0.5) / g_Grid.xy;
    const float3 dir = ColumnDirection(uv);
    const float depth = SliceDepth((float(id.z) + 0.5) / g_Grid.z);
    const float3 worldPos =
        g_CameraPosition.xyz + dir * (depth / max(dot(dir, g_CameraForward.xyz), 0.001));

    float density = 0.0;
    if (g_FogColor.w > 0.5 && distance(worldPos, g_CameraPosition.xyz) >= g_FogParams.w)
        density = g_FogParams.x * exp(-max(g_FogParams.y, 0.0) * (worldPos.y - g_FogParams.z));

    float sun = 0.0;
    if (g_LightDirection.w > 0.5 && g_Light.y > 0.0)
    {
        const float g = g_Light.x;
        const float cosAngle = dot(dir, -normalize(g_LightDirection.xyz));
        const float phase = (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * cosAngle, 0.0001), 1.5);
        // Held back towards its peak, so looking at the sun glows without
        // washing the view out; a phase of 1 stays 1.
        sun = g_Light.y * (4.0 * phase / (phase + 3.0)) * SunVisibility(worldPos);
    }
    const float3 light = g_FogColor.rgb * ((1.0 - g_Light.y) + sun);
    SagaStorage5[id] = float4(light * density, density);
}
)";

// Walks each column of cells from the camera and keeps, for each slice,
// the light gathered and the share of the background still seen at its far
// boundary. Light within a cell is integrated over its length, so thin and
// thick cells add up the same (Hillaire, "Physically Based and Unified
// Volumetric Rendering in Frostbite", 2015).
static constexpr char kIntegrateCS[] = R"(
Texture3D<float4>   SagaTexture6;
RWTexture3D<float4> SagaStorage5;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= (uint2)g_Grid.xy))
        return;
    const float2 uv = (float2(id.xy) + 0.5) / g_Grid.xy;
    const float3 dir = ColumnDirection(uv);
    const float stretch = 1.0 / max(dot(dir, g_CameraForward.xyz), 0.001);
    const uint slices = (uint)g_Grid.z;

    float3 gathered = 0.0;
    float transmittance = 1.0;
    for (uint z = 0; z < slices; ++z)
    {
        const float span = (SliceDepth(float(z + 1u) / g_Grid.z) -
                            SliceDepth(float(z) / g_Grid.z)) * stretch;
        const float4 cell = SagaTexture6.Load(int4(id.xy, z, 0));
        if (cell.a > 0.000001)
        {
            const float through = exp(-cell.a * span);
            gathered += transmittance * (cell.rgb / cell.a) * (1.0 - through);
            transmittance *= through;
        }
        SagaStorage5[uint3(id.xy, z)] = float4(gathered, transmittance);
    }
}
)";

} // namespace VolumetricFogShaders
