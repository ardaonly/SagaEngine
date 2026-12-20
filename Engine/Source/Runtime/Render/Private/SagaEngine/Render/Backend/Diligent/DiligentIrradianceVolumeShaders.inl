/// @file DiligentIrradianceVolumeShaders.inl
/// @brief The irradiance volume's compute shader, included from
///        DiligentIrradianceVolume.cpp. Bindings follow SagaGraphics names:
///        the constants as SagaConstants0, the faces as SagaTexture1 and the
///        three volume textures as SagaStorage2 to SagaStorage4.

namespace IrradianceVolumeShaders
{

// One group per probe. Each probe's six faces turn into the mean light
// around it and how it leans towards each axis: first-order spherical
// harmonics of the light, already convolved with the cosine and divided by
// pi, so that a surface facing n takes mean + dot(lean, n), the same
// convention as the sky's irradiance cube.
static constexpr char kProjectCS[] = R"(
cbuffer SagaConstants0
{
    uint4 g_Batch; // x first probe, y probes, z face size
    uint4 g_Cells; // probes along each side
};

Texture2DArray<float4> SagaTexture1;  // six layers a probe
RWTexture3D<float4>    SagaStorage2;  // red
RWTexture3D<float4>    SagaStorage3;  // green
RWTexture3D<float4>    SagaStorage4;  // blue

// Matches CubeDirection of the environment shaders, without normalising.
float3 FaceDirection(uint face, float2 p)
{
    if (face == 0u)
        return float3(1.0, -p.y, -p.x);
    if (face == 1u)
        return float3(-1.0, -p.y, p.x);
    if (face == 2u)
        return float3(p.x, 1.0, p.y);
    if (face == 3u)
        return float3(p.x, -1.0, -p.y);
    if (face == 4u)
        return float3(p.x, -p.y, 1.0);
    return float3(-p.x, -p.y, -1.0);
}

groupshared float4 s_Sum[64];
groupshared float3 s_LeanX[64];
groupshared float3 s_LeanY[64];
groupshared float3 s_LeanZ[64];

[numthreads(64, 1, 1)]
void main(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    const uint probe = group.x;
    const uint size = g_Batch.z;
    const uint perFace = size * size;
    float3 sum = 0.0;
    float weight = 0.0;
    float3 leanX = 0.0;
    float3 leanY = 0.0;
    float3 leanZ = 0.0;
    for (uint texel = thread; texel < perFace * 6u; texel += 64u)
    {
        const uint face = texel / perFace;
        const uint inFace = texel - face * perFace;
        const uint y = inFace / size;
        const uint x = inFace - y * size;
        const float2 p = (float2(x, y) + 0.5) / float(size) * 2.0 - 1.0;
        const float3 ray = FaceDirection(face, p);
        const float rayLength = length(ray);
        // The texel's solid angle, up to a constant that cancels out.
        const float w = 1.0 / (rayLength * rayLength * rayLength);
        const float3 dir = ray / rayLength;
        const float3 light = SagaTexture1.Load(int4(x, y, probe * 6u + face, 0)).rgb * w;
        sum += light;
        weight += w;
        leanX += light * dir.x;
        leanY += light * dir.y;
        leanZ += light * dir.z;
    }
    s_Sum[thread] = float4(sum, weight);
    s_LeanX[thread] = leanX;
    s_LeanY[thread] = leanY;
    s_LeanZ[thread] = leanZ;
    GroupMemoryBarrierWithGroupSync();
    for (uint stride = 32u; stride > 0u; stride >>= 1u)
    {
        if (thread < stride)
        {
            s_Sum[thread] += s_Sum[thread + stride];
            s_LeanX[thread] += s_LeanX[thread + stride];
            s_LeanY[thread] += s_LeanY[thread + stride];
            s_LeanZ[thread] += s_LeanZ[thread + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (thread != 0u || probe >= g_Batch.y)
        return;

    // Over the whole sphere: the mean light, and twice the mean of the light
    // along each axis (the cosine's first-order share, divided by pi).
    const float total = max(s_Sum[0].w, 0.000001);
    const float3 mean = s_Sum[0].xyz / total;
    const float3 x = s_LeanX[0] * (2.0 / total);
    const float3 y = s_LeanY[0] * (2.0 / total);
    const float3 z = s_LeanZ[0] * (2.0 / total);

    const uint index = g_Batch.x + probe;
    const uint3 cell = uint3(index % g_Cells.x,
                             (index / g_Cells.x) % g_Cells.y,
                             index / (g_Cells.x * g_Cells.y));
    SagaStorage2[cell] = float4(mean.r, x.r, y.r, z.r);
    SagaStorage3[cell] = float4(mean.g, x.g, y.g, z.g);
    SagaStorage4[cell] = float4(mean.b, x.b, y.b, z.b);
}
)";

} // namespace IrradianceVolumeShaders
