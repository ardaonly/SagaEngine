// SPDX-License-Identifier: MPL-2.0
// HLSL that wraps the upstream SMAA source (Vendor/SMAA/SMAA.hlsl, MIT) for
// the graphics adapter. A shader is put together as
//   preset define + kSmaaPrelude + pass prelude + SMAA.hlsl + pass entry.
// The prelude ports SMAA to the adapter's binding names: each texture
// SagaTextureN travels with its own sampler SagaTextureN_sampler, so SMAA's
// texture parameters carry both. Included only by DiligentSmaaPass.cpp.

#pragma once

namespace SagaEngine::Render::Backend::SmaaShaders
{

/// Shared by every SMAA shader. Constants slot 7 holds the target size and
/// the options; both stages read it.
static constexpr char kSmaaPrelude[] = R"(
#define SMAA_CUSTOM_SL 1
cbuffer SagaConstants7
{
    float4 g_SmaaMetrics; // 1 / width, 1 / height, width, height
    float4 g_SmaaOptions; // x: the colour input holds linear values
};
#define SMAA_RT_METRICS g_SmaaMetrics

#define SMAATexture2D(tex) Texture2D tex, SamplerState tex##_sampler
#define SMAATexturePass2D(tex) tex, tex##_sampler
#define SMAASampleLevelZero(tex, coord) tex.SampleLevel(tex##_sampler, coord, 0)
#define SMAASampleLevelZeroPoint(tex, coord) tex.SampleLevel(tex##_sampler, coord, 0)
#define SMAASampleLevelZeroOffset(tex, coord, offset) tex.SampleLevel(tex##_sampler, coord, 0, offset)
#define SMAASample(tex, coord) tex.Sample(tex##_sampler, coord)
#define SMAASampleOffset(tex, coord, offset) tex.Sample(tex##_sampler, coord, offset)
#define SMAA_FLATTEN [flatten]
#define SMAA_BRANCH [branch]
#define SMAATexture2DMS2(tex) Texture2DMS<float4, 2> tex
#define SMAALoad(tex, pos, sample) tex.Load(pos, sample)

// The fullscreen triangle that every pass draws, as in the tone map.
float2 SagaSmaaFullscreenUV(uint vertexId)
{
    return float2((vertexId << 1) & 2, vertexId & 2);
}

float4 SagaSmaaFullscreenPosition(float2 uv)
{
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
)";

/// Edge detection: SMAA finds edges by luma in gamma space. The tone-mapped
/// image is read back as linear values when its texture is sRGB or float,
/// so each point sample is encoded to sRGB first.
static constexpr char kEdgePrelude[] = R"(
float4 SagaSmaaToGamma(float4 color)
{
    if (g_SmaaOptions.x > 0.5)
    {
        float3 c = saturate(color.rgb);
        float3 low = c * 12.92;
        float3 high = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
        color.rgb = lerp(high, low, step(c, 0.0031308));
    }
    return color;
}
#define SMAASamplePoint(tex, coord) SagaSmaaToGamma(tex.Sample(tex##_sampler, coord))
)";

/// The other passes read their inputs as stored.
static constexpr char kPlainPrelude[] = R"(
#define SMAASamplePoint(tex, coord) tex.Sample(tex##_sampler, coord)
)";

static constexpr char kEdgeVS[] = R"(
struct SagaSmaaEdgeVSOutput
{
    float4 Pos     : SV_POSITION;
    float2 UV      : TEXCOORD0;
    float4 Offset0 : TEXCOORD1;
    float4 Offset1 : TEXCOORD2;
    float4 Offset2 : TEXCOORD3;
};

void main(in uint vertexId : SV_VertexID, out SagaSmaaEdgeVSOutput Out)
{
    float2 uv = SagaSmaaFullscreenUV(vertexId);
    float4 offset[3];
    SMAAEdgeDetectionVS(uv, offset);
    Out.Pos = SagaSmaaFullscreenPosition(uv);
    Out.UV = uv;
    Out.Offset0 = offset[0];
    Out.Offset1 = offset[1];
    Out.Offset2 = offset[2];
}
)";

static constexpr char kEdgePS[] = R"(
Texture2D    SagaTexture0; // tone-mapped colour
SamplerState SagaTexture0_sampler;

struct SagaSmaaEdgeVSOutput
{
    float4 Pos     : SV_POSITION;
    float2 UV      : TEXCOORD0;
    float4 Offset0 : TEXCOORD1;
    float4 Offset1 : TEXCOORD2;
    float4 Offset2 : TEXCOORD3;
};

float4 main(in SagaSmaaEdgeVSOutput In) : SV_Target
{
    float4 offset[3] = {In.Offset0, In.Offset1, In.Offset2};
    return float4(SMAALumaEdgeDetectionPS(In.UV, offset, SMAATexturePass2D(SagaTexture0)), 0.0, 0.0);
}
)";

static constexpr char kWeightVS[] = R"(
struct SagaSmaaWeightVSOutput
{
    float4 Pos      : SV_POSITION;
    float2 UV       : TEXCOORD0;
    float2 PixCoord : TEXCOORD1;
    float4 Offset0  : TEXCOORD2;
    float4 Offset1  : TEXCOORD3;
    float4 Offset2  : TEXCOORD4;
};

void main(in uint vertexId : SV_VertexID, out SagaSmaaWeightVSOutput Out)
{
    float2 uv = SagaSmaaFullscreenUV(vertexId);
    float2 pixCoord;
    float4 offset[3];
    SMAABlendingWeightCalculationVS(uv, pixCoord, offset);
    Out.Pos = SagaSmaaFullscreenPosition(uv);
    Out.UV = uv;
    Out.PixCoord = pixCoord;
    Out.Offset0 = offset[0];
    Out.Offset1 = offset[1];
    Out.Offset2 = offset[2];
}
)";

static constexpr char kWeightPS[] = R"(
Texture2D    SagaTexture0; // edges
SamplerState SagaTexture0_sampler;
Texture2D    SagaTexture2; // SMAA area table
SamplerState SagaTexture2_sampler;
Texture2D    SagaTexture4; // SMAA search table
SamplerState SagaTexture4_sampler;

struct SagaSmaaWeightVSOutput
{
    float4 Pos      : SV_POSITION;
    float2 UV       : TEXCOORD0;
    float2 PixCoord : TEXCOORD1;
    float4 Offset0  : TEXCOORD2;
    float4 Offset1  : TEXCOORD3;
    float4 Offset2  : TEXCOORD4;
};

float4 main(in SagaSmaaWeightVSOutput In) : SV_Target
{
    float4 offset[3] = {In.Offset0, In.Offset1, In.Offset2};
    return SMAABlendingWeightCalculationPS(In.UV, In.PixCoord, offset,
                                           SMAATexturePass2D(SagaTexture0),
                                           SMAATexturePass2D(SagaTexture2),
                                           SMAATexturePass2D(SagaTexture4),
                                           float4(0.0, 0.0, 0.0, 0.0));
}
)";

static constexpr char kBlendVS[] = R"(
struct SagaSmaaBlendVSOutput
{
    float4 Pos    : SV_POSITION;
    float2 UV     : TEXCOORD0;
    float4 Offset : TEXCOORD1;
};

void main(in uint vertexId : SV_VertexID, out SagaSmaaBlendVSOutput Out)
{
    float2 uv = SagaSmaaFullscreenUV(vertexId);
    float4 offset;
    SMAANeighborhoodBlendingVS(uv, offset);
    Out.Pos = SagaSmaaFullscreenPosition(uv);
    Out.UV = uv;
    Out.Offset = offset;
}
)";

/// Neighbourhood blending. The tone map stored premultiplied colour, so
/// pixels at the edge of what the view drew blend without dark fringes; the
/// result goes back to straight alpha for the composite over the back buffer.
static constexpr char kBlendPS[] = R"(
Texture2D    SagaTexture0; // tone-mapped colour, premultiplied
SamplerState SagaTexture0_sampler;
Texture2D    SagaTexture2; // blend weights
SamplerState SagaTexture2_sampler;

struct SagaSmaaBlendVSOutput
{
    float4 Pos    : SV_POSITION;
    float2 UV     : TEXCOORD0;
    float4 Offset : TEXCOORD1;
};

float4 main(in SagaSmaaBlendVSOutput In) : SV_Target
{
    float4 color = SMAANeighborhoodBlendingPS(In.UV, In.Offset,
                                              SMAATexturePass2D(SagaTexture0),
                                              SMAATexturePass2D(SagaTexture2));
    color.rgb = color.a > 0.0 ? color.rgb / color.a : float3(0.0, 0.0, 0.0);
    return color;
}
)";

} // namespace SagaEngine::Render::Backend::SmaaShaders
