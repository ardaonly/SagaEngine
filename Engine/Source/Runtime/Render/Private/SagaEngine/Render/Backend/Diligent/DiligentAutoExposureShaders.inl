/// @file DiligentAutoExposureShaders.inl
/// @brief Compute shaders of auto exposure, included from
///        DiligentAutoExposurePass.cpp. The first counts the scene's pixels
///        into 256 bins of log luminance, one row per 64 x 64 tile; the
///        second adds the rows up, averages the band of the histogram that
///        is kept and eases the stored brightness towards it.
///
/// Bindings follow SagaGraphics names: the constants as SagaConstants0,
/// sampled texture slot N as SagaTextureN and storage slot N as
/// SagaStorageN.

namespace AutoExposureShaders
{

static constexpr char kCommon[] = R"(
#define SAGA_BINS 256
#define SAGA_TILE 64
#define SAGA_GROUP 16

cbuffer SagaConstants0
{
    float4 g_Range; // x min log2 luminance, y max, z 1 / (max - min), w tile rows
    float4 g_Adapt; // x share left out at the dark end, y share kept up to,
                    // z log2 it may fall this frame, w log2 it may rise; z < 0 snaps
    float4 g_Size;  // xy scene size in pixels, z tiles across
};
)";

// Bin 0 holds black; bins 1 to 255 split the range evenly in log2.
static constexpr char kHistogramCS[] = R"(
Texture2D         SagaTexture1;
RWTexture2D<uint> SagaStorage2;

groupshared uint s_Bins[SAGA_BINS];

uint Bin(float luminance)
{
    if (luminance < 1e-6)
        return 0;
    float t = saturate((log2(luminance) - g_Range.x) * g_Range.z);
    return (uint)(t * (SAGA_BINS - 2)) + 1;
}

[numthreads(SAGA_GROUP, SAGA_GROUP, 1)]
void main(uint3 groupId : SV_GroupID, uint2 threadId : SV_GroupThreadID, uint index : SV_GroupIndex)
{
    s_Bins[index] = 0;
    GroupMemoryBarrierWithGroupSync();

    const uint2 size = (uint2)g_Size.xy;
    const uint steps = SAGA_TILE / SAGA_GROUP;
    for (uint y = 0; y < steps; ++y)
    {
        for (uint x = 0; x < steps; ++x)
        {
            const uint2 pixel = groupId.xy * SAGA_TILE + threadId + uint2(x, y) * SAGA_GROUP;
            if (all(pixel < size))
            {
                const float3 color = max(SagaTexture1.Load(int3(pixel, 0)).rgb, 0.0);
                const float luminance = dot(color, float3(0.2126, 0.7152, 0.0722));
                InterlockedAdd(s_Bins[Bin(luminance)], 1u);
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();

    const uint row = groupId.y * (uint)g_Size.z + groupId.x;
    SagaStorage2[uint2(index, row)] = s_Bins[index];
}
)";

// One group: each thread adds up its bin over the tiles, then one thread
// averages the kept band and stores the adapted log2 luminance.
static constexpr char kAdaptCS[] = R"(
RWTexture2D<uint>  SagaStorage2;
RWTexture2D<float> SagaStorage3;

groupshared float s_Counts[SAGA_BINS];

float BinLog2(uint bin)
{
    if (bin == 0)
        return g_Range.x;
    return g_Range.x + ((float)bin - 0.5) / (SAGA_BINS - 2) * (g_Range.y - g_Range.x);
}

[numthreads(SAGA_BINS, 1, 1)]
void main(uint index : SV_GroupIndex)
{
    const uint rows = (uint)g_Range.w;
    uint sum = 0;
    for (uint row = 0; row < rows; ++row)
        sum += SagaStorage2[uint2(index, row)];
    s_Counts[index] = (float)sum;
    GroupMemoryBarrierWithGroupSync();
    if (index != 0)
        return;

    float total = 0.0;
    for (uint bin = 0; bin < SAGA_BINS; ++bin)
        total += s_Counts[bin];
    const float low = total * g_Adapt.x;
    const float high = total * g_Adapt.y;

    float below = 0.0;
    float weighted = 0.0;
    float kept = 0.0;
    for (uint b = 0; b < SAGA_BINS; ++b)
    {
        const float count = s_Counts[b];
        const float inBand = clamp(below + count, low, high) - clamp(below, low, high);
        weighted += inBand * BinLog2(b);
        kept += inBand;
        below += count;
    }
    const float target = clamp(kept > 0.0 ? weighted / kept : g_Range.x, g_Range.x, g_Range.y);

    float adapted = target;
    if (g_Adapt.z >= 0.0)
    {
        const float previous = SagaStorage3[uint2(0, 0)];
        adapted = previous + clamp(target - previous, -g_Adapt.z, g_Adapt.w);
    }
    SagaStorage3[uint2(0, 0)] = adapted;
}
)";

} // namespace AutoExposureShaders
