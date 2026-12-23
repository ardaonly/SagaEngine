// SPDX-License-Identifier: MPL-2.0
/// @file DiligentScenePasses.h
/// @brief The scene passes of the Diligent render backend: the draw list,
///        the frame constants, and the shadow, opaque, sky and transparent
///        passes on the render graph. Submit() runs them for the camera.

#pragma once

#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentShadowFrustum.h"

#include <array>
#include <cstdint>
#include <vector>

namespace SagaEngine::Render::Backend
{

/// Rows of the inverse-transpose of a model's upper 3x3, padded for the GPU.
struct NormalMatrixRows
{
    GpuFloat4 rows[3]{
        {1.0f, 0.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f, 0.0f},
        {0.0f, 0.0f, 1.0f, 0.0f},
    };
};

[[nodiscard]] inline float ShadingModelId(OpaqueShadingModel model) noexcept
{
    switch (model)
    {
        case OpaqueShadingModel::LitDiffuse: return kShaderModelLitDiffuse;
        case OpaqueShadingModel::LitPBR:     return kShaderModelLitPBR;
        case OpaqueShadingModel::Unlit:      break;
    }
    return kShaderModelUnlit;
}

[[nodiscard]] inline bool IsLit(OpaqueShadingModel model) noexcept
{
    return model != OpaqueShadingModel::Unlit;
}

/// Transparent and overlay draws blend over the scene, back to front.
[[nodiscard]] inline bool IsTransparentQueue(MaterialRenderQueue queue) noexcept
{
    return queue == MaterialRenderQueue::Transparent || queue == MaterialRenderQueue::Overlay;
}

/// One draw item with its mesh and material resolved.
struct DrawRecord
{
    const Scene::DrawItem* item = nullptr;
    const MeshGPU* mesh = nullptr;
    MaterialGPU* material = nullptr;
    NormalMatrixRows normalRows{};
    float viewDistanceSq = 0.0f;
    bool skinned = false;
    /// The level of detail every pass draws, picked once for the frame's
    /// camera so the shadows match what is seen.
    std::uint8_t lod = 0;

    [[nodiscard]] const MeshLodGPU& Geometry() const noexcept { return mesh->lods[lod]; }
};

/// The frame's draws, split by queue and ordered for drawing.
struct DrawList
{
    std::vector<DrawRecord> opaque;      ///< Opaque + alpha-tested, submission order.
    std::vector<DrawRecord> transparent; ///< Back to front.
};

/// The directional shadow's cascades this frame: cascade i covers the view
/// out to `splits[i]` metres along `cameraForward`, from where cascade i - 1
/// starts blending into it.
struct ShadowCascades
{
    std::uint32_t count = 0; ///< 0 when there are no shadows this frame.
    std::array<::SagaEngine::Math::Mat4, kSceneMaxShadowCascades> viewProj{};
    std::array<ShadowProjectionMetrics, kSceneMaxShadowCascades> metrics{};
    std::array<float, kSceneMaxShadowCascades> splits{};
    ::SagaEngine::Math::Vec3 cameraForward{0.0f, 0.0f, -1.0f};
};

/// Share of each cascade, at its far end, that blends into the next one.
inline constexpr float kShadowCascadeBlendBand = 0.1f;

/// Logarithmic weight of the split between cascades (the practical split).
inline constexpr float kShadowCascadeSplitLambda = 0.75f;

/// What the frame constants need besides the camera, lights and environment.
struct FrameSetup
{
    ShadowCascades cascades{};
    bool hdr = false;
};

/// Formats of the target the scene passes draw into. Unknown depth means
/// the target has none.
struct SceneTarget
{
    Gfx::ResourceFormat colorFormat = Gfx::ResourceFormat::Unknown;
    Gfx::ResourceFormat depthFormat = Gfx::ResourceFormat::Unknown;
    bool hdr = false;
    /// The view is mirrored, as a cube face is, so the culled face swaps.
    bool mirrored = false;
    /// The depth prepass already wrote the opaque depth: opaque draws test
    /// it with LessEqual and leave it as it is.
    bool depthPrepassed = false;
    /// The opaque draws also write the inputs of screen-space reflections
    /// (HdrSceneTarget's normals, reflection weight and ambient reflection).
    bool reflectionInputs = false;
    /// The opaque draws also write motion vectors for temporal
    /// anti-aliasing (TemporalAAResources::velocity).
    bool motionVectors = false;
};

/// Normalizes the directional light, turning it and its shadows off when it
/// has no direction. Returns whether a directional light is on.
[[nodiscard]] bool NormalizeDirectionalLight(Scene::RenderLightingData& lighting) noexcept;

/// The level of detail of `mesh` for a draw `distance` metres from a camera
/// with `projection`: the coarsest whose distance, times `scale`, has been
/// reached. The distance is divided by the model's largest scale, so a
/// bigger copy keeps its detail longer, and by the view's zoom against a
/// 60 degree view. An orthographic view, or `minimum` past the last level,
/// keeps to the levels the mesh has; `minimum` is the coarsest the caller
/// asked for.
[[nodiscard]] std::uint8_t SelectMeshLod(const MeshGPU& mesh,
                                         const ::SagaEngine::Math::Mat4& model,
                                         const ::SagaEngine::Math::Mat4& projection,
                                         float distance,
                                         float scale,
                                         std::uint8_t minimum) noexcept;

/// Resolves draw items seen from `camera`; items with a missing mesh or
/// material, or a model that cannot transform normals, are counted and left
/// out. Each record takes its level of detail from SelectMeshLod. The
/// records point into `items`.
DrawList BuildDrawList(DiligentBackendState& impl,
                       const Scene::Camera& camera,
                       const std::vector<Scene::DrawItem>& items);

/// Whether the box `bounds` under `model` may land in the view `viewProj`
/// draws: false only when all eight corners lie beyond one of its clip
/// planes. Without `cullDepth` only the planes beside the view count, so
/// casters between a light and its view shade it too. `margin` widens the
/// side planes by that fraction of the view, for a camera that is jittered
/// after the test.
[[nodiscard]] bool BoundsTouchView(const MeshAabb& bounds,
                                   const ::SagaEngine::Math::Mat4& model,
                                   const ::SagaEngine::Math::Mat4& viewProj,
                                   bool cullDepth,
                                   float margin = 0.0f) noexcept;

/// The draws of `list` that the camera's `viewProj` can see, in the same
/// order. A draw goes out only when its mesh's bounds lie wholly outside
/// the view; skinned draws and meshes without bounds always stay, since
/// their bind pose bounds may not hold them. The shadow passes keep the
/// whole list, because a caster out of view can still shade what is in it.
/// Adds each draw left out to `culled`.
[[nodiscard]] DrawList CullDrawListToView(const DrawList& list,
                                          const ::SagaEngine::Math::Mat4& viewProj,
                                          std::uint32_t& culled);

/// The frame constants: camera, lights, shadow, fog, sky and post settings.
[[nodiscard]] GpuFrameConstants BuildFrameConstants(DiligentBackendState& impl,
                                                    const Scene::Camera& camera,
                                                    const Scene::RenderLightingData& lighting,
                                                    const Scene::RenderEnvironmentData& env,
                                                    const FrameSetup& setup);

/// HDR scene color and depth at the given size, made again on a resize.
bool EnsureHdrTarget(DiligentBackendState& impl, std::uint32_t width, std::uint32_t height);

/// Binds the swapchain's color and depth with full-size viewport and scissor,
/// for the debug draws that still use the device context.
void BindBackBuffer(DiligentBackendState& impl, Diligent::IDeviceContext* ctx);

/// Fits `count` cascades to the camera for a light shining along
/// `lightDirection`, out to `maxDistance` metres, each `resolution` texels
/// square. Returns no cascades when the camera cannot be fitted.
[[nodiscard]] ShadowCascades FitShadowCascades(const Scene::Camera& camera,
                                               const ::SagaEngine::Math::Vec3& lightDirection,
                                               float maxDistance,
                                               float casterPullback,
                                               std::uint32_t resolution,
                                               std::uint32_t count) noexcept;

/// Draws the shadow casters of `list` into each cascade's layer of the
/// shadow map as a render graph of its own, run before the scene passes
/// (DiligentShadowPass.cpp). Returns false when the graph could not run.
[[nodiscard]] bool RenderShadowGraph(DiligentBackendState& impl,
                                     const DrawList& list,
                                     const ShadowCascades& cascades);

/// One layer of a shadow map and the light's view-projection that draws it.
struct ShadowView
{
    ::SagaEngine::Math::Mat4 viewProj{};
    std::uint32_t layer = 0;
    /// The share of the layer's side drawn, from its top left corner.
    float scale = 1.0f;
};

/// Draws the casters of `list` into each of `views` of `map`, whose layers
/// are `size` texels square, as one pass named `passName` of a render graph
/// of its own. With `cullDepth`, casters before the near plane or past the
/// far plane of a view are left out of it; otherwise only those beside the
/// view's square. Adds each draw to `drawCalls`. With `cache`, a view whose
/// layer was last drawn with the same view and casters is left as it is and
/// counted in `reused`. Returns false when the graph could not run, which
/// also empties the cache.
[[nodiscard]] bool DrawShadowViews(DiligentBackendState& impl,
                                   const DrawList& list,
                                   Gfx::TextureHandle map,
                                   std::uint32_t size,
                                   const std::vector<ShadowView>& views,
                                   bool cullDepth,
                                   const char* passName,
                                   std::uint32_t& drawCalls,
                                   ShadowLayerCache* cache = nullptr,
                                   std::uint32_t* reused = nullptr);

// ─── Local shadows (DiligentLocalShadowPass.cpp) ───────────────────────

/// Gives the local lights picked this frame that cast shadows their layers
/// of the local shadow map, nearest to the camera first, and works out each
/// layer's light view-projection. Only lights whose reach `cameraViewProj`
/// sees take layers; the others, and those past `quality.layers`, are drawn
/// without shadows. A light that `cameraProjection` shows small draws into
/// part of its layers. Call after PrepareLocalLights, before
/// RenderLocalLightGraph.
void PrepareLocalShadows(DiligentBackendState& impl,
                         const Scene::RenderLightingData& lighting,
                         const Quality::LocalShadowQuality& quality,
                         const ::SagaEngine::Math::Mat4& cameraViewProj,
                         const ::SagaEngine::Math::Vec3& cameraPosition,
                         const ::SagaEngine::Math::Mat4& cameraProjection);

/// Draws the layers PrepareLocalShadows gave out. When they cannot be
/// drawn, the lights lose their shadows for the frame.
void RenderLocalShadowGraph(DiligentBackendState& impl, const DrawList& list);

// ─── Decals (DiligentDecalPass.cpp) ───────────────────────────────────

/// Keeps the view's decals that the camera can see, nearest first within
/// the quality's limit and then in the view's order, copies any picture not
/// yet kept into the decals' texture array, and packs them for the local
/// light pass, which writes them where the draws read them. Call once a
/// Submit, before RenderLocalLightGraph.
void PrepareDecals(DiligentBackendState& impl,
                   const std::vector<Scene::DecalData>& decals,
                   const Scene::Camera& camera);

// ─── Particles (DiligentParticlePass.cpp) ─────────────────────────────

/// Gives this view's particle emitters their slots, nearest to the camera
/// first within the quality's budget, drops those the camera cannot see,
/// and updates where each slot's particle was born, as a render graph of its
/// own. Call once a Submit, before the scene's graph.
void PrepareParticles(DiligentBackendState& impl,
                      const std::vector<Scene::ParticleEmitterData>& emitters,
                      const Scene::Camera& camera);

/// Draws the emitters PrepareParticles readied, farthest first, into the
/// open render pass of `target`, over its depth without writing it.
void RecordParticleDraws(DiligentBackendState& impl,
                         Gfx::GraphicsCommandList& commands,
                         const SceneTarget& target,
                         const GpuFrameConstants& frame);

// ─── Scene draws (DiligentSceneDraws.cpp) ───────────────────────────

/// The 76-byte mesh vertex as the scene's vertex shaders read it.
[[nodiscard]] std::vector<Gfx::VertexAttributeDesc> SceneVertexLayout();

/// The face a scene draw culls, swapped for a mirrored view.
[[nodiscard]] Gfx::CullMode SceneCullMode(MaterialCullMode mode, bool mirrored) noexcept;

/// The object constants of one scene draw.
[[nodiscard]] GpuObjectConstants SceneObjectConstants(const DrawRecord& record,
                                                      bool sampleShadows) noexcept;

/// The skinned draw's palette; bones past its count are zero.
void FillSceneBones(GpuBoneConstants& bones, const Scene::DrawItem& item) noexcept;

/// How many draws from `first` one scene call draws at once: those next to
/// it that use the same level of the same static mesh with the same
/// material and tint, so their object constants differ only in where each
/// one is and they still draw in the order given. At most
/// kSceneInstancesPerDraw; 1 when `instancing` is off or the draw goes
/// alone. The depth prepass and the opaque pass batch alike, so both draw
/// each draw with the same vertex shader.
[[nodiscard]] std::size_t SceneBatchLength(const std::vector<DrawRecord>& records,
                                           std::size_t first,
                                           bool instancing) noexcept;

/// Where one draw of a batch is, this frame and the last.
[[nodiscard]] GpuInstanceConstants SceneInstanceConstants(const DrawRecord& record) noexcept;

/// The back buffer as a scene target, in its own formats.
[[nodiscard]] SceneTarget BackBufferSceneTarget(const DiligentBackendState& impl);

/// Readies what every scene draw binds this frame: the shadow fallback is
/// cleared the first time it is needed. Returns false when the scene cannot
/// be drawn.
[[nodiscard]] bool PrepareSceneDraws(DiligentBackendState& impl);

/// Records `records` into the open render pass of `commands`, which draws
/// into `target`. Draws that cannot be bound are counted and left out.
void RecordSceneDraws(DiligentBackendState& impl,
                      Gfx::GraphicsCommandList& commands,
                      const std::vector<DrawRecord>& records,
                      const SceneTarget& target,
                      const GpuFrameConstants& frame,
                      bool shadowActive);

/// Records the sky into the open render pass of `commands`, behind what the
/// target already holds.
void RecordSky(DiligentBackendState& impl,
               Gfx::GraphicsCommandList& commands,
               const SceneTarget& target,
               const GpuFrameConstants& frame);

/// The passes that run before the opaque draws: two read the opaque depth,
/// and the fog's grid is read by everything drawn after it.
struct ScenePrepasses
{
    const AmbientOcclusionFrame& ambientOcclusion;
    const ContactShadowFrame& contactShadows;
    const VolumetricFogFrame& volumetricFog;
    /// Not a prepass: temporal anti-aliasing runs after the transparent
    /// draws, but the opaque draws write its motion vectors.
    const TemporalAAFrame& temporalAA;
};

/// Draws the opaque records, the sky and the transparent records into the
/// HDR target, or into the back buffer when `target` is not HDR, as a render
/// graph of its own. When GTAO or contact shadows are active the opaque
/// depth is drawn first, and they read it with `camera`'s matrices before
/// the opaque draws; the volumetric fog's grid is filled before anything is
/// drawn. Returns false when the graph could not run.
[[nodiscard]] bool RenderSceneGraph(DiligentBackendState& impl,
                                    const DrawList& list,
                                    const SceneTarget& target,
                                    const GpuFrameConstants& frame,
                                    bool shadowActive,
                                    bool drawSky,
                                    const ScenePrepasses& prepasses,
                                    const Scene::Camera& camera);

// ─── Depth prepass (DiligentDepthPrepass.cpp) ───────────────────────

/// Makes what the depth prepass draws with the first time it runs. Returns
/// false when it cannot run.
[[nodiscard]] bool PrepareDepthPrepass(DiligentBackendState& impl);

/// Records the depth of `records` that write depth into the open render
/// pass of `commands`, with the scene's vertex shaders.
void RecordDepthPrepass(DiligentBackendState& impl,
                        Gfx::GraphicsCommandList& commands,
                        const std::vector<DrawRecord>& records,
                        const SceneTarget& target,
                        const GpuFrameConstants& frame);

} // namespace SagaEngine::Render::Backend
