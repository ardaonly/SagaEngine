// SPDX-License-Identifier: MPL-2.0
/// @file DiligentContactShadowPass.cpp
/// @brief Contact shadows as one render graph pass after the depth
///        prepass: a compute shader walks each pixel a short way towards
///        the sun through the scene's depth and writes how much of the sun
///        reaches it. The opaque draws take the darker of that and the
///        shadow map.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "DiligentContactShadowShaders.inl"

namespace SagaEngine::Render::Backend
{

namespace
{

constexpr std::uint32_t kConstantsSlot = 0u;
constexpr std::uint32_t kDepthSlot = 1u;
constexpr std::uint32_t kVisibilitySlot = 2u;

/// How far each ray walks and how thick a surface it meets is taken to be,
/// in metres.
constexpr float kRayLength = 0.3f;
constexpr float kThickness = 0.05f;

/// Mirrors cbuffer SagaConstants0 of the trace.
struct TraceConstants
{
    GpuFloat4x4 proj{};
    GpuFloat4x4 invProj{};
    GpuFloat4 towardsSun{};
    GpuFloat4 size{};
    GpuFloat4 trace{};
};

[[nodiscard]] Gfx::GraphicsBindingLayoutDesc TraceLayout()
{
    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "ContactShadowLayout";
    const std::array<Gfx::GraphicsBindingType, 3> types{Gfx::GraphicsBindingType::InlineConstants,
                                                        Gfx::GraphicsBindingType::SampledTexture,
                                                        Gfx::GraphicsBindingType::StorageTexture};
    for (std::uint32_t slot = 0; slot < types.size(); ++slot)
    {
        Gfx::GraphicsBindingLayoutSlot entry{};
        entry.slot = slot;
        entry.stableId = slot + 1u;
        entry.type = types[slot];
        entry.stages = Gfx::kGraphicsShaderStageCompute;
        entry.frequency = Gfx::GraphicsBindingFrequency::Pass;
        entry.constantBytes = slot == kConstantsSlot ? sizeof(TraceConstants) : 0u;
        layout.slots.push_back(entry);
    }
    return layout;
}

/// The shader, its layout and its pipeline. Made the first time contact
/// shadows run.
[[nodiscard]] bool EnsureSharedResources(DiligentBackendState& impl)
{
    auto& contact = impl.contactShadows;
    if (contact.sharedReady)
        return true;
    if (contact.sharedFailed)
        return false;

    auto& gfx = *impl.graphics;
    Gfx::ShaderDesc shader{};
    shader.debugName = "ContactShadow.cs";
    shader.sourceIdentity = "SagaEngine/Render/ContactShadow.cs";
    shader.stage = Gfx::ShaderStage::Compute;
    shader.source = ContactShadowShaders::kTraceCS;
    contact.shader = gfx.CreateShader(shader);
    contact.layout = gfx.CreateBindingLayout(TraceLayout());
    if (contact.shader.IsValid() && contact.layout.IsValid())
        contact.pipeline = gfx.CreatePipeline(
            Gfx::MakeComputePipelineDesc("ContactShadow", contact.shader, contact.layout));

    contact.sharedReady = contact.pipeline.IsValid();
    if (!contact.sharedReady)
    {
        // Remembered, so a device that cannot build it is not asked again
        // every frame; the sun keeps the shadow map alone.
        LOG_CAT_ERROR(Render, "Contact shadows: failed to create the shader or pipeline");
        contact.sharedFailed = true;
    }
    return contact.sharedReady;
}

void ReleaseTargets(DiligentBackendState& impl) noexcept
{
    auto& contact = impl.contactShadows;
    if (impl.graphics)
    {
        if (contact.inputs.IsValid())
            impl.graphics->DestroyBindingSet(contact.inputs);
        if (contact.visibility.IsValid())
            impl.graphics->DestroyTexture(contact.visibility);
    }
    contact.inputs = {};
    contact.visibility = {};
    contact.sceneDepth = {};
    contact.width = 0;
    contact.height = 0;
}

/// The visibility at the trace size and the set that reads the scene's
/// depth into it, made again when either changes.
[[nodiscard]] bool EnsureTarget(DiligentBackendState& impl,
                                std::uint32_t width,
                                std::uint32_t height)
{
    auto& contact = impl.contactShadows;
    const auto depth = impl.hdrTarget.depth;
    if (contact.inputs.IsValid() && contact.width == width && contact.height == height &&
        contact.sceneDepth.index == depth.index &&
        contact.sceneDepth.generation == depth.generation)
        return true;

    ReleaseTargets(impl);
    auto& gfx = *impl.graphics;
    Gfx::TextureDesc desc{};
    desc.debugName = "ContactShadowVisibility";
    desc.width = width;
    desc.height = height;
    desc.format = Gfx::ResourceFormat::R8Unorm;
    desc.usage = Gfx::TextureUsageFlags::Storage | Gfx::TextureUsageFlags::Sampled;
    contact.visibility = gfx.CreateTexture(desc);
    if (contact.visibility.IsValid())
    {
        Gfx::GraphicsBindingSetDesc set{};
        set.debugName = "ContactShadowInputs";
        set.layout = contact.layout;
        for (const auto& [slot, texture] :
             {std::pair{kDepthSlot, depth}, std::pair{kVisibilitySlot, contact.visibility}})
        {
            Gfx::GraphicsBindingResourceRef ref{};
            ref.slot = slot;
            ref.stableId = slot + 1u;
            ref.kind = Gfx::GraphicsResourceKind::Texture;
            ref.handle = texture;
            set.resources.push_back(ref);
        }
        contact.inputs = gfx.CreateBindingSet(set);
    }
    if (!contact.inputs.IsValid())
    {
        LOG_CAT_ERROR(Render, "Contact shadows: failed to create the visibility or its set");
        ReleaseTargets(impl);
        return false;
    }
    contact.width = width;
    contact.height = height;
    contact.sceneDepth = depth;
    return true;
}

/// `direction` turned by the camera's view, as a unit vector.
[[nodiscard]] GpuFloat4 ToView(const ::SagaEngine::Math::Mat4& view,
                               const ::SagaEngine::Math::Vec3& direction) noexcept
{
    // Column-major: element (row r, column c) sits at c * 4 + r.
    const float* m = view.Data();
    const float in[3] = {direction.x, direction.y, direction.z};
    float out[3] = {};
    for (int r = 0; r < 3; ++r)
        out[r] = m[r] * in[0] + m[4 + r] * in[1] + m[8 + r] * in[2];
    const float length = std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
    if (length <= 0.0f)
        return {};
    return {out[0] / length, out[1] / length, out[2] / length, 0.0f};
}

} // namespace

bool PrepareContactShadows(DiligentBackendState& impl,
                           const Quality::ContactShadowQuality& quality,
                           const Scene::Camera& camera,
                           const ::SagaEngine::Math::Vec3& lightDirection,
                           ContactShadowFrame& frame)
{
    frame = {};
    const auto& scene = impl.hdrTarget;
    if (!quality.enabled || !impl.graphics || !scene.depth.IsValid())
        return false;
    frame.towardsSun = ToView(camera.view, -lightDirection);
    if (frame.towardsSun.x == 0.0f && frame.towardsSun.y == 0.0f && frame.towardsSun.z == 0.0f)
        return false;

    const std::uint32_t divisor = quality.halfResolution ? 2u : 1u;
    const std::uint32_t width = std::max((scene.width + divisor - 1u) / divisor, 1u);
    const std::uint32_t height = std::max((scene.height + divisor - 1u) / divisor, 1u);
    if (!EnsureSharedResources(impl) || !EnsureTarget(impl, width, height))
        return false;

    frame.active = true;
    frame.extent = {width, height};
    frame.scale = 1.0f / static_cast<float>(divisor);
    frame.steps = quality.steps;
    return true;
}

void AddContactShadowPass(DiligentBackendState& impl,
                          const ContactShadowFrame& frame,
                          RG::RGResourceId sceneDepth,
                          const Scene::Camera& camera)
{
    TraceConstants constants{};
    std::copy(camera.projection.Data(), camera.projection.Data() + 16, constants.proj.m);
    ::SagaEngine::Math::Mat4 invProj;
    if (!camera.projection.InverseChecked(invProj))
        invProj = ::SagaEngine::Math::Mat4::Identity();
    std::copy(invProj.Data(), invProj.Data() + 16, constants.invProj.m);
    constants.towardsSun = frame.towardsSun;
    constants.size = {static_cast<float>(frame.extent.width),
                      static_cast<float>(frame.extent.height),
                      static_cast<float>(impl.hdrTarget.width),
                      static_cast<float>(impl.hdrTarget.height)};
    constants.trace = {static_cast<float>(frame.steps), kRayLength, kThickness, 1.0f / frame.scale};

    auto& graph = impl.frameGraph;
    const auto visibility = graph.ImportTexture("ContactShadowVisibility",
                                                impl.contactShadows.visibility);
    graph.AddPass("ContactShadows",
                  {{sceneDepth, RG::RGAccess::Read}},
                  {{visibility, RG::RGAccess::Write}},
                  [&contact = impl.contactShadows,
                   &diagnostics = impl.currentFrameDiagnostics,
                   constants,
                   extent = frame.extent](RG::RGPassContext& context) {
                      SAGA_PROFILE_BLOCK("Render::ContactShadows");
                      auto& commands = context.Commands();
                      if (!commands.BeginComputePass())
                          return;
                      const bool ok = commands.SetPipeline(contact.pipeline) &&
                                      commands.SetBindingSet(contact.inputs) &&
                                      commands.SetConstants(kConstantsSlot, constants) &&
                                      commands.Dispatch((extent.width + 7u) / 8u,
                                                        (extent.height + 7u) / 8u,
                                                        1u);
                      if (commands.EndComputePass() && ok)
                      {
                          ++diagnostics.contactShadowPassExecuted;
                          diagnostics.contactShadowWidth = extent.width;
                          diagnostics.contactShadowHeight = extent.height;
                      }
                  });
}

Gfx::TextureHandle ContactShadowInput(const DiligentBackendState& impl) noexcept
{
    return impl.contactShadows.visibility.IsValid() ? impl.contactShadows.visibility
                                                    : impl.sceneDraws.contactShadowFallback;
}

void DestroyContactShadowResources(DiligentBackendState& impl, bool everything) noexcept
{
    ReleaseTargets(impl);
    if (!everything)
        return;
    auto& contact = impl.contactShadows;
    if (impl.graphics)
    {
        if (contact.pipeline.IsValid())
            impl.graphics->DestroyPipeline(contact.pipeline);
        if (contact.layout.IsValid())
            impl.graphics->DestroyBindingLayout(contact.layout);
        if (contact.shader.IsValid())
            impl.graphics->DestroyShader(contact.shader);
    }
    contact = {};
}

} // namespace SagaEngine::Render::Backend
