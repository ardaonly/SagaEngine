// SPDX-License-Identifier: MPL-2.0
/// @file DiligentParticleShaders.inl
/// @brief HLSL of the GPU particles, included from DiligentParticlePass.cpp.
///        Bindings follow SagaGraphics names: the frame constants as
///        SagaConstants0, the emitter's as SagaConstants1, storage slot N as
///        SagaStorageN and texture slot N as SagaTextureN. The CPU mirror of
///        the emitter's constants is ParticleConstants in
///        DiligentParticlePass.cpp; keep both in step.

#pragma once

namespace SagaEngine::Render::Backend::ParticleShaders
{

/// The emitter's constants, the slot texel helpers and the particle's
/// random numbers, shared by the update and the draw.
static constexpr char kParticleCommonHLSL[] = R"(
cbuffer SagaConstants1 // emitter
{
    float4 g_EmitterPosition;  // xyz, w time in seconds
    float4 g_EmitterDirection; // xyz unit direction, w cone half angle
    float4 g_EmitterTiming;    // x rate, y slots, z lifetime, w variance
    float4 g_EmitterMotion;    // x speed, y drag, z start size, w end size
    float4 g_EmitterAcceleration; // xyz, w 1 when lit
    float4 g_EmitterStartColor;
    float4 g_EmitterEndColor;
    float4 g_EmitterSlots;     // x first slot, y 1 to reset, z seed, w duration (0 for ever)
    float4 g_EmitterBlend;     // x 1 when additive, y 1 with a texture
    float4 g_CameraRight;
    float4 g_CameraUp;
};

#ifndef SAGA_PI
#define SAGA_PI 3.14159265
#endif

struct ParticlePSInput
{
    float4 Pos      : SV_POSITION;
    float3 WorldPos : TEXCOORD0;
    float2 Corner   : TEXCOORD1;
    float4 Color    : COLOR0;
};

// The texel of slot `slot` in the state texture, SAGA_STATE_WIDTH across.
int2 ParticleTexel(uint slot)
{
    return int2(slot % SAGA_STATE_WIDTH, slot / SAGA_STATE_WIDTH);
}

// The particle slot `slot` holds now: how many were born before it, or a
// negative number when it has none yet. Slot j holds births j, j + N, ...
float ParticleBirth(uint slot)
{
    float slots = g_EmitterTiming.y;
    float born = g_EmitterPosition.w * g_EmitterTiming.x;
    if (g_EmitterSlots.w > 0.0)
        born = min(born, g_EmitterSlots.w * g_EmitterTiming.x);
    float round = floor((born - float(slot)) / slots);
    return float(slot) + round * slots;
}

uint ParticleHash(uint value)
{
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    value *= 0x846ca68bu;
    value ^= value >> 16;
    return value;
}

// The `index`th random number of birth `birth`, from 0 to 1.
float ParticleRandom(float birth, uint index)
{
    uint seed = ParticleHash(uint(g_EmitterSlots.z) * 0x9e3779b9u + uint(birth));
    return float(ParticleHash(seed + index * 0x632be5abu) & 0xffffffu) / 16777216.0;
}
)";

/// One thread a slot: a slot whose particle was born since the last frame
/// takes where the emitter is now, so a particle stays where it was born.
static constexpr char kParticleUpdateCS[] = R"(
RWTexture2D<float4> SagaStorage2; // xyz where the particle was born, w its birth

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint slot = id.x;
    if (slot >= uint(g_EmitterTiming.y))
        return;
    int2 texel = ParticleTexel(uint(g_EmitterSlots.x) + slot);
    float birth = ParticleBirth(slot);
    float4 state = SagaStorage2[texel];
    if (g_EmitterSlots.y > 0.5 || state.w != birth)
        SagaStorage2[texel] = float4(g_EmitterPosition.xyz, birth);
}
)";

/// A camera-facing square a particle; a slot without a living particle is
/// pushed out of the view. Where the particle is follows from its age:
/// with drag k and acceleration g, it moves v0 (1 - e^-kt) / k and
/// g (t - (1 - e^-kt) / k) / k from where it was born.
static constexpr char kParticleVSBody[] = R"(
Texture2D<float4> SagaTexture2; // the slots' state

static const float2 kCorners[6] = {
    float2(-1.0, -1.0), float2(1.0, -1.0), float2(1.0, 1.0),
    float2(-1.0, -1.0), float2(1.0, 1.0), float2(-1.0, 1.0)};

void main(uint vertexId : SV_VertexID, uint instance : SV_InstanceID,
          out ParticlePSInput PSIn)
{
    PSIn.Pos = float4(0.0, 0.0, -2.0, 1.0);
    PSIn.WorldPos = float3(0.0, 0.0, 0.0);
    PSIn.Corner = float2(0.0, 0.0);
    PSIn.Color = float4(0.0, 0.0, 0.0, 0.0);

    float4 state = SagaTexture2.Load(int3(ParticleTexel(uint(g_EmitterSlots.x) + instance), 0));
    float birth = state.w;
    if (birth < 0.0)
        return;
    float variance = g_EmitterTiming.w;
    float life = g_EmitterTiming.z * (1.0 + variance * (2.0 * ParticleRandom(birth, 0u) - 1.0));
    float age = g_EmitterPosition.w - birth / g_EmitterTiming.x;
    if (age < 0.0 || age >= life || life <= 0.0)
        return;

    // A direction in the cone around the emitter's.
    float cosAngle = lerp(1.0, cos(g_EmitterDirection.w), ParticleRandom(birth, 1u));
    float sinAngle = sqrt(saturate(1.0 - cosAngle * cosAngle));
    float around = 2.0 * SAGA_PI * ParticleRandom(birth, 2u);
    float3 axis = g_EmitterDirection.xyz;
    float3 side = abs(axis.y) < 0.99 ? normalize(cross(axis, float3(0.0, 1.0, 0.0)))
                                     : normalize(cross(axis, float3(1.0, 0.0, 0.0)));
    float3 other = cross(axis, side);
    float3 direction = axis * cosAngle + (side * cos(around) + other * sin(around)) * sinAngle;
    float speed = g_EmitterMotion.x * (1.0 + variance * (2.0 * ParticleRandom(birth, 3u) - 1.0));

    float drag = g_EmitterMotion.y;
    float3 gravity = g_EmitterAcceleration.xyz;
    float3 offset;
    if (drag > 1.0e-4)
    {
        float slowed = (1.0 - exp(-drag * age)) / drag;
        offset = direction * speed * slowed + gravity * ((age - slowed) / drag);
    }
    else
    {
        offset = direction * speed * age + 0.5 * gravity * age * age;
    }
    float3 center = state.xyz + offset;

    float t = age / life;
    float size = lerp(g_EmitterMotion.z, g_EmitterMotion.w, t) *
                 (1.0 + variance * (2.0 * ParticleRandom(birth, 4u) - 1.0));
    float spin = 2.0 * SAGA_PI * ParticleRandom(birth, 5u);
    float2 corner = kCorners[vertexId % 6u];
    float2 turned = float2(corner.x * cos(spin) - corner.y * sin(spin),
                           corner.x * sin(spin) + corner.y * cos(spin));
    float3 world = center + (g_CameraRight.xyz * turned.x + g_CameraUp.xyz * turned.y) * (0.5 * size);

    float4 color = lerp(g_EmitterStartColor, g_EmitterEndColor, t);
    if (g_EmitterAcceleration.w > 0.5)
    {
        // A puff faces every way at once: the ambient light and half the
        // sun reach it.
        float3 light = g_AmbientColor.rgb * g_AmbientColor.w;
        if (g_LightDirection.w > 0.5)
            light += 0.5 * g_LightColor.rgb * g_LightColor.w;
        color.rgb *= light;
    }

    PSIn.Pos = mul(g_ViewProj, float4(world, 1.0));
    PSIn.WorldPos = world;
    PSIn.Corner = corner;
    PSIn.Color = color;
}
)";

/// The particle's shape from its texture's alpha or a soft round spot, in
/// the fog, written with its colour already multiplied by its alpha. An
/// additive emitter's pipeline adds the colour, and both lay the alpha over
/// the target's, which keeps how much of it is covered.
static constexpr char kParticlePSBody[] = R"(
Texture2D    SagaTexture3; // the shape
SamplerState SagaTexture3_sampler;

float4 main(in ParticlePSInput PSIn) : SV_Target
{
    float shape;
    if (g_EmitterBlend.y > 0.5)
    {
        float2 uv = PSIn.Corner * float2(0.5, -0.5) + 0.5;
        shape = SagaTexture3.Sample(SagaTexture3_sampler, uv).a;
    }
    else
    {
        float reach = length(PSIn.Corner);
        shape = 1.0 - smoothstep(0.2, 1.0, reach);
    }
    float alpha = saturate(PSIn.Color.a * shape);
    float3 color = PSIn.Color.rgb;
    if (g_EmitterBlend.x > 0.5)
        return float4(color * alpha * FogVisibility(PSIn.WorldPos), alpha);
    return float4(ApplyFog(color, PSIn.WorldPos) * alpha, alpha);
}
)";

} // namespace SagaEngine::Render::Backend::ParticleShaders
