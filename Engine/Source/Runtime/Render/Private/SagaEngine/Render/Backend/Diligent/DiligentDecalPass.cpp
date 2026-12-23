// SPDX-License-Identifier: MPL-2.0
/// @file DiligentDecalPass.cpp
/// @brief Decals: each Submit keeps the view's decals the camera can see,
///        copies their pictures into the layers of one texture array with
///        its mips, and packs their boxes and looks for the local light
///        pass, which writes them into the lights' texture and sorts them
///        into the view's clusters. The opaque draws then lay the decals of
///        their pixel's cluster over the surface before lighting it.

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace SagaEngine::Render::Backend
{

namespace
{

using Impl = DiligentBackendState;
using ::SagaEngine::Math::Mat4;
using ::SagaEngine::Math::Vec3;

// The copy reads the source as SagaTexture1 with its sampler in slot 2.
constexpr std::uint32_t kSourceSlot = 1u;
constexpr std::uint32_t kSourceSamplerSlot = 2u;

constexpr char kCopyPS[] = R"(
Texture2D    SagaTexture1;
SamplerState SagaTexture1_sampler;

struct FullscreenOutput
{
    float4 Pos : SV_POSITION;
    float2 UV  : TEXCOORD0;
};

// The source's own mips keep a large picture from shimmering when it is
// copied smaller.
float4 main(in FullscreenOutput In) : SV_Target
{
    return SagaTexture1.Sample(SagaTexture1_sampler, In.UV);
}
)";

[[nodiscard]] bool Same(const Gfx::GraphicsHandle& a, const Gfx::GraphicsHandle& b) noexcept
{
    return a.index == b.index && a.generation == b.generation;
}

[[nodiscard]] Gfx::TextureHandle AdapterTexture(const Impl& impl, TextureHandle handle) noexcept
{
    if (handle == TextureHandle::kInvalid)
        return {};
    const auto it = impl.textureCache.find(handle);
    return it != impl.textureCache.end() ? it->second.texture : Gfx::TextureHandle{};
}

void ResetPicture(Impl& impl, DecalResources::Picture& picture) noexcept
{
    if (impl.graphics && picture.set.IsValid())
        impl.graphics->DestroyBindingSet(picture.set);
    picture = {};
}

void DestroyPictures(Impl& impl) noexcept
{
    auto& decals = impl.decals;
    for (auto& picture : decals.layers)
        ResetPicture(impl, picture);
    if (impl.graphics && decals.pictures.IsValid())
        impl.graphics->DestroyTexture(decals.pictures);
    decals.pictures = {};
    decals.size = 0;
}

/// The copy's shader, layout, sampler and pipeline, made on first use. A
/// device that cannot make them is not asked again.
[[nodiscard]] bool EnsureCopy(Impl& impl)
{
    auto& decals = impl.decals;
    if (decals.copyPipeline.IsValid())
        return true;
    if (decals.failed || !impl.graphics || !impl.sceneDraws.fullscreenVS.IsValid())
        return false;
    auto& gfx = *impl.graphics;

    Gfx::ShaderDesc shader{};
    shader.debugName = "DecalCopy.ps";
    shader.sourceIdentity = "SagaEngine/Render/DecalCopy.ps";
    shader.stage = Gfx::ShaderStage::Fragment;
    shader.source = kCopyPS;
    decals.copyPS = gfx.CreateShader(shader);

    Gfx::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "DecalCopyLayout";
    Gfx::GraphicsBindingLayoutSlot texture{};
    texture.slot = kSourceSlot;
    texture.stableId = kSourceSlot + 1u;
    texture.type = Gfx::GraphicsBindingType::SampledTexture;
    texture.stages = Gfx::kGraphicsShaderStageFragment;
    texture.frequency = Gfx::GraphicsBindingFrequency::Material;
    texture.pairedSamplerSlot = kSourceSamplerSlot;
    layout.slots.push_back(texture);
    Gfx::GraphicsBindingLayoutSlot sampler{};
    sampler.slot = kSourceSamplerSlot;
    sampler.stableId = kSourceSamplerSlot + 1u;
    sampler.type = Gfx::GraphicsBindingType::Sampler;
    sampler.stages = Gfx::kGraphicsShaderStageFragment;
    sampler.frequency = Gfx::GraphicsBindingFrequency::Material;
    layout.slots.push_back(sampler);
    decals.copyLayout = gfx.CreateBindingLayout(layout);

    Gfx::SamplerDesc samplerDesc{};
    samplerDesc.debugName = "DecalCopySampler";
    decals.copySampler = gfx.CreateSampler(samplerDesc);

    if (decals.copyPS.IsValid() && decals.copyLayout.IsValid())
    {
        Gfx::PipelineDesc desc{};
        desc.debugName = "DecalCopy";
        desc.vertexShader = impl.sceneDraws.fullscreenVS;
        desc.fragmentShader = decals.copyPS;
        desc.colorFormat = Gfx::ResourceFormat::Rgba8UnormSrgb;
        desc.depthFormat = Gfx::ResourceFormat::Unknown;
        desc.depthTest = false;
        desc.depthWrite = false;
        desc.cullMode = Gfx::CullMode::None;
        desc.bindingLayout = decals.copyLayout;
        decals.copyPipeline = gfx.CreatePipeline(desc);
    }
    if (!decals.copyPipeline.IsValid() || !decals.copySampler.IsValid())
    {
        LOG_CAT_ERROR(Render, "Decals: failed to create the picture copy");
        DestroyDecalResources(impl);
        impl.decals.failed = true;
        return false;
    }
    return true;
}

/// The pictures' texture array at the quality's size, made again when the
/// size changes.
[[nodiscard]] bool EnsurePictures(Impl& impl, std::uint32_t size)
{
    auto& decals = impl.decals;
    if (decals.pictures.IsValid() && decals.size == size)
        return true;
    DestroyPictures(impl);
    Gfx::TextureDesc desc{};
    desc.debugName = "DecalPictures";
    desc.width = size;
    desc.height = size;
    desc.mipLevels = static_cast<std::uint16_t>(Gfx::FullMipChainLength(size, size));
    desc.arrayLayers = static_cast<std::uint16_t>(kSceneDecalPictures);
    desc.dimension = Gfx::TextureDimension::Texture2DArray;
    desc.format = Gfx::ResourceFormat::Rgba8UnormSrgb;
    desc.usage = Gfx::TextureUsageFlags::RenderTarget | Gfx::TextureUsageFlags::Sampled;
    decals.pictures = impl.graphics->CreateTexture(desc);
    if (!decals.pictures.IsValid())
    {
        LOG_CAT_ERROR(Render, "Decals: failed to create the pictures' texture array");
        return false;
    }
    decals.size = size;
    return true;
}

/// The layer that holds `source`'s picture, or the one it is to be copied
/// into: a free layer, or the one used longest ago that no decal of this
/// frame reads. Sets `copy` when the picture must be copied. Returns -1
/// when every layer is read this frame.
[[nodiscard]] int LayerFor(Impl& impl,
                           TextureHandle source,
                           Gfx::TextureHandle adapter,
                           bool& copy) noexcept
{
    auto& decals = impl.decals;
    copy = false;
    for (std::size_t i = 0; i < decals.layers.size(); ++i)
    {
        auto& picture = decals.layers[i];
        if (picture.source == source && Same(picture.copiedFrom, adapter))
        {
            picture.lastFrame = decals.frame;
            return static_cast<int>(i);
        }
    }
    int best = -1;
    std::uint64_t oldest = std::numeric_limits<std::uint64_t>::max();
    for (std::size_t i = 0; i < decals.layers.size(); ++i)
    {
        const auto& picture = decals.layers[i];
        if (picture.source == TextureHandle::kInvalid)
        {
            best = static_cast<int>(i);
            break;
        }
        if (picture.lastFrame < decals.frame && picture.lastFrame < oldest)
        {
            oldest = picture.lastFrame;
            best = static_cast<int>(i);
        }
    }
    if (best < 0)
        return -1;
    auto& picture = decals.layers[static_cast<std::size_t>(best)];
    ResetPicture(impl, picture);
    picture.source = source;
    picture.copiedFrom = adapter;
    picture.lastFrame = decals.frame;
    copy = true;
    return best;
}

/// Copies the pictures of `layers` from their sources and makes the
/// array's mips again. Forgets them when the copy fails.
[[nodiscard]] bool CopyPictures(Impl& impl, const std::vector<int>& layers)
{
    auto& decals = impl.decals;
    auto& gfx = *impl.graphics;
    Gfx::GraphicsCommandList list;
    bool ok = true;
    for (const int layer : layers)
    {
        auto& picture = decals.layers[static_cast<std::size_t>(layer)];
        Gfx::GraphicsBindingSetDesc setDesc{};
        setDesc.debugName = "DecalCopyInputs";
        setDesc.layout = decals.copyLayout;
        Gfx::GraphicsBindingResourceRef texture{};
        texture.slot = kSourceSlot;
        texture.stableId = kSourceSlot + 1u;
        texture.kind = Gfx::GraphicsResourceKind::Texture;
        texture.handle = picture.copiedFrom;
        setDesc.resources.push_back(texture);
        Gfx::GraphicsBindingResourceRef sampler{};
        sampler.slot = kSourceSamplerSlot;
        sampler.stableId = kSourceSamplerSlot + 1u;
        sampler.kind = Gfx::GraphicsResourceKind::Sampler;
        sampler.handle = decals.copySampler;
        setDesc.resources.push_back(sampler);
        picture.set = gfx.CreateBindingSet(setDesc);

        Gfx::GraphicsRenderPassDesc pass{};
        pass.colorCount = 1u;
        pass.colors[0].target = decals.pictures;
        pass.colors[0].load = Gfx::GraphicsLoadOp::DontCare;
        pass.colors[0].arrayLayer = static_cast<std::uint16_t>(layer);
        Gfx::GraphicsViewport viewport{};
        viewport.width = static_cast<float>(decals.size);
        viewport.height = static_cast<float>(decals.size);
        ok = ok && picture.set.IsValid() && list.BeginRenderPass(pass) &&
             list.SetViewport(viewport) && list.SetPipeline(decals.copyPipeline) &&
             list.SetBindingSet(picture.set) && list.Draw({3u, 1u, 0u, 0u}) && list.EndRenderPass();
    }
    ok = ok && list.GenerateMips(decals.pictures) && list.Close() && gfx.Submit(list);
    if (!ok)
    {
        LOG_CAT_ERROR(Render, "Decals: failed to copy a picture");
        for (const int layer : layers)
            ResetPicture(impl, decals.layers[static_cast<std::size_t>(layer)]);
    }
    return ok;
}

} // namespace

void PrepareDecals(Impl& impl,
                   const std::vector<Scene::DecalData>& list,
                   const Scene::Camera& camera)
{
    SAGA_PROFILE_BLOCK("Render::Decals");
    auto& decals = impl.decals;
    decals.count = 0;
    const auto& quality = impl.quality.applied.decals;
    if (!quality.enabled || list.empty() || !impl.graphics)
        return;
    auto& diag = impl.currentFrameDiagnostics;

    struct Candidate
    {
        std::uint32_t index = 0;
        float distanceSq = 0.0f;
        Vec3 center{};
        float radius = 0.0f;
        Mat4 toBox{};
        int layer = -1;
    };
    std::vector<Candidate> candidates;
    candidates.reserve(list.size());
    for (std::uint32_t i = 0; i < list.size(); ++i)
    {
        const auto& decal = list[i];
        Candidate candidate{};
        candidate.index = i;
        if (!(decal.color[3] > 0.0f) || !decal.transform.InverseChecked(candidate.toBox))
        {
            ++diag.decalsDropped;
            continue;
        }
        // Column-major: the box's axes are the first three columns.
        const float* m = decal.transform.Data();
        const float extent = m[0] * m[0] + m[1] * m[1] + m[2] * m[2] + m[4] * m[4] + m[5] * m[5] +
                             m[6] * m[6] + m[8] * m[8] + m[9] * m[9] + m[10] * m[10];
        candidate.center = {m[12], m[13], m[14]};
        candidate.radius = 0.5f * std::sqrt(extent);
        if (!std::isfinite(candidate.radius) || !std::isfinite(candidate.center.x) ||
            !std::isfinite(candidate.center.y) || !std::isfinite(candidate.center.z))
        {
            ++diag.decalsDropped;
            continue;
        }
        if (!camera.frustum.IntersectsSphere(candidate.center, candidate.radius))
            continue;
        candidate.distanceSq = (candidate.center - camera.position).LengthSq();
        candidates.push_back(candidate);
    }

    // The nearest are kept; they are then laid in the view's order.
    const std::size_t limit = std::min<std::size_t>(quality.maxDecals, kSceneMaxDecals);
    if (candidates.size() > limit)
    {
        std::nth_element(candidates.begin(),
                         candidates.begin() + static_cast<std::ptrdiff_t>(limit),
                         candidates.end(),
                         [](const Candidate& a, const Candidate& b) {
                             return a.distanceSq < b.distanceSq ||
                                    (a.distanceSq == b.distanceSq && a.index < b.index);
                         });
        diag.decalsDropped += static_cast<std::uint32_t>(candidates.size() - limit);
        candidates.resize(limit);
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.index < b.index;
    });

    // Each picture takes a layer; a decal whose picture cannot be kept, or
    // is not loaded, is left out.
    std::vector<int> copies;
    const bool wantsPictures = std::any_of(
        candidates.begin(), candidates.end(), [&](const auto& c) {
            return list[c.index].texture != TextureHandle::kInvalid;
        });
    const bool pictures = wantsPictures && EnsureCopy(impl) &&
                          EnsurePictures(impl, quality.textureSize);
    std::erase_if(candidates, [&](Candidate& candidate) {
        const auto source = list[candidate.index].texture;
        if (source == TextureHandle::kInvalid)
            return false;
        const auto adapter = AdapterTexture(impl, source);
        bool copy = false;
        candidate.layer = pictures && adapter.IsValid() ? LayerFor(impl, source, adapter, copy)
                                                        : -1;
        if (candidate.layer < 0)
        {
            ++diag.decalsDropped;
            return true;
        }
        if (copy)
            copies.push_back(candidate.layer);
        return false;
    });
    if (!copies.empty())
    {
        if (CopyPictures(impl, copies))
        {
            diag.decalPicturesCopied += static_cast<std::uint32_t>(copies.size());
        }
        else
        {
            std::erase_if(candidates, [&](const Candidate& candidate) {
                const bool lost = std::find(copies.begin(), copies.end(), candidate.layer) !=
                                  copies.end();
                diag.decalsDropped += lost ? 1u : 0u;
                return lost;
            });
        }
    }

    for (const auto& candidate : candidates)
    {
        const auto& decal = list[candidate.index];
        const std::size_t slot = decals.count++;
        const float* inv = candidate.toBox.Data();
        for (std::size_t row = 0; row < 3u; ++row)
            decals.boxes[4u * slot + row] = {inv[row], inv[4 + row], inv[8 + row], inv[12 + row]};
        decals.boxes[4u * slot + 3u] = {
            candidate.center.x, candidate.center.y, candidate.center.z, candidate.radius};
        decals.looks[2u * slot] = {decal.color[0], decal.color[1], decal.color[2], decal.color[3]};
        decals.looks[2u * slot + 1u] = {
            static_cast<float>(candidate.layer),
            decal.roughness < 0.0f ? -1.0f : std::clamp(decal.roughness, 0.0f, 1.0f),
            decal.metallic < 0.0f ? -1.0f : std::clamp(decal.metallic, 0.0f, 1.0f),
            std::clamp(decal.angleFade, -1.0f, 0.8f)};
    }
    diag.decalsDrawn += decals.count;
}

Gfx::TextureHandle DecalPictureInput(const DiligentBackendState& impl) noexcept
{
    return impl.decals.pictures.IsValid() ? impl.decals.pictures : impl.sceneDraws.decalFallback;
}

void ForgetDecalTexture(DiligentBackendState& impl, TextureHandle texture) noexcept
{
    for (auto& picture : impl.decals.layers)
    {
        if (picture.source == texture)
            ResetPicture(impl, picture);
    }
}

void DestroyDecalResources(DiligentBackendState& impl) noexcept
{
    auto& decals = impl.decals;
    DestroyPictures(impl);
    if (impl.graphics)
    {
        auto& gfx = *impl.graphics;
        if (decals.copyPipeline.IsValid())
            gfx.DestroyPipeline(decals.copyPipeline);
        if (decals.copyLayout.IsValid())
            gfx.DestroyBindingLayout(decals.copyLayout);
        if (decals.copySampler.IsValid())
            gfx.DestroySampler(decals.copySampler);
        if (decals.copyPS.IsValid())
            gfx.DestroyShader(decals.copyPS);
    }
    const auto frame = decals.frame;
    decals = {};
    decals.frame = frame;
}

} // namespace SagaEngine::Render::Backend
