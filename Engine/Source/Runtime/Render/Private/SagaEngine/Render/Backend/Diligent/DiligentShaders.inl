/// @file DiligentShaders.inl
/// @brief Embedded HLSL for the scene renderer, included from DiligentSceneShaders.cpp.
///
/// Every scene shader is built as kSceneCommonHLSL + one body, so the
/// constant declarations exist exactly once. Their CPU mirrors are in
/// DiligentSceneConstants.h; keep both in step.
///
/// The scene draws on the graphics adapter, so its bindings follow
/// SagaGraphics names: inline constants as SagaConstants0 (frame), 1
/// (object) and 2 (bones), and each texture as SagaTextureN with its sampler
/// SagaTextureN_sampler. The slots are listed in DiligentSceneDraws.cpp.
///
/// Variants come from macros instead of copied sources:
///   SAGA_SKINNED    — vertex shader applies the bone palette.
///   SAGA_PARTICLES  — the particles' shaders, which bind their emitter's
///                     constants in place of the object's.
///   SAGA_INSTANCED  — vertex shader reads where each draw is from
///                     SagaConstants42 by its instance, SAGA_INSTANCES of
///                     them, and leaves the object constants to the pixel
///                     shader.
/// The shadow pass has its own shaders in DiligentShadowShaders.inl.
///
/// MeshVertex layout (76 bytes):
///   pos(3f) normal(3f) tangent(3f) handedness(1f) uv0(2f) uv1(2f)
///   boneIndices(4u8) boneWeights(4f)

// ─── Sky functions ──────────────────────────────────────────────────

// The sky as plain functions of their inputs. The scene shaders feed them
// frame constants; the environment map passes feed them their own, so
// reflections show the same sky the player sees.
static constexpr char kSkyFunctionsHLSL[] = R"(
// Sky colour seen along `dir`, without the sun.
float3 SkyGradientOf(float3 dir, float3 zenith, float3 horizon, float3 ground)
{
    if (dir.y >= 0.0)
        return lerp(horizon, zenith, pow(saturate(dir.y), 0.45));
    return lerp(horizon, ground, pow(saturate(-dir.y * 3.0), 0.6));
}

// Soft glow around the sun, without its disk. Zero below the horizon.
float3 SunGlow(float3 dir, float3 toSun, float3 sun)
{
    return sun * pow(saturate(dot(dir, toSun)), 48.0) * 0.35 * step(-0.02, dir.y);
}

// How much the horizon fog hides the sky along `dir`.
float HorizonFogAmount(float3 dir, float maxOpacity)
{
    return pow(1.0 - saturate(abs(dir.y) * 2.5), 3.0) * maxOpacity;
}
)";

// ─── Shared declarations ────────────────────────────────────────────

static constexpr char kSceneCommonHLSL[] = R"(
#define SAGA_MAX_BONES 128
#define SAGA_MAX_SHADOW_CASCADES 4
#define SAGA_PI 3.14159265

cbuffer SagaConstants0 // frame
{
    float4x4 g_ViewProj;
    float4x4 g_InvViewProj;
    float4x4 g_PrevViewProj;       // last frame's, without its jitter
    float4x4 g_UnjitteredViewProj; // this frame's, without its jitter
    float4x4 g_CascadeViewProj[SAGA_MAX_SHADOW_CASCADES];
    float4   g_CameraPosition;
    float4   g_LightDirection;   // xyz = direction light rays travel, w = enabled
    float4   g_LightColor;       // rgb, w = intensity
    float4   g_AmbientColor;     // rgb, w = intensity
    float4   g_HemisphereSky;    // rgb, w = enabled
    float4   g_HemisphereGround; // rgb, w = intensity
    float4   g_ShadowParams;     // x cascade blend band, z inv res, w pcf radius
    float4   g_FogColor;         // rgb, w = enabled
    float4   g_FogParams;        // x density, y height falloff, z base height, w start distance
    float4   g_FogParams2;       // x max opacity, y volumetric fog range (0 off), z its slices
    float4   g_SkyZenith;        // rgb, w = enabled
    float4   g_SkyHorizon;       // rgb, w = sun disk cos
    float4   g_SkyGround;        // rgb, w = sun disk intensity
    float4   g_PostParams;       // x exposure, y tone mapper, z hdr target active
    float4   g_LightCounts;      // x local light count, y environment mips, z ambient occlusion scale, w contact shadow scale
    float4   g_ProbeBoxMin;      // xyz, w = probe on
    float4   g_ProbeBoxMax;      // xyz, w = probe specular mips
    float4   g_ProbePosition;    // xyz, w = blend distance past the box
    float4   g_CameraForward;    // xyz view direction, w = shadow cascade count
    float4   g_CascadeSplits;    // far view depth of each cascade
    float4   g_CascadeDepthBias; // each cascade's depth bias
    float4   g_CascadeNormalOffset; // each cascade's normal offset (m)
    float4   g_ClusterGrid;      // x tiles across, y down, z depth slices, w clusters made
    float4   g_ClusterDepth;     // x near plane, y slices per log of depth, zw target size
    float4   g_IrradianceBoxMin; // xyz, w = probes read
    float4   g_IrradianceBoxMax; // xyz, w = blend distance past the box
    float4   g_IrradianceGrid;   // xyz probes along each side, w lookup offset (m)
    float4   g_Decals;           // x decals, y 1 when their pictures are bound
};

#if !defined(SAGA_INSTANCED) && !defined(SAGA_PARTICLES)
cbuffer SagaConstants1 // object
{
    float4x4 g_Model;
    float4x4 g_PrevModel;        // where the object was last frame
    float4   g_NormalRow0;
    float4   g_NormalRow1;
    float4   g_NormalRow2;
    float4   g_BaseColor;
    float4   g_Emissive;
    float4   g_Material;         // x metallic, y roughness, z normal scale, w alpha cutoff
    float4   g_ObjectFlags;      // x shading model, y sample shadows, z render queue, w texture bits
    float4   g_ClearCoat;        // x coat (0 none), y its roughness
};
#endif

struct SceneVSInput
{
    float3 Pos        : ATTRIB0;
    float3 Normal     : ATTRIB1;
    float3 Tangent    : ATTRIB2;
    float  Handedness : ATTRIB3;
    float2 UV0        : ATTRIB4;
    float2 UV1        : ATTRIB5;
    uint4  BoneIdx    : ATTRIB6;
    float4 BoneWgt    : ATTRIB7;
#ifdef SAGA_INSTANCED
    uint   Instance   : SV_InstanceID;
#endif
};

struct ScenePSInput
{
    float4 Pos       : SV_POSITION;
    float3 WorldPos  : TEXCOORD1;
    float3 Normal    : NORMAL;
    float4 Tangent   : TANGENT;
    float2 UV        : TEXCOORD0;
#ifdef SAGA_MOTION_VECTORS
    // Clip positions without the jitter, this frame and the last.
    float4 CurrentClip  : TEXCOORD2;
    float4 PreviousClip : TEXCOORD3;
#endif
};

// The height fog's optical depth from the camera to `worldPos`.
float HeightFogDepth(float3 worldPos)
{
    if (g_FogColor.w < 0.5)
        return 0.0;

    float3 toPoint = worldPos - g_CameraPosition.xyz;
    float  dist = length(toPoint);
    float  travelled = max(dist - g_FogParams.w, 0.0);
    if (travelled <= 0.0)
        return 0.0;

    float falloff = max(g_FogParams.y, 0.0);
    float densityAtEye = g_FogParams.x *
        exp(-falloff * (g_CameraPosition.y - g_FogParams.z));
    float heightTerm = falloff * toPoint.y;
    float integral = abs(heightTerm) > 0.0001
        ? (1.0 - exp(-heightTerm)) / heightTerm
        : 1.0;
    return densityAtEye * integral * travelled;
}

// How much of the colour at `worldPos` the height fog replaces, 0 to 1.
float HeightFogAmount(float3 worldPos)
{
    float depth = HeightFogDepth(worldPos);
    if (depth <= 0.0)
        return 0.0;
    float amount = 1.0 - exp(-depth);
    return clamp(amount, 0.0, g_FogParams2.x);
}

float3 ApplyHeightFog(float3 color, float3 worldPos)
{
    float amount = HeightFogAmount(worldPos);
    return amount > 0.0 ? lerp(color, g_FogColor.rgb, amount) : color;
}

// Sky colour seen along `dir`, without the sun.
float3 SkyGradient(float3 dir)
{
    return SkyGradientOf(dir, g_SkyZenith.rgb, g_SkyHorizon.rgb, g_SkyGround.rgb);
}
)";

// ─── Scene vertex shader ────────────────────────────────────────────

static constexpr char kSceneVSBody[] = R"(
#ifdef SAGA_SKINNED
cbuffer SagaConstants2 // bones
{
    float4x4 g_BonePalette[SAGA_MAX_BONES];
};
#ifdef SAGA_MOTION_VECTORS
cbuffer SagaConstants41 // last frame's bones
{
    float4x4 g_PrevBonePalette[SAGA_MAX_BONES];
};
#endif
#endif

#ifdef SAGA_INSTANCED
struct SceneInstance
{
    float4x4 model;
    float4x4 prevModel;
    float4   normalRow0;
    float4   normalRow1;
    float4   normalRow2;
};

cbuffer SagaConstants42 // where each draw is
{
    SceneInstance g_Instances[SAGA_INSTANCES];
};

#define SAGA_MODEL       g_Instances[VSIn.Instance].model
#define SAGA_PREV_MODEL  g_Instances[VSIn.Instance].prevModel
#define SAGA_NORMAL_ROW0 g_Instances[VSIn.Instance].normalRow0
#define SAGA_NORMAL_ROW1 g_Instances[VSIn.Instance].normalRow1
#define SAGA_NORMAL_ROW2 g_Instances[VSIn.Instance].normalRow2
#else
#define SAGA_MODEL       g_Model
#define SAGA_PREV_MODEL  g_PrevModel
#define SAGA_NORMAL_ROW0 g_NormalRow0
#define SAGA_NORMAL_ROW1 g_NormalRow1
#define SAGA_NORMAL_ROW2 g_NormalRow2
#endif

void main(in SceneVSInput VSIn, out ScenePSInput PSIn)
{
    float4 localPos     = float4(VSIn.Pos, 1.0);
    float3 localNormal  = VSIn.Normal;
    float3 localTangent = VSIn.Tangent;

#ifdef SAGA_SKINNED
    uint4 idx = min(VSIn.BoneIdx, uint4(SAGA_MAX_BONES - 1, SAGA_MAX_BONES - 1,
                                        SAGA_MAX_BONES - 1, SAGA_MAX_BONES - 1));
    float4x4 skin = g_BonePalette[idx.x] * VSIn.BoneWgt.x;
    skin += g_BonePalette[idx.y] * VSIn.BoneWgt.y;
    skin += g_BonePalette[idx.z] * VSIn.BoneWgt.z;
    skin += g_BonePalette[idx.w] * VSIn.BoneWgt.w;
    localPos     = mul(skin, localPos);
    localNormal  = mul(skin, float4(localNormal, 0.0)).xyz;
    localTangent = mul(skin, float4(localTangent, 0.0)).xyz;
#endif

    // Column-major matrices: mul(matrix, vector) is the standard M * v.
    float4 worldPos = mul(SAGA_MODEL, localPos);
    PSIn.Pos = mul(g_ViewProj, worldPos);
    PSIn.WorldPos = worldPos.xyz;
    PSIn.Normal = float3(
        dot(SAGA_NORMAL_ROW0.xyz, localNormal),
        dot(SAGA_NORMAL_ROW1.xyz, localNormal),
        dot(SAGA_NORMAL_ROW2.xyz, localNormal));
    float3 worldTangent = mul(SAGA_MODEL, float4(localTangent, 0.0)).xyz;
    PSIn.Tangent = float4(worldTangent, VSIn.Handedness < 0.0 ? -1.0 : 1.0);
    PSIn.UV = VSIn.UV0;

#ifdef SAGA_MOTION_VECTORS
    float4 previousLocal = float4(VSIn.Pos, 1.0);
#ifdef SAGA_SKINNED
    float4x4 previousSkin = g_PrevBonePalette[idx.x] * VSIn.BoneWgt.x;
    previousSkin += g_PrevBonePalette[idx.y] * VSIn.BoneWgt.y;
    previousSkin += g_PrevBonePalette[idx.z] * VSIn.BoneWgt.z;
    previousSkin += g_PrevBonePalette[idx.w] * VSIn.BoneWgt.w;
    previousLocal = mul(previousSkin, previousLocal);
#endif
    PSIn.CurrentClip = mul(g_UnjitteredViewProj, worldPos);
    PSIn.PreviousClip = mul(g_PrevViewProj, mul(SAGA_PREV_MODEL, previousLocal));
#endif
}
)";

// ─── Volumetric fog ─────────────────────────────────────────────────

// Reads the volumetric fog's grid (DiligentVolumetricFogShaders.inl) for
// the scene and the sky. Each source names the grid's slot first, as
// g_FogVolume and g_FogVolume_sampler. The grid is read only when
// g_FogParams2.y holds its range; otherwise the height fog applies.
static constexpr char kFogVolumeHLSL[] = R"(
Texture3D    g_FogVolume;
SamplerState g_FogVolume_sampler;

bool VolumetricFogOn()
{
    return g_FogParams2.y > 0.0;
}

// The fog between the camera and `worldPos`, at most the grid's range of
// view depth away: rgb the light it adds, a the share of the colour behind
// it that still shows, with the fog's opacity held to its most.
float4 VolumetricFogAt(float3 worldPos)
{
    float4 clip = mul(g_ViewProj, float4(worldPos, 1.0));
    float2 uv = saturate(float2(clip.x / clip.w * 0.5 + 0.5, 0.5 - clip.y / clip.w * 0.5));
    float depth = dot(worldPos - g_CameraPosition.xyz, g_CameraForward.xyz);
    float w = sqrt(saturate(depth / g_FogParams2.y));
    // Slice z holds the fog up to its far boundary, (z + 1) / slices.
    float4 fog = g_FogVolume.SampleLevel(g_FogVolume_sampler,
                                         float3(uv, w - 0.5 / g_FogParams2.z),
                                         0.0);
    float opacity = 1.0 - fog.a;
    if (opacity > g_FogParams2.x)
    {
        fog.rgb *= g_FogParams2.x / opacity;
        fog.a = 1.0 - g_FogParams2.x;
    }
    return fog;
}

// The height fog's share of the colour still seen past the grid's range.
float FogBeyondTheGrid(float3 worldPos)
{
    float3 toPoint = worldPos - g_CameraPosition.xyz;
    float depth = dot(toPoint, g_CameraForward.xyz);
    if (depth <= g_FogParams2.y)
        return 1.0;
    float3 edge = g_CameraPosition.xyz + toPoint * (g_FogParams2.y / depth);
    return exp(-max(HeightFogDepth(worldPos) - HeightFogDepth(edge), 0.0));
}

float3 ApplyFog(float3 color, float3 worldPos)
{
    if (!VolumetricFogOn())
        return ApplyHeightFog(color, worldPos);
    color = lerp(g_FogColor.rgb, color, FogBeyondTheGrid(worldPos));
    float4 fog = VolumetricFogAt(worldPos);
    return color * fog.a + fog.rgb;
}

// The share of the colour at `worldPos` that the fog lets through.
float FogVisibility(float3 worldPos)
{
    if (!VolumetricFogOn())
        return 1.0 - HeightFogAmount(worldPos);
    return VolumetricFogAt(worldPos).a * FogBeyondTheGrid(worldPos);
}
)";

// ─── Scene pixel shader ─────────────────────────────────────────────

static constexpr char kScenePSBody[] = R"(
// Readable names for the graphics texture slots.
#define g_Albedo                  SagaTexture3
#define g_Albedo_sampler          SagaTexture3_sampler
#define g_NormalMap               SagaTexture5
#define g_NormalMap_sampler       SagaTexture5_sampler
#define g_MRAMap                  SagaTexture7
#define g_MRAMap_sampler          SagaTexture7_sampler
#define g_EmissiveMap             SagaTexture9
#define g_EmissiveMap_sampler     SagaTexture9_sampler
#define g_ShadowMap               SagaTexture11
#define g_ShadowMap_sampler       SagaTexture11_sampler
#define g_EnvSpecular             SagaTexture13
#define g_EnvSpecular_sampler     SagaTexture13_sampler
#define g_EnvIrradiance           SagaTexture15
#define g_EnvIrradiance_sampler   SagaTexture15_sampler
#define g_ProbeSpecular           SagaTexture17
#define g_ProbeSpecular_sampler   SagaTexture17_sampler
#define g_ProbeIrradiance         SagaTexture19
#define g_ProbeIrradiance_sampler SagaTexture19_sampler
#define g_AmbientOcclusion        SagaTexture21
#define g_ContactShadow           SagaTexture23

Texture2D    g_Albedo;
SamplerState g_Albedo_sampler;
Texture2D    g_NormalMap;
SamplerState g_NormalMap_sampler;
Texture2D    g_MRAMap;
SamplerState g_MRAMap_sampler;
Texture2D    g_EmissiveMap;
SamplerState g_EmissiveMap_sampler;
Texture2DArray         g_ShadowMap;
SamplerComparisonState g_ShadowMap_sampler;
// The sky filtered for rough reflections (one roughness step per mip) and
// for diffuse light. Read only when g_LightCounts.y holds their mip count.
TextureCube            g_EnvSpecular;
SamplerState           g_EnvSpecular_sampler;
TextureCube            g_EnvIrradiance;
SamplerState           g_EnvIrradiance_sampler;
// The reflection probe's maps, the same pair drawn from the scene. Read
// only when g_ProbeBoxMin.w is set.
TextureCube            g_ProbeSpecular;
SamplerState           g_ProbeSpecular_sampler;
TextureCube            g_ProbeIrradiance;
SamplerState           g_ProbeIrradiance_sampler;
// GTAO's visibility from 0 to 255, at g_LightCounts.z times the target's
// size. Read only when that scale is set, which is only for opaque draws
// of the camera.
Texture2D<uint>        g_AmbientOcclusion;
// How much of the sun reaches each pixel past nearby surfaces, from 0 to
// 1, at g_LightCounts.w times the target's size. Read only when that scale
// is set, which is only for opaque draws of the camera while the sun casts
// shadows.
Texture2D<float>       g_ContactShadow;
// The local lights, three texels each (position and range, colour times
// intensity and the outer cone, direction and the inner cone), and for
// each cluster of the view eight words: four with a bit for each light
// that reaches it, then four with a bit for each decal.
#define g_LocalLightData     SagaTexture27
#define g_LocalLightClusters SagaTexture29
Texture2D<float4>      g_LocalLightData;
Texture3D<uint>        g_LocalLightClusters;
// After the lights, a texel for each light's shadow (first layer of the
// local shadow map or -1, sides, texel size per metre away, one over the
// map's size), then each layer's light view-projection as four columns
// (DiligentLocalLightPass.cpp writes them there).
#define SAGA_LIGHT_SHADOW_TEXEL 384
#define SAGA_LIGHT_MATRIX_TEXEL 512
// After the matrices, five texels for each decal: its world to box rows,
// its colour, and its picture's layer (or -1), roughness, metalness and
// angle fade.
#define SAGA_DECAL_TEXEL 656
#define g_DecalPictures         SagaTexture39
#define g_DecalPictures_sampler SagaTexture39_sampler
Texture2DArray         g_DecalPictures;
SamplerState           g_DecalPictures_sampler;
#define g_LocalShadowMap         SagaTexture31
#define g_LocalShadowMap_sampler SagaTexture31_sampler
Texture2DArray         g_LocalShadowMap;
SamplerComparisonState g_LocalShadowMap_sampler;
// The irradiance volume's probes: for each colour channel, the mean light
// around the probe and how it leans towards each axis (first-order
// spherical harmonics of the cosine-weighted light). Read only when
// g_IrradianceBoxMin.w is set.
#define g_IrradianceRed           SagaTexture33
#define g_IrradianceRed_sampler   SagaTexture33_sampler
#define g_IrradianceGreen         SagaTexture35
#define g_IrradianceGreen_sampler SagaTexture35_sampler
#define g_IrradianceBlue          SagaTexture37
#define g_IrradianceBlue_sampler  SagaTexture37_sampler
Texture3D<float4>      g_IrradianceRed;
SamplerState           g_IrradianceRed_sampler;
Texture3D<float4>      g_IrradianceGreen;
SamplerState           g_IrradianceGreen_sampler;
Texture3D<float4>      g_IrradianceBlue;
SamplerState           g_IrradianceBlue_sampler;

// How much of the sky reaches the opaque surface at `pixel`.
float AmbientVisibility(float2 pixel, float queue)
{
    if (g_LightCounts.z <= 0.0 || queue > 1.5)
        return 1.0;
    int2 texel = int2(pixel * g_LightCounts.z);
    return float(g_AmbientOcclusion.Load(int3(texel, 0))) / 255.0;
}

// How much of the sun reaches the opaque surface at `pixel` past what the
// shadow map is too coarse to see.
float ContactShadow(float2 pixel, float queue)
{
    if (g_LightCounts.w <= 0.0 || queue > 1.5)
        return 1.0;
    int2 texel = int2(pixel * g_LightCounts.w);
    return g_ContactShadow.Load(int3(texel, 0));
}

// The share of the visibility that reaches the reflection, which narrows
// as the surface gets smoother (Lagarde and de Rousiers, "Moving Frostbite
// to Physically Based Rendering", 2014). Full visibility stays exactly 1.
float SpecularOcclusion(float NdotV, float visibility, float roughness)
{
    if (visibility >= 1.0)
        return 1.0;
    return saturate(pow(NdotV + visibility, exp2(-16.0 * roughness - 1.0)) - 1.0 + visibility);
}

// The visibility of `worldPos` in cascade `cascade` of the shadow map, 1
// where the cascade's square does not reach. geomNormal is the interpolated
// vertex normal, not the normal-mapped one: the offset must follow the
// surface that was rendered into the map.
float SampleShadowCascade(int cascade, float3 worldPos, float3 geomNormal, float ndl)
{
    // Normal offset: move the lookup off the surface, most at grazing light
    // where one texel covers the longest stretch of the receiver.
    float3 lookupPos = worldPos + geomNormal * (g_CascadeNormalOffset[cascade] * (1.0 - ndl));

    float4 lightClip = mul(g_CascadeViewProj[cascade], float4(lookupPos, 1.0));
    if (abs(lightClip.w) < 0.00001)
        return 1.0;

    float3 ndc = lightClip.xyz / lightClip.w;
    float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    float receiverDepth = ndc.z - g_CascadeDepthBias[cascade];

    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 ||
        ndc.z < 0.0 || ndc.z > 1.0)
    {
        return 1.0;
    }

    // Each comparison tap is bilinear, so a radius of 1 already blends a
    // 4x4 texel footprint and the edge falls off smoothly.
    float texel = g_ShadowParams.z;
    int radius = int(clamp(g_ShadowParams.w, 0.0, 3.0) + 0.5);
    float visibility = 0.0;
    float taps = 0.0;
    for (int y = -radius; y <= radius; ++y)
    {
        for (int x = -radius; x <= radius; ++x)
        {
            float2 sampleUv = uv + float2(float(x), float(y)) * texel;
            visibility += g_ShadowMap.SampleCmpLevelZero(g_ShadowMap_sampler,
                                                         float3(sampleUv, float(cascade)),
                                                         receiverDepth);
            taps += 1.0;
        }
    }
    return visibility / taps;
}

// Picks the cascade by the view depth of `worldPos` and, in the far share
// of a cascade given by g_ShadowParams.x, blends into the next one so the
// boundary leaves no seam.
float ComputeShadowVisibility(float3 worldPos, float3 geomNormal, float3 toLight)
{
    int count = int(g_CameraForward.w + 0.5);
    if (g_ObjectFlags.y < 0.5 || count < 1)
        return 1.0;

    float ndl = saturate(dot(geomNormal, toLight));
    float viewDepth = dot(worldPos - g_CameraPosition.xyz, g_CameraForward.xyz);

    int cascade = 0;
    while (cascade < count - 1 && viewDepth > g_CascadeSplits[cascade])
        ++cascade;

    float visibility = SampleShadowCascade(cascade, worldPos, geomNormal, ndl);
    if (cascade < count - 1)
    {
        float start = cascade > 0 ? g_CascadeSplits[cascade - 1] : 0.0;
        float end = g_CascadeSplits[cascade];
        float bandStart = end - (end - start) * g_ShadowParams.x;
        if (viewDepth > bandStart)
        {
            float t = saturate((viewDepth - bandStart) / max(end - bandStart, 0.0001));
            float next = SampleShadowCascade(cascade + 1, worldPos, geomNormal, ndl);
            visibility = lerp(visibility, next, t);
        }
    }
    return visibility;
}

bool HasTexture(uint bit)
{
    return (uint(g_ObjectFlags.w + 0.5) & bit) != 0u;
}

bool HasEnvironment()
{
    return g_LightCounts.y > 0.5;
}

float3 SkyIrradiance(float3 dir)
{
    if (HasEnvironment())
        return g_EnvIrradiance.SampleLevel(g_EnvIrradiance_sampler, dir, 0.0).rgb;
    if (g_HemisphereSky.w > 0.5)
    {
        float t = saturate(dir.y * 0.5 + 0.5);
        return lerp(g_HemisphereGround.rgb, g_HemisphereSky.rgb, t) * g_HemisphereGround.w;
    }
    return g_AmbientColor.rgb * g_AmbientColor.w;
}

// Light arriving along `dir` for ambient reflections: the filtered sky when
// there is one. Otherwise the sky when it is drawn, blurred toward the
// ambient irradiance as the surface gets rougher.
float3 SkyReflection(float3 dir, float roughness)
{
    if (HasEnvironment())
    {
        float mip = roughness * (g_LightCounts.y - 1.0);
        return g_EnvSpecular.SampleLevel(g_EnvSpecular_sampler, dir, mip).rgb;
    }
    float3 irradiance = SkyIrradiance(dir);
    if (g_SkyZenith.w < 0.5)
        return irradiance;
    return lerp(SkyGradient(dir), irradiance, roughness * roughness);
}

// How much a point takes from the probe: all of it inside the box, fading
// to none at the blend distance past it.
float ProbeWeight(float3 worldPos)
{
    if (g_ProbeBoxMin.w < 0.5)
        return 0.0;
    float3 outside = max(max(g_ProbeBoxMin.xyz - worldPos, worldPos - g_ProbeBoxMax.xyz), 0.0);
    return 1.0 - saturate(length(outside) / max(g_ProbePosition.w, 0.0001));
}

// The probe's direction for light reflected along `dir` from `worldPos`:
// toward where the ray leaves the box, so near walls show in place
// instead of as if they were infinitely far.
float3 BoxProjectedDirection(float3 worldPos, float3 dir)
{
    float3 p = clamp(worldPos, g_ProbeBoxMin.xyz, g_ProbeBoxMax.xyz);
    float3 safeDir = abs(dir) < 0.00001 ? float3(0.00001, 0.00001, 0.00001) : dir;
    float3 toMax = (g_ProbeBoxMax.xyz - p) / safeDir;
    float3 toMin = (g_ProbeBoxMin.xyz - p) / safeDir;
    float3 exits = max(toMax, toMin);
    float distance = max(min(exits.x, min(exits.y, exits.z)), 0.0);
    return p + dir * distance - g_ProbePosition.xyz;
}

// The light the irradiance volume's probes give a surface at `worldPos`
// facing `dir`, and in `weight` how much of it to take: all of it inside
// the box, fading to none at the blend distance past it. The lookup moves
// off the surface a little so it leans on the probes in front of it.
float3 VolumeIrradiance(float3 worldPos, float3 dir, out float weight)
{
    weight = 0.0;
    if (g_IrradianceBoxMin.w < 0.5)
        return 0.0;
    float3 boxMin = g_IrradianceBoxMin.xyz;
    float3 boxMax = g_IrradianceBoxMax.xyz;
    float3 outside = max(max(boxMin - worldPos, worldPos - boxMax), 0.0);
    weight = 1.0 - saturate(length(outside) / max(g_IrradianceBoxMax.w, 0.0001));
    if (weight <= 0.0)
        return 0.0;
    float3 cells = g_IrradianceGrid.xyz;
    float3 at = saturate((worldPos + dir * g_IrradianceGrid.w - boxMin) / max(boxMax - boxMin, 0.0001));
    float3 uvw = (at * (cells - 1.0) + 0.5) / cells;
    float4 r = g_IrradianceRed.SampleLevel(g_IrradianceRed_sampler, uvw, 0.0);
    float4 g = g_IrradianceGreen.SampleLevel(g_IrradianceGreen_sampler, uvw, 0.0);
    float4 b = g_IrradianceBlue.SampleLevel(g_IrradianceBlue_sampler, uvw, 0.0);
    return max(float3(r.x + dot(r.yzw, dir), g.x + dot(g.yzw, dir), b.x + dot(b.yzw, dir)), 0.0);
}

float3 AmbientIrradiance(float3 worldPos, float3 dir)
{
    float3 sky = SkyIrradiance(dir);
    float weight = ProbeWeight(worldPos);
    if (weight > 0.0)
    {
        float3 probe = g_ProbeIrradiance.SampleLevel(g_ProbeIrradiance_sampler, dir, 0.0).rgb;
        sky = lerp(sky, probe, weight);
    }
    float volumeWeight;
    float3 volume = VolumeIrradiance(worldPos, dir, volumeWeight);
    return volumeWeight > 0.0 ? lerp(sky, volume, volumeWeight) : sky;
}

float3 AmbientReflection(float3 worldPos, float3 dir, float roughness)
{
    float3 sky = SkyReflection(dir, roughness);
    float weight = ProbeWeight(worldPos);
    if (weight <= 0.0)
        return sky;
    float mip = roughness * (g_ProbeBoxMax.w - 1.0);
    float3 probe = g_ProbeSpecular.SampleLevel(g_ProbeSpecular_sampler,
                                               BoxProjectedDirection(worldPos, dir), mip).rgb;
    return lerp(sky, probe, weight);
}
)"
R"(
// Karis' analytic fit of the split-sum BRDF term ("Physically Based Shading
// on Mobile", 2014): how much of the prefiltered light a surface reflects,
// without a lookup texture.
float3 EnvBRDFApprox(float3 F0, float roughness, float NdotV)
{
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    float2 AB = float2(-1.04, 1.04) * a004 + r.zw;
    return F0 * AB.x + AB.y;
}

// Local light `index`'s light at `worldPos`, coming from `toLight`.
float3 LocalLightRadiance(int index, float3 worldPos, out float3 toLight)
{
    float4 positionRange = g_LocalLightData.Load(int3(index * 3, 0, 0));
    float4 colorOuter = g_LocalLightData.Load(int3(index * 3 + 1, 0, 0));
    float4 directionInner = g_LocalLightData.Load(int3(index * 3 + 2, 0, 0));
    float3 delta = positionRange.xyz - worldPos;
    float  distSq = max(dot(delta, delta), 0.0001);
    float  dist = sqrt(distSq);
    toLight = delta / dist;

    float range = max(positionRange.w, 0.001);
    float ratio = dist / range;
    float window = saturate(1.0 - ratio * ratio * ratio * ratio);
    float atten = window * window / (distSq + 1.0);

    // A point light marks its outer cone with -2.
    if (colorOuter.w > -1.5)
    {
        float cosAngle = dot(-toLight, directionInner.xyz);
        float inner = directionInner.w;
        float outer = min(colorOuter.w, inner - 0.0001);
        atten *= saturate((cosAngle - outer) / (inner - outer));
    }
    return colorOuter.rgb * atten;
}

// The cluster `pixel` at `worldPos` falls in.
uint3 LocalLightCluster(float2 pixel, float3 worldPos)
{
    float viewDepth = mul(g_ViewProj, float4(worldPos, 1.0)).w;
    float slice = floor(log(max(viewDepth, g_ClusterDepth.x) / g_ClusterDepth.x) * g_ClusterDepth.y);
    float2 tile = floor(pixel / g_ClusterDepth.zw * g_ClusterGrid.xy);
    return uint3(clamp(tile, 0.0, g_ClusterGrid.xy - 1.0), clamp(slice, 0.0, g_ClusterGrid.z - 1.0));
}

// Lays decal `index` over the surface at `worldPos` when it is inside the
// decal's box: its colour over `albedo`, and its roughness and metalness,
// where it sets them, kept as how much of the surface's own is left (x) and
// what the decals add (y), since the surface works them out later.
void ApplyDecal(int index, float3 worldPos, float3 dpdx, float3 dpdy, float3 geomNormal,
                inout float3 albedo, inout float2 roughness, inout float2 metallic)
{
    int texel = SAGA_DECAL_TEXEL + index * 5;
    float4 row0 = g_LocalLightData.Load(int3(texel, 0, 0));
    float4 row1 = g_LocalLightData.Load(int3(texel + 1, 0, 0));
    float4 row2 = g_LocalLightData.Load(int3(texel + 2, 0, 0));
    float4 at = float4(worldPos, 1.0);
    float3 local = float3(dot(row0, at), dot(row1, at), dot(row2, at));
    if (any(abs(local) > 0.5))
        return;
    float4 color = g_LocalLightData.Load(int3(texel + 3, 0, 0));
    float4 look = g_LocalLightData.Load(int3(texel + 4, 0, 0));
    // The box's z row points along its z axis; the decal is cast against it.
    float facing = dot(geomNormal, normalize(row2.xyz));
    float weight = color.a * smoothstep(look.w, look.w + 0.2, facing);
    float3 tint = color.rgb;
    if (look.x > -0.5)
    {
        float2 uv = float2(local.x + 0.5, 0.5 - local.y);
        float2 du = float2(dot(row0.xyz, dpdx), -dot(row1.xyz, dpdx));
        float2 dv = float2(dot(row0.xyz, dpdy), -dot(row1.xyz, dpdy));
        float4 picture = g_DecalPictures.SampleGrad(g_DecalPictures_sampler, float3(uv, look.x), du, dv);
        tint *= picture.rgb;
        weight *= picture.a;
    }
    if (weight <= 0.0)
        return;
    albedo = lerp(albedo, tint, weight);
    if (look.y >= 0.0)
        roughness = float2(roughness.x * (1.0 - weight), roughness.y * (1.0 - weight) + look.y * weight);
    if (look.z >= 0.0)
        metallic = float2(metallic.x * (1.0 - weight), metallic.y * (1.0 - weight) + look.z * weight);
}

// How much of local light `index` at `lightPos` reaches `worldPos` past
// what its layers of the local shadow map saw, 1 for a light without them.
// A point light's side is the largest axis of the way from the light.
float LocalLightShadow(int index, float3 lightPos, float3 worldPos, float3 geomNormal,
                       float3 toLight, float dist)
{
    float4 shadow = g_LocalLightData.Load(int3(SAGA_LIGHT_SHADOW_TEXEL + index, 0, 0));
    if (shadow.x < -0.5)
        return 1.0;
    int layer = int(shadow.x + 0.5);
    if (shadow.y > 1.5)
    {
        float3 away = worldPos - lightPos;
        float3 size = abs(away);
        if (size.x >= size.y && size.x >= size.z)
            layer += away.x >= 0.0 ? 0 : 1;
        else if (size.y >= size.z)
            layer += away.y >= 0.0 ? 2 : 3;
        else
            layer += away.z >= 0.0 ? 4 : 5;
    }

    // One texel of the layer covers more of the receiver farther from the
    // light: the lookup moves off the surface by about that much, most at
    // grazing light, and towards the light.
    float texelSize = dist * shadow.z;
    float ndl = saturate(dot(geomNormal, toLight));
    float3 lookupPos = worldPos + geomNormal * (texelSize * 1.5 * (1.0 - ndl)) + toLight * texelSize;

    int column = SAGA_LIGHT_MATRIX_TEXEL + layer * 4;
    float4 lightClip = g_LocalLightData.Load(int3(column, 0, 0)) * lookupPos.x +
                       g_LocalLightData.Load(int3(column + 1, 0, 0)) * lookupPos.y +
                       g_LocalLightData.Load(int3(column + 2, 0, 0)) * lookupPos.z +
                       g_LocalLightData.Load(int3(column + 3, 0, 0));
    if (lightClip.w <= 0.00001)
        return 1.0;
    float3 ndc = lightClip.xyz / lightClip.w;
    float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 || ndc.z < 0.0 || ndc.z > 1.0)
        return 1.0;

    // A 3x3 of bilinear comparisons, as for the sun at radius 1.
    float visibility = 0.0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            float2 sampleUv = uv + float2(float(x), float(y)) * shadow.w;
            visibility += g_LocalShadowMap.SampleCmpLevelZero(g_LocalShadowMap_sampler,
                                                              float3(sampleUv, float(layer)),
                                                              ndc.z);
        }
    }
    return visibility / 9.0;
}

// GGX / Smith / Schlick. Light intensity follows the Lambert convention of
// this renderer (intensity 1 on a white surface facing the light gives 1),
// so the specular lobe is scaled by PI to match.
float3 SpecularGGX(float3 N, float3 V, float3 L, float3 F0, float roughness, out float3 F)
{
    float3 H = normalize(V + L);
    float NdotL = saturate(dot(N, L));
    float NdotV = max(dot(N, V), 0.0001);
    float NdotH = saturate(dot(N, H));
    float VdotH = saturate(dot(V, H));

    float a  = max(roughness * roughness, 0.002);
    float a2 = a * a;
    float d  = NdotH * NdotH * (a2 - 1.0) + 1.0;
    float D  = a2 / (SAGA_PI * d * d);

    float k  = (roughness + 1.0) * (roughness + 1.0) / 8.0;
    float G  = (NdotV / (NdotV * (1.0 - k) + k)) * (NdotL / (NdotL * (1.0 - k) + k));

    F = F0 + (1.0 - F0) * pow(1.0 - VdotH, 5.0);
    return (D * G * F) / max(4.0 * NdotV * NdotL, 0.0001) * SAGA_PI;
}

// Light `radiance` (without the cosine) from `L` lights a surface that
// gave `under`; the clear coat on top, on the mesh's own normal, reflects
// its share and lets the rest through.
float3 UnderCoat(float3 under, float3 geomNormal, float3 V, float3 L, float3 radiance)
{
    if (g_ClearCoat.x <= 0.0)
        return under;
    float3 F;
    float3 coat = SpecularGGX(geomNormal, V, L, 0.04, max(g_ClearCoat.y, 0.04), F);
    return under * (1.0 - g_ClearCoat.x * F.x) +
           g_ClearCoat.x * coat * radiance * saturate(dot(geomNormal, L));
}
)"
R"(
// What local light `index` adds to a surface; with `shadowed`, past the
// casters between them.
float3 LocalLightShading(int index, float3 worldPos, float3 geomNormal, float3 N, float3 V,
                         float3 F0, float roughness, float3 diffuseColor, bool pbr, bool shadowed)
{
    float3 L;
    float3 light = LocalLightRadiance(index, worldPos, L);
    float3 radiance = light * saturate(dot(N, L));
    bool coated = pbr && g_ClearCoat.x > 0.0;
    if (all(radiance <= 0.0) && !coated)
        return 0.0;
    if (shadowed && any(light > 0.0))
    {
        float3 lightPos = g_LocalLightData.Load(int3(index * 3, 0, 0)).xyz;
        float visibility = LocalLightShadow(index, lightPos, worldPos, geomNormal, L,
                                            length(lightPos - worldPos));
        radiance *= visibility;
        light *= visibility;
        if (all(light <= 0.0))
            return 0.0;
    }
    if (!pbr)
        return diffuseColor * radiance;
    float3 F;
    float3 spec = SpecularGGX(N, V, L, F0, roughness, F);
    return UnderCoat((diffuseColor * (1.0 - F) + spec) * radiance, geomNormal, V, L, light);
}

#if defined(SAGA_REFLECTION_INPUTS) || defined(SAGA_MOTION_VECTORS)
#define SAGA_SCENE_TARGETS 1
#endif

#ifdef SAGA_SCENE_TARGETS
// What screen-space reflections read besides the colour: the surface's
// normal and roughness, how much ambient reflection it shows (fog and
// occlusion included), and that reflection, so it can be swapped for what
// the screen shows. Surfaces without PBR shading reflect nothing here.
// After them, how far the surface moved on screen since the last frame,
// for temporal anti-aliasing.
struct ScenePSOutput
{
    float4 Color             : SV_Target0;
#ifdef SAGA_REFLECTION_INPUTS
    float4 NormalRoughness   : SV_Target1;
    float4 ReflectionWeight  : SV_Target2;
    float4 AmbientReflection : SV_Target3;
#ifdef SAGA_MOTION_VECTORS
    float4 Velocity          : SV_Target4;
#endif
#elif defined(SAGA_MOTION_VECTORS)
    float4 Velocity          : SV_Target1;
#endif
};

ScenePSOutput main(in ScenePSInput PSIn)
#else
float4 main(in ScenePSInput PSIn) : SV_Target
#endif
{
#ifdef SAGA_SCENE_TARGETS
    ScenePSOutput Out;
#endif
#ifdef SAGA_MOTION_VECTORS
    // In UV, from where the surface was to where it is.
    float2 current = PSIn.CurrentClip.xy / PSIn.CurrentClip.w;
    float2 previous = PSIn.PreviousClip.xy / PSIn.PreviousClip.w;
    // z marks a drawn pixel; w is its view depth last frame, for the
    // resolve to see what it covered then.
    Out.Velocity = float4((current - previous) * float2(0.5, -0.5), 1.0, PSIn.PreviousClip.w);
#endif
#ifdef SAGA_REFLECTION_INPUTS
    Out.NormalRoughness = float4(0.0, 0.0, 0.0, 1.0);
    Out.ReflectionWeight = float4(0.0, 0.0, 0.0, 0.0);
    Out.AmbientReflection = float4(0.0, 0.0, 0.0, 0.0);
#endif
    float4 texColor = g_Albedo.Sample(g_Albedo_sampler, PSIn.UV) * g_BaseColor;

    float queue = g_ObjectFlags.z;
    if (queue > 0.5 && queue < 1.5)
        clip(texColor.a - g_Material.w);

    // The decals change the surface before it is lit, in their order: a
    // cluster's bits go from the first decal to the last.
    float2 decalRoughness = float2(1.0, 0.0);
    float2 decalMetallic = float2(1.0, 0.0);
    float3 dpdx = ddx(PSIn.WorldPos);
    float3 dpdy = ddy(PSIn.WorldPos);
    if (HasTexture(16u) && g_Decals.x > 0.5)
    {
        float3 geomNormal = normalize(PSIn.Normal);
        float3 surface = texColor.rgb;
        if (g_ClusterGrid.w > 0.5)
        {
            uint3 cluster = LocalLightCluster(PSIn.Pos.xy, PSIn.WorldPos);
            [loop]
            for (uint word = 0; word < 4; ++word)
            {
                uint bits = g_LocalLightClusters.Load(int4(cluster.xy, cluster.z * 8 + 4 + word, 0));
                [loop]
                while (bits != 0)
                {
                    uint bit = firstbitlow(bits);
                    bits &= bits - 1;
                    ApplyDecal(int(word * 32 + bit), PSIn.WorldPos, dpdx, dpdy, geomNormal,
                               surface, decalRoughness, decalMetallic);
                }
            }
        }
        else
        {
            int decalCount = (int)g_Decals.x;
            for (int i = 0; i < decalCount; ++i)
                ApplyDecal(i, PSIn.WorldPos, dpdx, dpdy, geomNormal, surface, decalRoughness,
                           decalMetallic);
        }
        texColor.rgb = surface;
    }

    float  shadingModel = g_ObjectFlags.x;
    float3 emissive = g_Emissive.rgb;
    if (HasTexture(4u))
        emissive *= g_EmissiveMap.Sample(g_EmissiveMap_sampler, PSIn.UV).rgb;

    float3 color;
    if (shadingModel < 0.5)
    {
        color = texColor.rgb + emissive;
    }
    else
    {
        float3 N = normalize(PSIn.Normal);
        float3 geomN = N;
        if (shadingModel > 1.5 && HasTexture(1u))
        {
            float3 T = PSIn.Tangent.xyz - N * dot(N, PSIn.Tangent.xyz);
            float  tLenSq = dot(T, T);
            if (tLenSq > 0.000001)
            {
                T = T * rsqrt(tLenSq);
                float3 B = cross(N, T) * PSIn.Tangent.w;
                float3 nTex = g_NormalMap.Sample(g_NormalMap_sampler, PSIn.UV).xyz * 2.0 - 1.0;
                nTex.xy *= g_Material.z;
                N = normalize(nTex.x * T + nTex.y * B + max(nTex.z, 0.0001) * N);
            }
        }

        float metallic = 0.0;
        float roughness = 1.0;
        float occlusion = 1.0;
        if (shadingModel > 1.5)
        {
            metallic  = g_Material.x;
            roughness = g_Material.y;
            if (HasTexture(2u))
            {
                float3 mra = g_MRAMap.Sample(g_MRAMap_sampler, PSIn.UV).rgb;
                metallic  *= mra.r;
                roughness *= mra.g;
                occlusion  = mra.b;
            }
            metallic  = metallic * decalMetallic.x + decalMetallic.y;
            roughness = roughness * decalRoughness.x + decalRoughness.y;
            metallic  = saturate(metallic);
            roughness = clamp(roughness, 0.04, 1.0);
        }

        bool   pbr = shadingModel > 1.5;
        float3 V = normalize(g_CameraPosition.xyz - PSIn.WorldPos);
        float3 albedo = texColor.rgb;
        float3 diffuseColor = pbr ? albedo * (1.0 - metallic) : albedo;
        float3 F0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);

        // Ambient occlusion darkens only the light from the sky, never
        // the sun or the local lights.
        float ambientVisibility = AmbientVisibility(PSIn.Pos.xy, queue);
        color = diffuseColor * AmbientIrradiance(PSIn.WorldPos, N) * (occlusion * ambientVisibility);
        if (pbr)
        {
            float NdotV = saturate(dot(N, V));
            float3 R = reflect(-V, N);
            float specularVisibility = SpecularOcclusion(NdotV, ambientVisibility, roughness);
            color += EnvBRDFApprox(F0, roughness, NdotV) *
                     AmbientReflection(PSIn.WorldPos, R, roughness) * (occlusion * specularVisibility);
#ifdef SAGA_REFLECTION_INPUTS
            Out.NormalRoughness = float4(N, roughness);
            Out.ReflectionWeight.rgb = EnvBRDFApprox(F0, roughness, NdotV) *
                                       (occlusion * specularVisibility) *
                                       FogVisibility(PSIn.WorldPos);
            Out.AmbientReflection.rgb = AmbientReflection(PSIn.WorldPos, R, roughness);
#endif
            // The clear coat reflects the sky and the probes on the mesh's
            // own normal and passes the rest of their light to the surface
            // under it. Screen-space reflections then trace the coat's
            // reflection, and the surface under it keeps its probes'.
            if (g_ClearCoat.x > 0.0)
            {
                float coatRoughness = max(g_ClearCoat.y, 0.04);
                float coatNdotV = saturate(dot(geomN, V));
                float coatF = 0.04 + 0.96 * pow(1.0 - coatNdotV, 5.0);
                float3 coatR = reflect(-V, geomN);
                float coatVisibility = SpecularOcclusion(coatNdotV, ambientVisibility, coatRoughness);
                float3 coatWeight = g_ClearCoat.x * EnvBRDFApprox(0.04, coatRoughness, coatNdotV) *
                                    (occlusion * coatVisibility);
                float3 coatReflection = AmbientReflection(PSIn.WorldPos, coatR, coatRoughness);
                color = color * (1.0 - g_ClearCoat.x * coatF) + coatWeight * coatReflection;
#ifdef SAGA_REFLECTION_INPUTS
                Out.NormalRoughness = float4(geomN, coatRoughness);
                Out.ReflectionWeight.rgb = coatWeight * FogVisibility(PSIn.WorldPos);
                Out.AmbientReflection.rgb = coatReflection;
#endif
            }
        }
#ifdef SAGA_REFLECTION_INPUTS
        else
        {
            Out.NormalRoughness = float4(N, 1.0);
        }
#endif

        if (g_LightDirection.w > 0.5)
        {
            float3 L = normalize(-g_LightDirection.xyz);
            float  ndl = saturate(dot(N, L));
            float  visibility = ComputeShadowVisibility(PSIn.WorldPos, geomN, L);
            if (g_ObjectFlags.y > 0.5)
                visibility = min(visibility, ContactShadow(PSIn.Pos.xy, queue));
            float3 radiance = g_LightColor.rgb * g_LightColor.w * ndl * visibility;
            float3 light = g_LightColor.rgb * g_LightColor.w * visibility;
            if (pbr)
            {
                float3 F;
                float3 spec = SpecularGGX(N, V, L, F0, roughness, F);
                color += UnderCoat((diffuseColor * (1.0 - F) + spec) * radiance, geomN, V, L, light);
            }
            else
            {
                color += diffuseColor * radiance;
            }
        }

        // Only the lights of the pixel's cluster, when the clusters were
        // made for this view; otherwise every light.
        bool localShadows = HasTexture(8u);
        if (g_ClusterGrid.w > 0.5)
        {
            uint3 cluster = LocalLightCluster(PSIn.Pos.xy, PSIn.WorldPos);
            [loop]
            for (uint word = 0; word < 4; ++word)
            {
                uint bits = g_LocalLightClusters.Load(int4(cluster.xy, cluster.z * 8 + word, 0));
                [loop]
                while (bits != 0)
                {
                    uint bit = firstbitlow(bits);
                    bits &= bits - 1;
                    color += LocalLightShading(int(word * 32 + bit), PSIn.WorldPos, geomN, N, V,
                                               F0, roughness, diffuseColor, pbr, localShadows);
                }
            }
        }
        else
        {
            int lightCount = (int)g_LightCounts.x;
            for (int i = 0; i < lightCount; ++i)
                color += LocalLightShading(i, PSIn.WorldPos, geomN, N, V, F0, roughness,
                                           diffuseColor, pbr, localShadows);
        }

        color += emissive;
    }

    color = ApplyFog(color, PSIn.WorldPos);

    float alpha = texColor.a;
    if (g_PostParams.z > 0.5 && queue < 1.5)
        alpha = 1.0;
#ifdef SAGA_SCENE_TARGETS
    Out.Color = float4(color, alpha);
    return Out;
#else
    return float4(color, alpha);
#endif
}
)";

// ─── Full-screen triangle ───────────────────────────────────────────

static constexpr char kFullscreenVS[] = R"(
struct FullscreenOutput
{
    float4 Pos : SV_POSITION;
    float2 UV  : TEXCOORD0;
};

void main(in uint vertexId : SV_VertexID, out FullscreenOutput Out)
{
    float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
    Out.UV  = uv;
    // z = 1 puts the triangle on the far plane, so the sky only fills
    // pixels no geometry wrote (depth test LessEqual).
    Out.Pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 1.0, 1.0);
}
)";

// ─── Procedural sky ─────────────────────────────────────────────────

static constexpr char kSkyPSBody[] = R"(
struct FullscreenOutput
{
    float4 Pos : SV_POSITION;
    float2 UV  : TEXCOORD0;
};

float4 main(in FullscreenOutput In) : SV_Target
{
    float2 ndc = float2(In.UV.x * 2.0 - 1.0, 1.0 - In.UV.y * 2.0);
    float4 farPoint = mul(g_InvViewProj, float4(ndc, 0.5, 1.0));
    float3 dir = normalize(farPoint.xyz / farPoint.w - g_CameraPosition.xyz);

    float3 color = SkyGradient(dir);

    if (g_LightDirection.w > 0.5)
    {
        float3 toSun = normalize(-g_LightDirection.xyz);
        float  cosAngle = dot(dir, toSun);
        float  diskCos = g_SkyHorizon.w;
        float  edge = (1.0 - diskCos) * 0.25;
        float  disk = smoothstep(diskCos - edge, diskCos + edge, cosAngle);
        float3 sun = g_LightColor.rgb * g_LightColor.w;
        color += sun * disk * g_SkyGround.w * step(-0.02, dir.y) + SunGlow(dir, toSun, sun);
    }

    if (g_FogColor.w > 0.5)
        color = lerp(color, g_FogColor.rgb, HorizonFogAmount(dir, g_FogParams2.x));
    // The volumetric fog's grid lies in front of the sky.
    if (VolumetricFogOn())
    {
        float4 fog = VolumetricFogAt(g_CameraPosition.xyz +
                                     dir * (g_FogParams2.y / max(dot(dir, g_CameraForward.xyz), 0.001)));
        color = color * fog.a + fog.rgb;
    }

    return float4(color, 1.0);
}
)";

// ─── Tone mapping ───────────────────────────────────────────────────

// Runs on the graphics adapter, so its bindings follow SagaGraphics names:
// texture slots 0, 3 and 6 with their samplers in the next slot, slot 5
// without one, inline constants in slot 2.
static constexpr char kToneMapPS[] = R"(
cbuffer SagaConstants2
{
    float4 g_Post;    // x exposure, y tone mapper (1 ACES, 2 AgX), z premultiply, w auto
    float4 g_Bloom;   // x intensity (0 off), y 1 / levels summed into the bloom
    float4 g_Grade;   // x grading on, y saturation, z contrast, w look table intensity (0 off)
    float4 g_Balance[3]; // rows of the white balance matrix
    float4 g_Slope;
    float4 g_Offset;
    float4 g_Power;
    float4 g_Lens;    // x vignette, y grain, z chromatic aberration, w width / height
    float4 g_Grain;   // x this frame's grain seed
};

Texture2D    SagaTexture0;
SamplerState SagaTexture0_sampler;
// The bloom, the sum of every level; dividing by their count keeps an even
// image as bright as it was.
Texture2D    SagaTexture3;
SamplerState SagaTexture3_sampler;
// The log2 luminance auto exposure adapted to; read only when g_Post.w is set.
Texture2D<float> SagaTexture5;
// The look table, N squares of N x N side by side; read only when g_Grade.w
// is set.
Texture2D    SagaTexture6;
SamplerState SagaTexture6_sampler;

struct FullscreenOutput
{
    float4 Pos : SV_POSITION;
    float2 UV  : TEXCOORD0;
};

float3 ToneMapAces(float3 color)
{
    // Stephen Hill's fit of the ACES reference and output transforms: the
    // input matrix moves sRGB into the ACES working space, the rational fit
    // stands in for RRT + ODT, and the output matrix returns to sRGB. It
    // keeps mid-grey near 0.18 and rolls bright colours towards white.
    const float3x3 toAces = float3x3(
        0.59719, 0.35458, 0.04823,
        0.07600, 0.90834, 0.01566,
        0.02840, 0.13383, 0.83777);
    const float3x3 fromAces = float3x3(
        1.60475, -0.53108, -0.07367,
        -0.10208, 1.10813, -0.00605,
        -0.00327, -0.07276, 1.07602);
    float3 v = mul(toAces, color);
    v = (v * (v + 0.0245786) - 0.000090537) / (v * (0.983729 * v + 0.4329510) + 0.238081);
    return saturate(mul(fromAces, v));
}

float3 AgxContrast(float3 x)
{
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 -
           6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}

float3 ToneMapAgx(float3 color)
{
    const float3x3 inset = float3x3(
        0.842479062253094, 0.0423282422610123, 0.0423756549057051,
        0.0784335999999992, 0.878468636469772, 0.0784336,
        0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    const float3x3 outset = float3x3(
        1.19687900512017, -0.0528968517574562, -0.0529716355144438,
        -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
        -0.0990297440797205, -0.0989611768448433, 1.15107367264116);
    const float minEv = -12.47393;
    const float maxEv = 4.026069;

    float3 v = mul(max(color, 1e-10), inset);
    v = clamp(log2(v), minEv, maxEv);
    v = (v - minEv) / (maxEv - minEv);
    v = AgxContrast(v);
    v = mul(v, outset);
    return pow(max(v, 0.0), 2.2);
}

// White balance, saturation and contrast around middle grey, then the ASC
// CDL's slope, offset and power per channel.
float3 Grade(float3 color)
{
    color = float3(dot(g_Balance[0].xyz, color),
                   dot(g_Balance[1].xyz, color),
                   dot(g_Balance[2].xyz, color));
    float luma = dot(color, float3(0.2126, 0.7152, 0.0722));
    color = max(lerp(luma.xxx, color, g_Grade.y), 0.0);
    color = 0.18 * pow(color / 0.18 + 1e-10, g_Grade.z);
    return pow(max(color * g_Slope.rgb + g_Offset.rgb, 0.0), g_Power.rgb);
}

float3 ToDisplay(float3 c)
{
    float3 curve = 1.055 * pow(max(c, 0.0031308), 1.0 / 2.4) - 0.055;
    return lerp(curve, c * 12.92, step(c, 0.0031308));
}

float3 FromDisplay(float3 c)
{
    float3 curve = pow((max(c, 0.04045) + 0.055) / 1.055, 2.4);
    return lerp(curve, c / 12.92, step(c, 0.04045));
}

// Looks the display colour up in the look table, bilinear inside a square
// and linear between the two nearest squares.
float3 LookUp(float3 color)
{
    float width;
    float size;
    SagaTexture6.GetDimensions(width, size);
    float3 cell = saturate(ToDisplay(saturate(color))) * (size - 1.0);
    float blue = floor(cell.b);
    float2 texel = (cell.rg + 0.5) / float2(size * size, size);
    float2 square = float2(1.0 / size, 0.0);
    float3 low = SagaTexture6.SampleLevel(SagaTexture6_sampler, texel + square * blue, 0).rgb;
    float3 high = SagaTexture6.SampleLevel(
        SagaTexture6_sampler, texel + square * min(blue + 1.0, size - 1.0), 0).rgb;
    float3 graded = FromDisplay(saturate(lerp(low, high, cell.b - blue)));
    return lerp(color, graded, g_Grade.w);
}

// Where `uv` lies from the centre of the image, 1 at its corners.
float FromCentre(float2 uv)
{
    float2 aspect = float2(g_Lens.w, 1.0);
    return length((uv - 0.5) * aspect) / length(0.5 * aspect);
}

// A value in [0, 1) that looks random for each pixel and seed.
float Hash(float2 pixel, float seed)
{
    float3 p = frac(float3(pixel.xyx + seed) * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return frac((p.x + p.y) * p.z);
}

float4 main(in FullscreenOutput In) : SV_Target
{
    float4 hdr = SagaTexture0.SampleLevel(SagaTexture0_sampler, In.UV, 0);
    // Chromatic aberration: red is read nearer the centre, so it spreads
    // outwards, and blue further out, so it draws inwards.
    if (g_Lens.z > 0.0)
    {
        float2 offset = In.UV - 0.5;
        hdr.r = SagaTexture0.SampleLevel(SagaTexture0_sampler, 0.5 + offset * (1.0 - g_Lens.z), 0).r;
        hdr.b = SagaTexture0.SampleLevel(SagaTexture0_sampler, 0.5 + offset * (1.0 + g_Lens.z), 0).b;
    }
    float3 light = max(hdr.rgb, 0.0);
    if (g_Bloom.x > 0.0)
    {
        float3 bloom = SagaTexture3.SampleLevel(SagaTexture3_sampler, In.UV, 0).rgb * g_Bloom.y;
        light = lerp(light, bloom, g_Bloom.x);
    }
    float exposure = g_Post.x;
    if (g_Post.w > 0.5)
        exposure *= exp2(-SagaTexture5.Load(int3(0, 0, 0)));
    // The vignette falls off as the cosine of the angle to the fourth.
    if (g_Lens.x > 0.0)
    {
        float r = FromCentre(In.UV);
        exposure *= lerp(1.0, 1.0 / ((1.0 + r * r) * (1.0 + r * r)), g_Lens.x);
    }
    float3 color = light * exposure;
    if (g_Grade.x > 0.5)
        color = Grade(color);
    if (g_Post.y > 1.5)
        color = ToneMapAgx(color);
    else if (g_Post.y > 0.5)
        color = ToneMapAces(color);
    if (g_Grade.w > 0.0)
        color = LookUp(color);
    // Grain: the sum of two hashes, -1 to 1 and 0 on average, scales the
    // light of each pixel.
    if (g_Lens.y > 0.0)
    {
        float noise = Hash(In.Pos.xy, g_Grain.x) + Hash(In.Pos.yx + 17.0, g_Grain.x) - 1.0;
        color = saturate(color * (1.0 + 0.2 * g_Lens.y * noise));
    }
    // SMAA's input is premultiplied, so edge pixels blend without fringes.
    if (g_Post.z > 0.5)
        color *= saturate(hdr.a);
    return float4(color, hdr.a);
}
)";
