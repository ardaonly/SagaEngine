// SPDX-License-Identifier: MPL-2.0
/// @file DiligentMotionBlurPass.cpp
/// @brief Motion blur on the HDR scene, after depth of field and before
///        bloom: each pixel's blur comes from the motion vectors the opaque
///        draws wrote, or from the camera where none was written, the
///        fastest blur is found per tile and around it, and McGuire's
///        reconstruction filter gathers the blur along it, so what stands
///        still in front of moving things keeps its edge.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

#include "DiligentMotionBlurShaders.inl"

namespace SagaEngine::Render::Backend
{

namespace
{

constexpr std::uint32_t kConstantsSlot = 0u;
// Each pass reads its inputs from slot 1 on and writes the slot after them.
constexpr std::uint32_t kVelocityDepthSlot = 1u;
constexpr std::uint32_t kVelocityMotionSlot = 2u;
constexpr std::uint32_t kVelocityWrittenSlot = 3u;
constexpr std::uint32_t kTileInputSlot = 1u;
constexpr std::uint32_t kTileWrittenSlot = 2u;
constexpr std::uint32_t kGatherColorSlot = 1u;
constexpr std::uint32_t kGatherBlurSlot = 2u;
constexpr std::uint32_t kGatherNeighbourSlot = 3u;
constexpr std::uint32_t kGatherWrittenSlot = 4u;
constexpr std::uint32_t kCopyInputSlot = 1u;

[[nodiscard]] Gfx::GraphicsBindingLayoutSlot LayoutSlot(std::uint32_t slot,
                                                        Gfx::GraphicsBindingType type,
                                                        bool compute = true)
{
    Gfx::GraphicsBindingLayoutSlot entry{};
    entry.stableId = (entry.slot = slot) + 1u;
    entry.type = type;
    if (type == Gfx::GraphicsBindingType::InlineConstants)
        entry.constantBytes = sizeof(MotionBlurConstants);
    entry.stages = compute ? Gfx::kGraphicsShaderStageCompute : Gfx::kGraphicsShaderStageFragment;
    entry.frequency = Gfx::GraphicsBindingFrequency::Pass;
    return entry;
}

/// A compute layout: the constants, `sampled` textures from slot 1 on and
/// one storage texture after them.
[[nodiscard]] Gfx::BindingLayoutHandle MakeComputeLayout(Gfx::IGraphicsBackend& gfx,
                                                         const char* name,
                                                         std::uint32_t sampled)
{
    using Type = Gfx::GraphicsBindingType;
    Gfx::GraphicsBindingLayoutDesc desc{};
    desc.debugName = name;
    desc.slots.push_back(LayoutSlot(kConstantsSlot, Type::InlineConstants));
    for (std::uint32_t slot = 1u; slot <= sampled; ++slot)
        desc.slots.push_back(LayoutSlot(slot, Type::SampledTexture));
    desc.slots.push_back(LayoutSlot(sampled + 1u, Type::StorageTexture));
    return gfx.CreateBindingLayout(desc);
}

[[nodiscard]] Gfx::ShaderHandle Compile(Gfx::IGraphicsBackend& gfx,
                                        const char* name,
                                        Gfx::ShaderStage stage,
                                        std::string source)
{
    Gfx::ShaderDesc desc{};
    desc.debugName = name;
    desc.sourceIdentity = std::string("SagaEngine/Render/") + name;
    desc.stage = stage;
    desc.source = std::move(source);
    return gfx.CreateShader(desc);
}

[[nodiscard]] bool EnsureShared(DiligentBackendState& impl)
{
    auto& blur = impl.motionBlur;
    if (blur.sharedReady)
        return true;
    if (blur.sharedFailed || !impl.toneMap.vertexShader.IsValid())
        return false;
    namespace Shaders = MotionBlurShaders;
    auto& gfx = *impl.graphics;
    const auto computeShader = [&](const char* name, const char* body) {
        return Compile(
            gfx, name, Gfx::ShaderStage::Compute, std::string(Shaders::kConstantsHLSL) + body);
    };
    blur.velocityCS = computeShader("MotionBlurVelocity.cs", Shaders::kVelocityCS);
    blur.tileCS = computeShader("MotionBlurTiles.cs", Shaders::kTileCS);
    blur.neighbourCS = computeShader("MotionBlurNeighbours.cs", Shaders::kNeighbourCS);
    blur.gatherCS = computeShader("MotionBlurGather.cs", Shaders::kGatherCS);
    blur.copyPS = Compile(gfx, "MotionBlurCopy.ps", Gfx::ShaderStage::Fragment, Shaders::kCopyPS);

    blur.velocityLayout = MakeComputeLayout(gfx, "MotionBlurVelocityLayout", 2u);
    blur.tileLayout = MakeComputeLayout(gfx, "MotionBlurTileLayout", 1u);
    blur.neighbourLayout = MakeComputeLayout(gfx, "MotionBlurNeighbourLayout", 1u);
    blur.gatherLayout = MakeComputeLayout(gfx, "MotionBlurGatherLayout", 3u);
    Gfx::GraphicsBindingLayoutDesc copy{};
    copy.debugName = "MotionBlurCopyLayout";
    copy.slots = {LayoutSlot(kCopyInputSlot, Gfx::GraphicsBindingType::SampledTexture, false)};
    blur.copyLayout = gfx.CreateBindingLayout(copy);

    const auto computePipeline =
        [&](const char* name, Gfx::ShaderHandle shader, Gfx::BindingLayoutHandle layout) {
            return shader.IsValid() && layout.IsValid()
                       ? gfx.CreatePipeline(Gfx::MakeComputePipelineDesc(name, shader, layout))
                       : Gfx::PipelineHandle{};
        };
    blur.velocity = computePipeline("MotionBlurVelocity", blur.velocityCS, blur.velocityLayout);
    blur.tile = computePipeline("MotionBlurTiles", blur.tileCS, blur.tileLayout);
    blur.neighbour = computePipeline("MotionBlurNeighbours",
                                     blur.neighbourCS,
                                     blur.neighbourLayout);
    blur.gather = computePipeline("MotionBlurGather", blur.gatherCS, blur.gatherLayout);
    if (blur.copyPS.IsValid() && blur.copyLayout.IsValid())
    {
        Gfx::PipelineDesc desc{};
        desc.debugName = "MotionBlurCopy";
        desc.vertexShader = impl.toneMap.vertexShader;
        desc.fragmentShader = blur.copyPS;
        desc.colorFormat = Gfx::ResourceFormat::Rgba16Float;
        desc.depthFormat = Gfx::ResourceFormat::Unknown;
        desc.depthTest = false;
        desc.depthWrite = false;
        desc.cullMode = Gfx::CullMode::None;
        desc.bindingLayout = blur.copyLayout;
        blur.copy = gfx.CreatePipeline(desc);
    }
    blur.sharedReady = blur.velocity.IsValid() && blur.tile.IsValid() && blur.neighbour.IsValid() &&
                       blur.gather.IsValid() && blur.copy.IsValid();
    if (!blur.sharedReady)
    {
        LOG_CAT_ERROR(Render, "Motion blur: failed to create the shaders or pipelines");
        blur.sharedFailed = true;
    }
    return blur.sharedReady;
}

void ReleaseTargets(DiligentBackendState& impl) noexcept
{
    auto& blur = impl.motionBlur;
    if (impl.graphics)
    {
        for (const auto set : {blur.velocityInputs,
                               blur.tileInputs,
                               blur.neighbourInputs,
                               blur.gatherInputs,
                               blur.copyInputs})
        {
            if (set.IsValid())
                impl.graphics->DestroyBindingSet(set);
        }
        for (const auto texture : {blur.blurVectors, blur.tiles, blur.neighbours, blur.blurred})
        {
            if (texture.IsValid())
                impl.graphics->DestroyTexture(texture);
        }
    }
    blur.velocityInputs = {};
    blur.tileInputs = {};
    blur.neighbourInputs = {};
    blur.gatherInputs = {};
    blur.copyInputs = {};
    blur.blurVectors = {};
    blur.tiles = {};
    blur.neighbours = {};
    blur.blurred = {};
    blur.width = 0;
    blur.height = 0;
    blur.tileSize = 0;
    blur.tilesX = 0;
    blur.tilesY = 0;
    blur.sceneColor = {};
    blur.sceneDepth = {};
    blur.motion = {};
}

[[nodiscard]] bool Same(const Gfx::GraphicsHandle& a, const Gfx::GraphicsHandle& b) noexcept
{
    return a.index == b.index && a.generation == b.generation;
}

/// A binding set of `layout` that reads or writes each of `textures` at
/// the slot paired with it.
[[nodiscard]] Gfx::BindingSetHandle MakeSet(
    DiligentBackendState& impl,
    const char* name,
    Gfx::BindingLayoutHandle layout,
    std::initializer_list<std::pair<std::uint32_t, Gfx::TextureHandle>> textures)
{
    Gfx::GraphicsBindingSetDesc desc{};
    desc.debugName = name;
    desc.layout = layout;
    for (const auto& [slot, texture] : textures)
    {
        auto& ref = desc.resources.emplace_back();
        ref.stableId = (ref.slot = slot) + 1u;
        ref.kind = Gfx::GraphicsResourceKind::Texture;
        ref.handle = texture;
    }
    return impl.graphics->CreateBindingSet(desc);
}

/// The targets at the scene's size and the tile grid's, and the sets that
/// read the scene and its motion, made again when any of them changes.
[[nodiscard]] bool EnsureTargets(DiligentBackendState& impl, std::uint32_t tileSize)
{
    auto& blur = impl.motionBlur;
    const auto& scene = impl.hdrTarget;
    const auto motion = impl.temporalAA.velocity;
    if (blur.blurred.IsValid() && blur.width == scene.width && blur.height == scene.height &&
        blur.tileSize == tileSize && Same(blur.sceneColor, scene.color) &&
        Same(blur.sceneDepth, scene.depth) && Same(blur.motion, motion))
        return true;
    ReleaseTargets(impl);
    auto& gfx = *impl.graphics;
    const std::uint32_t tilesX = (scene.width + tileSize - 1u) / tileSize;
    const std::uint32_t tilesY = (scene.height + tileSize - 1u) / tileSize;
    Gfx::TextureDesc desc{};
    desc.format = Gfx::ResourceFormat::Rgba16Float;
    desc.usage = Gfx::TextureUsageFlags::Storage | Gfx::TextureUsageFlags::Sampled;
    desc.width = scene.width;
    desc.height = scene.height;
    desc.debugName = "MotionBlurVectors";
    blur.blurVectors = gfx.CreateTexture(desc);
    desc.debugName = "MotionBlurScene";
    blur.blurred = gfx.CreateTexture(desc);
    desc.width = tilesX;
    desc.height = tilesY;
    desc.debugName = "MotionBlurTiles";
    blur.tiles = gfx.CreateTexture(desc);
    desc.debugName = "MotionBlurNeighbours";
    blur.neighbours = gfx.CreateTexture(desc);
    if (blur.blurVectors.IsValid() && blur.blurred.IsValid() && blur.tiles.IsValid() &&
        blur.neighbours.IsValid())
    {
        blur.velocityInputs = MakeSet(impl,
                                      "MotionBlurVelocityInputs",
                                      blur.velocityLayout,
                                      {{kVelocityDepthSlot, scene.depth},
                                       {kVelocityMotionSlot, motion},
                                       {kVelocityWrittenSlot, blur.blurVectors}});
        blur.tileInputs = MakeSet(impl,
                                  "MotionBlurTileInputs",
                                  blur.tileLayout,
                                  {{kTileInputSlot, blur.blurVectors},
                                   {kTileWrittenSlot, blur.tiles}});
        blur.neighbourInputs = MakeSet(impl,
                                       "MotionBlurNeighbourInputs",
                                       blur.neighbourLayout,
                                       {{kTileInputSlot, blur.tiles},
                                        {kTileWrittenSlot, blur.neighbours}});
        blur.gatherInputs = MakeSet(impl,
                                    "MotionBlurGatherInputs",
                                    blur.gatherLayout,
                                    {{kGatherColorSlot, scene.color},
                                     {kGatherBlurSlot, blur.blurVectors},
                                     {kGatherNeighbourSlot, blur.neighbours},
                                     {kGatherWrittenSlot, blur.blurred}});
        blur.copyInputs = MakeSet(
            impl, "MotionBlurCopyInputs", blur.copyLayout, {{kCopyInputSlot, blur.blurred}});
    }
    if (!blur.velocityInputs.IsValid() || !blur.tileInputs.IsValid() ||
        !blur.neighbourInputs.IsValid() || !blur.gatherInputs.IsValid() ||
        !blur.copyInputs.IsValid())
    {
        LOG_CAT_ERROR(Render, "Motion blur: failed to create its targets or their sets");
        ReleaseTargets(impl);
        return false;
    }
    blur.width = scene.width;
    blur.height = scene.height;
    blur.tileSize = tileSize;
    blur.tilesX = tilesX;
    blur.tilesY = tilesY;
    blur.sceneColor = scene.color;
    blur.sceneDepth = scene.depth;
    blur.motion = motion;
    return true;
}

void Store(GpuFloat4x4& dst, const ::SagaEngine::Math::Mat4& src) noexcept
{
    std::copy(src.Data(), src.Data() + 16, dst.m);
}

} // namespace

bool WantsMotionBlur(const Quality::MotionBlurQuality& quality,
                     const Scene::MotionBlurData& shutter) noexcept
{
    return quality.enabled && shutter.enabled && shutter.shutter > 0.0f;
}

void PrepareMotionBlur(DiligentBackendState& impl,
                       const Quality::MotionBlurQuality& quality,
                       const Scene::MotionBlurData& shutter,
                       const Scene::Camera& camera,
                       const TemporalAAFrame& motion)
{
    auto& blur = impl.motionBlur;
    blur.active = false;
    const auto& scene = impl.hdrTarget;
    if (!WantsMotionBlur(quality, shutter) || !motion.active || !impl.graphics ||
        !scene.color.IsValid() || !scene.depth.IsValid() || !impl.temporalAA.velocity.IsValid())
        return;
    ::SagaEngine::Math::Mat4 invProj;
    if (!camera.projection.InverseChecked(invProj) || !EnsureShared(impl))
        return;
    // A pixel's blur reaches at most one tile, so the tiles are as wide as
    // the longest radius.
    const float longest = std::max(quality.maxBlur * static_cast<float>(scene.width), 1.0f);
    const auto tileSize = static_cast<std::uint32_t>(std::ceil(longest));
    if (!EnsureTargets(impl, tileSize))
        return;

    auto& c = blur.constants;
    Store(c.invViewProj, motion.invViewProj);
    Store(c.unjitteredViewProj, motion.unjitteredViewProj);
    Store(c.prevViewProj, motion.previousViewProj);
    Store(c.invProj, invProj);
    c.size = {static_cast<float>(blur.width),
              static_cast<float>(blur.height),
              static_cast<float>(blur.tilesX),
              static_cast<float>(blur.tilesY)};
    // Half the motion over the time the shutter is open, to either side.
    c.blur = {0.5f * std::min(shutter.shutter, 1.0f),
              longest,
              static_cast<float>(tileSize),
              static_cast<float>(quality.samples)};
    blur.active = true;
}

void AddMotionBlurPasses(DiligentBackendState& impl)
{
    auto& blur = impl.motionBlur;
    if (!blur.active)
        return;
    auto& graph = impl.frameGraph;
    const auto color = graph.ImportTexture("HdrSceneColor", impl.hdrTarget.color);
    const auto depth = graph.ImportTexture("HdrSceneDepth", impl.hdrTarget.depth);
    const auto motion = graph.ImportTexture("SceneVelocity", blur.motion);
    const auto vectors = graph.ImportTexture("MotionBlurVectors", blur.blurVectors);
    const auto tiles = graph.ImportTexture("MotionBlurTiles", blur.tiles);
    const auto neighbours = graph.ImportTexture("MotionBlurNeighbours", blur.neighbours);
    const auto blurred = graph.ImportTexture("MotionBlurScene", blur.blurred);
    graph.AddPass(
        "MotionBlur",
        {{color, RG::RGAccess::ReadWrite},
         {depth, RG::RGAccess::Read},
         {motion, RG::RGAccess::Read}},
        {{vectors, RG::RGAccess::Write},
         {tiles, RG::RGAccess::Write},
         {neighbours, RG::RGAccess::Write},
         {blurred, RG::RGAccess::Write}},
        [&blur, &diagnostics = impl.currentFrameDiagnostics, color](RG::RGPassContext& context) {
            SAGA_PROFILE_BLOCK("Render::MotionBlur");
            auto& commands = context.Commands();
            if (!commands.BeginComputePass())
                return;
            const auto run = [&](Gfx::PipelineHandle pipeline,
                                 Gfx::BindingSetHandle inputs,
                                 std::uint32_t width,
                                 std::uint32_t height) {
                return commands.SetPipeline(pipeline) && commands.SetBindingSet(inputs) &&
                       commands.SetConstants(kConstantsSlot, blur.constants) &&
                       commands.Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u);
            };
            bool ok = run(blur.velocity, blur.velocityInputs, blur.width, blur.height) &&
                      run(blur.tile, blur.tileInputs, blur.tilesX, blur.tilesY) &&
                      run(blur.neighbour, blur.neighbourInputs, blur.tilesX, blur.tilesY) &&
                      run(blur.gather, blur.gatherInputs, blur.width, blur.height);
            ok = commands.EndComputePass() && ok;
            if (!ok)
                return;
            Gfx::GraphicsRenderPassDesc pass{};
            pass.colorCount = 1u;
            pass.colors[0].target = context.Texture(color);
            pass.colors[0].load = Gfx::GraphicsLoadOp::DontCare;
            Gfx::GraphicsViewport viewport{};
            viewport.width = static_cast<float>(blur.width);
            viewport.height = static_cast<float>(blur.height);
            ok = commands.BeginRenderPass(pass) && commands.SetViewport(viewport) &&
                 commands.SetPipeline(blur.copy) && commands.SetBindingSet(blur.copyInputs) &&
                 commands.Draw({3u, 1u, 0u, 0u});
            ok = commands.EndRenderPass() && ok;
            if (ok)
            {
                ++diagnostics.motionBlurPassExecuted;
                diagnostics.motionBlurTileSize = blur.tileSize;
            }
        });
}

void DestroyMotionBlurResources(DiligentBackendState& impl, bool everything) noexcept
{
    ReleaseTargets(impl);
    auto& blur = impl.motionBlur;
    blur.active = false;
    if (!everything)
        return;
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        for (const auto pipeline :
             {blur.velocity, blur.tile, blur.neighbour, blur.gather, blur.copy})
        {
            if (pipeline.IsValid())
                gfx.DestroyPipeline(pipeline);
        }
        for (const auto layout : {blur.velocityLayout,
                                  blur.tileLayout,
                                  blur.neighbourLayout,
                                  blur.gatherLayout,
                                  blur.copyLayout})
        {
            if (layout.IsValid())
                gfx.DestroyBindingLayout(layout);
        }
        for (const auto shader :
             {blur.velocityCS, blur.tileCS, blur.neighbourCS, blur.gatherCS, blur.copyPS})
        {
            if (shader.IsValid())
                gfx.DestroyShader(shader);
        }
    }
    blur = {};
}

} // namespace SagaEngine::Render::Backend
