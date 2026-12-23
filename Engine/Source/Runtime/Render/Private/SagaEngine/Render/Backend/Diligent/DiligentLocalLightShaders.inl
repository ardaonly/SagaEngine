/// @file DiligentLocalLightShaders.inl
/// @brief The local light pass, included from DiligentLocalLightPass.cpp.
///        Bindings follow SagaGraphics names: the constants as
///        SagaConstants0 and storage slot N as SagaStorageN.

namespace LocalLightShaders
{

// One thread per cluster: the view is cut into tiles across the screen
// and slices along the view depth, thinner near the camera, and each
// cluster keeps a bit for every light whose sphere reaches its box. The
// first threads also copy the lights into the texture the draws read.
static constexpr char kClusterCS[] = R"(
cbuffer SagaConstants0
{
    float4x4 g_View;    // world to view
    float4x4 g_InvProj; // clip to view
    float4   g_Grid;    // x tiles across, y tiles down, z slices, w lights
    float4   g_Depth;   // x near plane, y far end of the slices (the last one reaches on), z shadow layers, w decals
    float4   g_Lights[SAGA_LIGHT_TEXELS];
};

// Each light's shadow (first layer or -1, sides, texel size per metre away,
// one over the map's size), and each layer's light view-projection as four
// columns.
cbuffer SagaConstants3
{
    float4 g_Shadows[SAGA_MAX_LIGHTS];
    float4 g_ShadowMatrices[SAGA_MAX_SHADOW_LAYERS * 4];
};

// Each decal's world to box rows and bounding sphere, then its colour and
// its look (picture layer, roughness, metalness, angle fade).
cbuffer SagaConstants4
{
    float4 g_DecalBoxes[SAGA_MAX_DECALS * 4];
};
cbuffer SagaConstants5
{
    float4 g_DecalLooks[SAGA_MAX_DECALS * 2];
};

// Three texels a light, then a texel for each light's shadow, then four
// for each layer of the local shadow map, then five for each decal.
RWTexture2D<float4> SagaStorage1;
// Eight words a cluster, one after another in depth: four for the lights,
// then four for the decals.
RWTexture3D<uint>   SagaStorage2;

float SliceStart(uint slice)
{
    return g_Depth.x * pow(g_Depth.y / g_Depth.x, float(slice) / g_Grid.z);
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint index = id.x;
    const uint lights = (uint)g_Grid.w;
    if (index < lights * 3u)
        SagaStorage1[uint2(index, 0)] = g_Lights[index];
    if (index < lights)
        SagaStorage1[uint2(SAGA_SHADOW_TEXEL + index, 0)] = g_Shadows[index];
    if (index < (uint)g_Depth.z * 4u)
        SagaStorage1[uint2(SAGA_MATRIX_TEXEL + index, 0)] = g_ShadowMatrices[index];
    const uint decals = (uint)g_Depth.w;
    if (index < decals * 5u)
    {
        const uint decal = index / 5u;
        const uint part = index % 5u;
        SagaStorage1[uint2(SAGA_DECAL_TEXEL + index, 0)] =
            part < 3u ? g_DecalBoxes[decal * 4u + part] : g_DecalLooks[decal * 2u + part - 3u];
    }

    const uint across = (uint)g_Grid.x;
    const uint down = (uint)g_Grid.y;
    const uint slices = (uint)g_Grid.z;
    if (index >= across * down * slices)
        return;
    const uint x = index % across;
    const uint y = (index / across) % down;
    const uint slice = index / (across * down);
    const float nearEnd = SliceStart(slice);
    const float farEnd = slice + 1u == slices ? 1.0e6 : SliceStart(slice + 1u);

    // The cluster's box in view space, from its four corner rays.
    float3 low = 1.0e30;
    float3 high = -1.0e30;
    [unroll]
    for (uint corner = 0; corner < 4u; ++corner)
    {
        const float2 at = float2(float(x + (corner & 1u)) / g_Grid.x,
                                 float(y + (corner >> 1u)) / g_Grid.y);
        const float4 onPlane = mul(g_InvProj, float4(at.x * 2.0 - 1.0, 1.0 - at.y * 2.0, 0.5, 1.0));
        float3 ray = onPlane.xyz / onPlane.w;
        ray /= -ray.z;
        low = min(low, min(ray * nearEnd, ray * farEnd));
        high = max(high, max(ray * nearEnd, ray * farEnd));
    }

    uint words[4] = {0u, 0u, 0u, 0u};
    for (uint light = 0; light < lights; ++light)
    {
        const float4 positionRange = g_Lights[light * 3u];
        const float3 center = mul(g_View, float4(positionRange.xyz, 1.0)).xyz;
        const float3 outside = center - clamp(center, low, high);
        if (dot(outside, outside) <= positionRange.w * positionRange.w)
            words[light >> 5u] |= 1u << (light & 31u);
    }
    uint decalWords[4] = {0u, 0u, 0u, 0u};
    for (uint decal = 0; decal < decals; ++decal)
    {
        const float4 sphere = g_DecalBoxes[decal * 4u + 3u];
        const float3 center = mul(g_View, float4(sphere.xyz, 1.0)).xyz;
        const float3 outside = center - clamp(center, low, high);
        if (dot(outside, outside) <= sphere.w * sphere.w)
            decalWords[decal >> 5u] |= 1u << (decal & 31u);
    }
    [unroll]
    for (uint word = 0; word < 4u; ++word)
    {
        SagaStorage2[uint3(x, y, slice * 8u + word)] = words[word];
        SagaStorage2[uint3(x, y, slice * 8u + 4u + word)] = decalWords[word];
    }
}
)";

} // namespace LocalLightShaders
