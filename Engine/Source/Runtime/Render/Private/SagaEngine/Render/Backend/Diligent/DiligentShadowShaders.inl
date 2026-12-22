// SPDX-License-Identifier: MPL-2.0
// HLSL of the directional shadow pass on the graphics adapter. A shader is
// put together as an optional "#define SAGA_SKINNED 1", or
// "#define SAGA_INSTANCED 1" with "#define SAGA_INSTANCES n", +
// kShadowCommonHLSL + one body. The slots and their CPU mirrors are in DiligentShadowPass.cpp;
// keep both in step. Included only by DiligentShadowPass.cpp.

#pragma once

namespace SagaEngine::Render::Backend::ShadowShaders
{

/// Light matrix (slot 0) and the caster's constants (slot 1), or the
/// constants of each instance drawn at once.
static constexpr char kShadowCommonHLSL[] = R"(
#define SAGA_MAX_BONES 128

cbuffer SagaConstants0
{
    float4x4 g_LightViewProj;
};

#ifdef SAGA_INSTANCED
struct ShadowInstance
{
    float4x4 model;
    float4   alpha; // x base colour alpha, y alpha cutoff
};

cbuffer SagaConstants1
{
    ShadowInstance g_Instances[SAGA_INSTANCES];
};
#else
cbuffer SagaConstants1
{
    float4x4 g_Model;
    float4   g_Alpha; // x base colour alpha, y alpha cutoff
};
#endif

struct ShadowVSInput
{
    float3 Pos     : ATTRIB0;
    float2 UV0     : ATTRIB4;
    uint4  BoneIdx : ATTRIB6;
    float4 BoneWgt : ATTRIB7;
#ifdef SAGA_INSTANCED
    uint   Instance : SV_InstanceID;
#endif
};

struct ShadowPSInput
{
    float4 Pos : SV_POSITION;
    float2 UV  : TEXCOORD0;
#ifdef SAGA_INSTANCED
    nointerpolation float2 Alpha : TEXCOORD1;
#endif
};
)";

/// Projects a caster with the light matrix; skinned casters take the bone
/// palette in slot 2 first.
static constexpr char kShadowVSBody[] = R"(
#ifdef SAGA_SKINNED
cbuffer SagaConstants2
{
    float4x4 g_BonePalette[SAGA_MAX_BONES];
};
#endif

void main(in ShadowVSInput VSIn, out ShadowPSInput PSIn)
{
    float4 localPos = float4(VSIn.Pos, 1.0);

#ifdef SAGA_SKINNED
    uint4 idx = min(VSIn.BoneIdx, uint4(SAGA_MAX_BONES - 1, SAGA_MAX_BONES - 1,
                                        SAGA_MAX_BONES - 1, SAGA_MAX_BONES - 1));
    float4x4 skin = g_BonePalette[idx.x] * VSIn.BoneWgt.x;
    skin += g_BonePalette[idx.y] * VSIn.BoneWgt.y;
    skin += g_BonePalette[idx.z] * VSIn.BoneWgt.z;
    skin += g_BonePalette[idx.w] * VSIn.BoneWgt.w;
    localPos = mul(skin, localPos);
#endif

    // Column-major matrices: mul(matrix, vector) is the standard M * v.
#ifdef SAGA_INSTANCED
    ShadowInstance caster = g_Instances[VSIn.Instance];
    float4 worldPos = mul(caster.model, localPos);
    PSIn.Alpha = caster.alpha.xy;
#else
    float4 worldPos = mul(g_Model, localPos);
#endif
    PSIn.Pos = mul(g_LightViewProj, worldPos);
    PSIn.UV = VSIn.UV0;
}
)";

/// Alpha-tested casters only: drops the texels the scene pass would drop.
/// The albedo is texture slot 3 with its sampler in slot 4.
static constexpr char kShadowAlphaPSBody[] = R"(
Texture2D    SagaTexture3;
SamplerState SagaTexture3_sampler;

void main(in ShadowPSInput PSIn)
{
#ifdef SAGA_INSTANCED
    float2 cutoff = PSIn.Alpha;
#else
    float2 cutoff = g_Alpha.xy;
#endif
    float alpha = SagaTexture3.Sample(SagaTexture3_sampler, PSIn.UV).a * cutoff.x;
    clip(alpha - cutoff.y);
}
)";

} // namespace SagaEngine::Render::Backend::ShadowShaders
