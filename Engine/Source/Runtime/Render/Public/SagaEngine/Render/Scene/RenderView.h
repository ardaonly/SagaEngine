// SPDX-License-Identifier: MPL-2.0
/// @file RenderView.h
/// @brief Per-camera cull + LOD output consumed by the backend submission layer.
///
/// Layer  : SagaEngine / Render / Scene
/// Purpose: One RenderView per camera per frame. The culling pipeline writes
///          into it; the backend (Diligent, later) reads it to produce GPU
///          draw calls. This is the backend-agnostic draw list.
///
/// Design rules:
///   - One draw item per visible (entity, LOD) pair.
///   - The view owns no GPU state. Mesh / material handles carried here
///     are resolved by the backend at submit time.
///   - Items are not sorted by the culler; a separate sort pass (by
///     material, depth, or whatever the backend prefers) runs before
///     submission. Keeping that out of the view lets different backends
///     pick different sort strategies without changing the cull code.

#pragma once

#include "SagaEngine/Math/Mat4.h"
#include "SagaEngine/Math/Vec3.h"
#include "SagaEngine/Render/World/RenderEntity.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace SagaEngine::DebugDraw { struct Frame; }
namespace SagaEngine::Render::Backend { struct DebugFont; }

namespace SagaEngine::Render
{
enum class TextureHandle : std::uint32_t;
} // namespace SagaEngine::Render

namespace SagaEngine::Render::Scene
{

// ─── Lighting ─────────────────────────────────────────────────────────

/// Direction is the world-space direction light rays travel. Shaders use
/// -direction as the vector from a surface point toward the light.
struct DirectionalLightData
{
    ::SagaEngine::Math::Vec3 direction{0.0f, -1.0f, 0.0f};
    ::SagaEngine::Math::Vec3 color{1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
};

struct AmbientLightData
{
    ::SagaEngine::Math::Vec3 color{1.0f, 1.0f, 1.0f};
    float intensity = 0.0f;
};

enum class LocalLightType : std::uint8_t
{
    Point = 0,
    Spot  = 1,
};

/// Point or spot light. Spot lights shine along `direction`; the cone
/// fades from `innerConeCos` (full) to `outerConeCos` (zero). A light that
/// casts shadows takes one layer of the local shadow map as a spot light
/// and six as a point light, while the view's shadows are on.
struct LocalLightData
{
    LocalLightType           type = LocalLightType::Point;
    ::SagaEngine::Math::Vec3 position{0.0f, 0.0f, 0.0f};
    ::SagaEngine::Math::Vec3 direction{0.0f, -1.0f, 0.0f};
    ::SagaEngine::Math::Vec3 color{1.0f, 1.0f, 1.0f};
    float intensity    = 1.0f;
    float range        = 10.0f;
    float innerConeCos = 0.9f;
    float outerConeCos = 0.8f;
    bool castsShadows = false;
};

/// Per-view upper bound. Extra lights are dropped, nearest to the camera kept.
inline constexpr std::size_t kMaxLocalLightsPerView = 128;

struct RenderLightingData
{
    bool directionalEnabled = false;
    bool shadowsEnabled = false;
    /// Local lights that cast shadows do so even while shadowsEnabled is off,
    /// as in a cave or under a sun that casts none.
    bool localShadowsEnabled = false;
    DirectionalLightData directional{};
    AmbientLightData ambient{};
    std::vector<LocalLightData> localLights;
};

// ─── Environment ──────────────────────────────────────────────────────

/// Procedural gradient sky drawn behind all geometry. The sun disk follows
/// the directional light when one is enabled.
struct SkyData
{
    bool enabled = false;
    ::SagaEngine::Math::Vec3 zenithColor{0.18f, 0.36f, 0.72f};
    ::SagaEngine::Math::Vec3 horizonColor{0.62f, 0.74f, 0.88f};
    ::SagaEngine::Math::Vec3 groundColor{0.24f, 0.22f, 0.20f};
    float sunDiskSize      = 0.9995f;  ///< cos of the disk's angular radius.
    float sunDiskIntensity = 8.0f;
};

/// Exponential height fog applied to every lit and unlit surface.
struct FogData
{
    bool enabled = false;
    ::SagaEngine::Math::Vec3 color{0.62f, 0.70f, 0.80f};
    float density       = 0.015f;  ///< Extinction per metre at baseHeight.
    float heightFalloff = 0.08f;   ///< Density halves roughly every 1/falloff m.
    float baseHeight    = 0.0f;
    float startDistance = 0.0f;
    float maxOpacity    = 1.0f;
    /// How much more light volumetric fog sends on along the sun's way than
    /// back, from 0 (as much every way) to 0.9; looking towards the sun the
    /// fog glows. The height fog worked out per pixel ignores it.
    float anisotropy = 0.6f;
};

/// Sky/ground ambient: surfaces facing up receive skyColor, down groundColor.
/// When disabled, RenderLightingData::ambient is used as a flat term.
struct HemisphereAmbientData
{
    bool enabled = false;
    ::SagaEngine::Math::Vec3 skyColor{0.55f, 0.65f, 0.80f};
    ::SagaEngine::Math::Vec3 groundColor{0.22f, 0.20f, 0.18f};
    float intensity = 0.35f;
};

enum class ToneMapper : std::uint8_t
{
    None = 0,  ///< Scene renders straight to the back buffer (LDR).
    Aces = 1,  ///< Fitted ACES filmic curve.
    AgX  = 2,  ///< AgX base curve; softer, keeps saturated colours.
};

/// How the frame's brightness is set before tone mapping.
enum class ExposureMode : std::uint8_t
{
    Manual = 0, ///< PostProcessData::exposure multiplies the light.
    Auto   = 1, ///< Measured from the scene each frame and eased towards it.
};

/// Depth of field: what lies nearer or farther than `focusDistance` blurs
/// as a lens at `fStop` blurs it, more the wider the aperture (the smaller
/// the f-number) and the longer the lens. The focal length is taken from
/// the camera's field of view on a 36 mm sensor unless `focalLengthMm`
/// gives one. Like bloom it needs a tone mapper; the quality's depth of
/// field group sets its cost and the widest blur.
struct DepthOfFieldData
{
    bool enabled = false;
    float focusDistance = 10.0f; ///< Metres from the camera.
    float fStop = 2.8f;
    float focalLengthMm = 0.0f; ///< 0: from the camera's field of view.
};

/// Motion blur: what moves on screen between two frames blurs along its
/// path, as a camera whose shutter stays open for `shutter` of the frame
/// blurs it (0.5, a 180 degree shutter, is the film look). The camera's own
/// turns and moves blur the whole frame. Like bloom it needs a tone mapper;
/// the quality's motion blur group sets its cost and the longest blur.
struct MotionBlurData
{
    bool enabled = false;
    float shutter = 0.5f; ///< Share of the frame the shutter is open, 0 to 1.
};

/// Colour grading of the exposed light before the tone mapper, in the order
/// a colourist works: white balance, saturation, contrast, then slope,
/// offset and power per channel (the ASC CDL); and after the tone mapper a
/// look table an artist made. Like bloom it needs a tone mapper. The
/// defaults change nothing.
struct ColorGradingData
{
    bool enabled = false;
    /// The colour temperature of the light the camera is balanced for, in
    /// kelvin (1500 to 15000): below 6500 the image turns cooler, above it
    /// warmer. `tint` (-1 to 1) moves it towards magenta, below 0 towards
    /// green.
    float temperature = 6500.0f;
    float tint = 0.0f;
    /// 0 is grey, 1 as drawn, above 1 more colourful.
    float saturation = 1.0f;
    /// Spreads the light around middle grey (0.18) in stops: above 1 dark
    /// gets darker and bright brighter.
    float contrast = 1.0f;
    ::SagaEngine::Math::Vec3 slope{1.0f, 1.0f, 1.0f};
    ::SagaEngine::Math::Vec3 offset{0.0f, 0.0f, 0.0f};
    ::SagaEngine::Math::Vec3 power{1.0f, 1.0f, 1.0f};
    /// A look table: a texture N * N wide and N high (N from 2 to 64), N
    /// squares side by side with red across each square, green down it and
    /// blue from square to square, holding the display colour (sRGB) each
    /// colour turns into. Create it with TextureColorSpace::Linear and
    /// without mips so its values are read as stored. Invalid: none.
    ::SagaEngine::Render::TextureHandle lookTable =
        static_cast<::SagaEngine::Render::TextureHandle>(0xFFFFFFFFu);
    /// How much of the look table is mixed in, 0 to 1.
    float lookTableIntensity = 1.0f;
};

/// What a camera's lens and film add to the finished image, as Unreal's
/// image effects do. Like bloom they need a tone mapper. The defaults
/// change nothing.
struct LensEffectsData
{
    /// Darkens the image towards its corners as a real lens does, by the
    /// cosine-fourth law: 1 leaves a quarter of the light in the corners,
    /// 0 none darker. 0 to 1.
    float vignette = 0.0f;
    /// Film grain, new each frame: 1 brightens or darkens each pixel by up
    /// to a fifth of its light, and the image as a whole stays as bright.
    /// 0 to 1.
    float grain = 0.0f;
    /// Chromatic aberration: towards the edges red spreads outwards and
    /// blue inwards, 1 moving each 1 % of the way from the centre. 0 to 1.
    float chromaticAberration = 0.0f;
};

/// Post settings. Any tone mapper other than None renders the scene into a
/// floating-point target first, so values above 1 survive until tone mapping.
struct PostProcessData
{
    ToneMapper toneMapper = ToneMapper::None;
    float      exposure   = 1.0f;
    /// Share of the blurred scene mixed into the frame before exposure, 0 to
    /// 1; 0 turns bloom off. The quality's bloom group sets its cost.
    float      bloomIntensity = 0.0f;

    /// Auto measures the scene's average brightness on the GPU, leaving out
    /// the darkest half of the pixels and the brightest 5 %, and exposes it
    /// as middle grey. It needs a tone mapper; `exposure` is not used then.
    ExposureMode exposureMode = ExposureMode::Manual;
    /// Auto only: EV added to the measured exposure; +1 doubles the brightness.
    float exposureCompensation = 0.0f;
    /// Auto only: the average brightness it adapts within, in EV100, where 0
    /// is an average luminance of 0.125. Darker or brighter scenes are
    /// exposed as if they sat at the limit.
    float autoExposureMinEv = -4.0f;
    float autoExposureMaxEv = 16.0f;
    /// Auto only: how fast the exposure follows the scene, in EV per second,
    /// when the scene gets darker and when it gets brighter. The eye adapts
    /// to light faster than to dark.
    float adaptationSpeedDarker   = 1.0f;
    float adaptationSpeedBrighter = 3.0f;

    DepthOfFieldData depthOfField{};
    MotionBlurData motionBlur{};
    ColorGradingData colorGrading{};
    LensEffectsData lens{};
};

/// The scene seen from one point, drawn into a cube and used for the
/// reflections and ambient light of everything inside `boxMin`..`boxMax`.
/// Reflections are corrected to the box, so its walls should follow the
/// room or area around the probe. Past the box the sky's light is used,
/// faded in over `blendDistance` metres.
///
/// The probe is drawn again only when `revision`, its position or box, the
/// sky, the sun, the fog or the quality's size changes. Raise `revision`
/// after the objects it sees moved, and give them in
/// RenderView::probeDrawItems on that frame.
struct ReflectionProbeData
{
    bool enabled = false;
    ::SagaEngine::Math::Vec3 position{0.0f, 0.0f, 0.0f};
    ::SagaEngine::Math::Vec3 boxMin{-10.0f, -10.0f, -10.0f};
    ::SagaEngine::Math::Vec3 boxMax{10.0f, 10.0f, 10.0f};
    float blendDistance = 1.0f;
    std::uint32_t revision = 0;
    /// Off, a change of the sky, the sun or the fog alone does not draw it
    /// again, for light that changes on every frame; raise `revision`.
    bool followsLight = true;
};

/// A box of light probes for indirect light: a grid of probes across the
/// box, each drawing the scene around it in small cube faces lit by the sun
/// (with its shadows), the local lights and the sky. Inside the box, lit
/// surfaces take their diffuse ambient light from the probes instead of the
/// sky, so light bounced off a lit floor or a coloured wall reaches the
/// surfaces around it, and a room under a roof grows dark; it fades back to
/// the sky over `blendDistance` past the box.
///
/// The probes see RenderView::probeDrawItems, the same list as the
/// reflection probe. They are drawn again, a few each frame, when
/// `revision`, the box, the sky, the sun, the local lights or the quality
/// changes; until a new set is done the previous one stays in use. A change
/// of the light or the revision while a set is drawn waits for the next set,
/// so light that keeps changing still shows.
struct IrradianceVolumeData
{
    bool enabled = false;
    ::SagaEngine::Math::Vec3 boxMin{-8.0f, 0.0f, -8.0f};
    ::SagaEngine::Math::Vec3 boxMax{8.0f, 4.0f, 8.0f};
    float blendDistance = 1.0f;
    std::uint32_t revision = 0;
    /// Off, a change of the light alone does not draw them again; raise
    /// `revision`.
    bool followsLight = true;
};

struct RenderEnvironmentData
{
    SkyData               sky{};
    FogData               fog{};
    HemisphereAmbientData hemisphere{};
    PostProcessData       post{};
    ReflectionProbeData   probe{};
    IrradianceVolumeData irradiance{};
};

/// Bone palette limit of the skinned shaders. Extra bones are ignored.
inline constexpr std::uint32_t kMaxBonesPerDraw = 128;

// ─── DrawItem ─────────────────────────────────────────────────────────

/// One draw command at the backend-agnostic level.
/// How one draw's surface differs from its material's, so things that share
/// a material can look different. Each share is how much of the value takes
/// the material's place, from 0, the material as it is, to 1. Like the
/// material's own, all but the emission need LitPBR.
struct SurfaceOverride
{
    /// Light the surface gives off, multiplied by its strength already.
    float emissive[3] = {0.0f, 0.0f, 0.0f};
    float emissiveShare = 0.0f;
    float metallic = 0.0f;
    float metallicShare = 0.0f;
    float roughness = 0.0f;
    float roughnessShare = 0.0f;
    float clearCoat = 0.0f;
    float clearCoatShare = 0.0f;
    float clearCoatRoughness = 0.0f;
    float clearCoatRoughnessShare = 0.0f;

    [[nodiscard]] bool operator==(const SurfaceOverride&) const = default;
};

struct DrawItem
{
    ::SagaEngine::Render::World::RenderEntityId entity =
        ::SagaEngine::Render::World::RenderEntityId::kInvalid;

    ::SagaEngine::Render::World::MeshId     mesh     =
        ::SagaEngine::Render::World::MeshId::kInvalid;

    ::SagaEngine::Render::World::MaterialId material =
        ::SagaEngine::Render::World::MaterialId::kInvalid;

    /// Object-to-world transform. Backend uploads this to the per-draw
    /// constant buffer so the shader can transform vertices and normals.
    ::SagaEngine::Math::Mat4 model = ::SagaEngine::Math::Mat4::Identity();

    std::uint8_t lod = 0;   ///< Selected LOD level (0 = highest detail).

    /// Per-draw color multiplied with the material's base color (RGBA).
    /// White leaves the material unchanged.
    float tint[4] = {1.0f, 1.0f, 1.0f, 1.0f};

    /// What differs from the material's surface; null for nothing. It must
    /// stay valid until Submit() returns.
    const SurfaceOverride* surface = nullptr;

    /// The order of see-through draws, such as sprites, before distance: a
    /// higher layer is drawn over a lower one, and inside a layer a higher
    /// order over a lower one. Draws that leave both at 0 keep the
    /// back-to-front order by distance among themselves.
    std::int32_t sortLayer = 0;
    std::int32_t sortOrder = 0;

    /// Squared distance from camera to entity position. Kept as squared
    /// distance so sort passes can compare without a sqrt. Populated by
    /// the culling pipeline so the LOD pass does not recompute it.
    float        distanceSq = 0.0f;

    // ── Skeletal skinning (Step 4) ─────────────────────────────────
    /// Pointer to an array of skin matrices (world * inverseBind) for
    /// this draw.  nullptr means unskinned — the backend uses the static
    /// VS.  The pointer must remain valid until Submit() returns.  The
    /// count is boneCount; the backend uses at most kMaxBonesPerDraw.
    const float* boneMatrices = nullptr;
    std::uint8_t boneCount    = 0;
};

// ─── Particles ────────────────────────────────────────────────────────

/// How an emitter's particles land on what is behind them.
enum class ParticleBlend : std::uint8_t
{
    Alpha = 0, ///< Cover it by their alpha, like smoke or dust.
    Additive,  ///< Add their light to it, like sparks or fire.
};

/// A source of particles, worked out on the GPU. Each particle is born at
/// the emitter, flies out in its cone, slows by `drag` and turns by
/// `acceleration`, and grows from `startSize` to `endSize` while its colour
/// goes from `startColor` to `endColor` over its life. Where a particle is
/// follows from `time` alone, so the same time draws the same particles;
/// only where each one was born is kept on the GPU, so particles stay where
/// the emitter left them when it moves.
struct ParticleEmitterData
{
    /// Keeps the emitter's particles from frame to frame. Two emitters of a
    /// view must not share one; 0 is not an emitter.
    std::uint64_t id = 0;
    ::SagaEngine::Math::Vec3 position{0.0f, 0.0f, 0.0f};
    ::SagaEngine::Math::Vec3 direction{0.0f, 1.0f, 0.0f};
    /// Half the angle of the cone the particles leave in, in radians; 0
    /// sends every one along `direction`, pi all around.
    float coneAngle = 0.35f;
    /// Seconds since the emitter started. Advance it by the frame's time.
    float time = 0.0f;
    /// Seconds the emitter makes new particles for; 0 is for ever.
    float duration = 0.0f;
    float rate = 20.0f;                ///< Particles born a second.
    std::uint32_t maxParticles = 256u; ///< Alive at once, 1 to 16384.
    float lifetime = 2.0f;             ///< Seconds a particle lives.
    /// How much each particle's life, speed and size may differ, as a share
    /// of the value, 0 to 1.
    float variance = 0.25f;
    float speed = 1.0f; ///< Metres a second at birth.
    ::SagaEngine::Math::Vec3 acceleration{0.0f, 0.0f, 0.0f};
    float drag = 0.0f; ///< Share of the speed lost a second.
    float startSize = 0.2f;
    float endSize = 0.5f;
    float startColor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float endColor[4] = {1.0f, 1.0f, 1.0f, 0.0f};
    ParticleBlend blend = ParticleBlend::Alpha;
    /// Lit by the sun and the ambient light; otherwise the colour is the
    /// light it gives.
    bool lit = true;
    /// Its alpha shapes each particle; none draws a soft round spot.
    ::SagaEngine::Render::TextureHandle texture = static_cast<::SagaEngine::Render::TextureHandle>(
        0xFFFFFFFFu);
    std::uint32_t seed = 0u;
};

/// A picture projected onto the opaque surfaces inside a box, such as a
/// stain, a crack or a painted sign. The box is the unit cube from -0.5 to
/// 0.5 that `transform` places in the world; the picture lies across its x
/// (left to right) and y (bottom to top) and is cast along its -z onto every
/// surface inside it. It changes the surface's colour, and where set its
/// roughness and metalness, before the surface is lit, so it is lit and
/// shadowed as the surface is.
struct DecalData
{
    ::SagaEngine::Math::Mat4 transform = ::SagaEngine::Math::Mat4::Identity();
    /// Its colour and, in its alpha, how much of the surface it covers;
    /// none covers the whole box with `color`.
    ::SagaEngine::Render::TextureHandle texture = static_cast<::SagaEngine::Render::TextureHandle>(
        0xFFFFFFFFu);
    /// Multiplies the texture; its alpha is the decal's opacity.
    float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    /// Where it covers, the surface takes this roughness, or keeps its own
    /// when negative.
    float roughness = -1.0f;
    /// Where it covers, the surface takes this metalness, or keeps its own
    /// when negative.
    float metallic = -1.0f;
    /// Surfaces turned away from the way the decal is cast fade out: fully
    /// covered while the cosine between them is above this plus 0.2, gone
    /// below it.
    float angleFade = 0.1f;
};

// ─── RenderView ───────────────────────────────────────────────────────

/// The draw list + per-view statistics for a single camera.
struct RenderView
{
    std::vector<DrawItem> drawItems;
    RenderLightingData lighting{};
    RenderEnvironmentData environment{};
    /// Drawn after the transparent draws, farthest emitter first.
    std::vector<ParticleEmitterData> particleEmitters;
    /// Laid over the opaque surfaces in order, a later decal over an
    /// earlier one.
    std::vector<DecalData> decals;

    /// What the reflection probe and the irradiance volume see, not culled
    /// to the camera; see
    /// Culling::CollectProbeDrawItems. Given on the frames that raise the
    /// probe's revision and kept by the backend until the next one.
    /// Skinned items are left out of the probe.
    std::vector<DrawItem> probeDrawItems;

    /// Seconds since the previous frame, for effects that ease in over time
    /// such as auto exposure. 0 makes them reach their target at once.
    float frameSeconds = 0.0f;

    /// The camera jumped, or the scene changed all at once, since the frame
    /// before. What temporal anti-aliasing kept from earlier frames, and
    /// where each entity was for motion blur, belong to another picture, so
    /// they are dropped: the frame neither ghosts nor smears the one before.
    /// Set it on the first frame after a cut.
    bool cameraCut = false;

    // ── Per-frame counters (diagnostic) ──────────────────────────

    std::uint32_t visited         = 0;   ///< Entities the culler walked.
    std::uint32_t culledFrustum   = 0;   ///< Rejected by frustum test.
    std::uint32_t culledDistance  = 0;   ///< Rejected by max-draw-distance.
    std::uint32_t culledVisibility= 0;   ///< Rejected by visibility mask.
    std::uint32_t culledHidden    = 0;   ///< RenderEntity::visible == false.

    /// Optional immutable diagnostics for this camera, including debug-only views.
    std::shared_ptr<const ::SagaEngine::DebugDraw::Frame> debugDraw;
    std::shared_ptr<const ::SagaEngine::Render::Backend::DebugFont> debugFont;

    /// Clear draw items and counters. Call once per frame before culling.
    void Reset()
    {
        drawItems.clear();
        probeDrawItems.clear();
        particleEmitters.clear();
        decals.clear();
        debugDraw.reset();
        debugFont.reset();
        lighting = {};
        environment = {};
        frameSeconds = 0.0f;
        cameraCut = false;
        visited          = 0;
        culledFrustum    = 0;
        culledDistance   = 0;
        culledVisibility = 0;
        culledHidden     = 0;
    }

    [[nodiscard]] std::size_t DrawCount() const noexcept { return drawItems.size(); }
};

} // namespace SagaEngine::Render::Scene
