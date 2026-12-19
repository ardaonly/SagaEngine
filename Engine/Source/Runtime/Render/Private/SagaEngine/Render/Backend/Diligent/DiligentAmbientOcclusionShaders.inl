/// @file DiligentAmbientOcclusionShaders.inl
/// @brief Entry points around the upstream XeGTAO shader, included from
///        DiligentAmbientOcclusionPass.cpp.
///
/// Every GTAO compute shader is built as kGtaoPrelude, XeGTAO.hlsli with
/// XeGTAO.h in place of its include, kGtaoConstants and one entry point.
/// The entry points follow upstream's vaGTAO.hlsl (MIT), with the bindings
/// renamed to SagaGraphics names: the constants as SagaConstants0, texture
/// slot N as SagaTextureN with its sampler SagaTextureN_sampler, and
/// storage slot N as SagaStorageN. The slots are listed in
/// DiligentAmbientOcclusionPass.cpp.

namespace GtaoShaders
{

// Normals come from the depth inside the main pass, the depths stay 32-bit
// floats, and the shaders work in full precision. VA_SATURATE is what
// upstream's vaShaderCore.h defines for HLSL.
static constexpr char kGtaoPrelude[] = R"(
#define VA_SATURATE saturate
#define XE_GTAO_GENERATE_NORMALS_INPLACE 1
#define XE_GTAO_FP32_DEPTHS 1
#define XE_GTAO_USE_HALF_FLOAT_PRECISION 0
)";

static constexpr char kGtaoConstants[] = R"(
cbuffer SagaConstants0
{
    GTAOConstants g_GTAOConsts;
};
)";

// Scene depth in, the five mips of view-space depth out.
static constexpr char kPrefilterEntry[] = R"(
Texture2D<float>   SagaTexture1;
SamplerState       SagaTexture1_sampler;
RWTexture2D<float> SagaStorage3;
RWTexture2D<float> SagaStorage4;
RWTexture2D<float> SagaStorage5;
RWTexture2D<float> SagaStorage6;
RWTexture2D<float> SagaStorage7;

[numthreads(8, 8, 1)]
void main(uint2 dispatchThreadID : SV_DispatchThreadID, uint2 groupThreadID : SV_GroupThreadID)
{
    XeGTAO_PrefilterDepths16x16(dispatchThreadID, groupThreadID, g_GTAOConsts,
                                SagaTexture1, SagaTexture1_sampler,
                                SagaStorage3, SagaStorage4, SagaStorage5, SagaStorage6, SagaStorage7);
}
)";

// View-space depth in, the raw occlusion term and the depth edges out. The
// slice and step counts per level come with the quality, as defines.
static constexpr char kMainEntry[] = R"(
Texture2D<float>          SagaTexture1;
SamplerState              SagaTexture1_sampler;
RWTexture2D<uint>         SagaStorage3;
RWTexture2D<unorm float>  SagaStorage4;

// The noise of vaGTAO.hlsl: a Hilbert curve index spread by the R2 sequence.
float2 SpatioTemporalNoise(uint2 pixCoord, uint temporalIndex)
{
    uint index = HilbertIndex(pixCoord.x, pixCoord.y);
    index += 288 * (temporalIndex % 64);
    return frac(0.5 + index * float2(0.75487766624669276005, 0.5698402909980532659114));
}

[numthreads(XE_GTAO_NUMTHREADS_X, XE_GTAO_NUMTHREADS_Y, 1)]
void main(uint2 pixCoord : SV_DispatchThreadID)
{
    XeGTAO_MainPass(pixCoord, SAGA_GTAO_SLICES, SAGA_GTAO_STEPS,
                    SpatioTemporalNoise(pixCoord, g_GTAOConsts.NoiseIndex), float3(0.0, 0.0, 0.0),
                    g_GTAOConsts, SagaTexture1, SagaTexture1_sampler, SagaStorage3, SagaStorage4);
}
)";

// One edge-aware blur: the occlusion term and the edges in, the blurred term
// out. Both inputs are gathered with the first one's sampler. Each thread writes two pixels side by side; the last pass also turns
// the term into the final visibility.
static constexpr char kDenoiseEntry[] = R"(
Texture2D<uint>   SagaTexture1;
SamplerState      SagaTexture1_sampler;
Texture2D<float>  SagaTexture3; // read through SagaTexture1's sampler
RWTexture2D<uint> SagaStorage5;

[numthreads(XE_GTAO_NUMTHREADS_X, XE_GTAO_NUMTHREADS_Y, 1)]
void main(uint2 dispatchThreadID : SV_DispatchThreadID)
{
    XeGTAO_Denoise(dispatchThreadID * uint2(2, 1), g_GTAOConsts, SagaTexture1, SagaTexture3,
                   SagaTexture1_sampler, SagaStorage5, SAGA_GTAO_LAST_PASS);
}
)";

} // namespace GtaoShaders
