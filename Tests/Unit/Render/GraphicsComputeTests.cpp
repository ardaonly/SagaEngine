// SPDX-License-Identifier: MPL-2.0
/// @file GraphicsComputeTests.cpp
/// @brief Compute work on SagaGraphics without a GPU: storage textures,
///        compute pipelines, storage texture bindings and the recording and
///        submit rules of compute passes.

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"
#include "SagaEngine/Graphics/Bindings/GraphicsBindingValidation.h"
#include "SagaEngine/Graphics/Commands/GraphicsCommandList.h"

#include <gtest/gtest.h>

#include <array>
#include <variant>

namespace
{

namespace Graphics = SagaEngine::Graphics;

template <typename HandleT>
HandleT FakeHandle(std::uint32_t index = 1u)
{
    HandleT handle{};
    handle.index = index;
    handle.generation = 1u;
    return handle;
}

Graphics::RenderBackendDesc MakeHeadlessDesc() noexcept
{
    Graphics::RenderBackendDesc desc{};
    desc.headless = true;
    return desc;
}

Graphics::NullGraphicsBackend InitializedNullBackend()
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize({}, {}));
    return backend;
}

Graphics::GraphicsRenderPassDesc ColorPass(Graphics::TextureHandle target)
{
    Graphics::GraphicsRenderPassDesc desc{};
    desc.colorCount = 1u;
    desc.colors[0].target = target;
    return desc;
}

Graphics::PipelineHandle CreateNullPipeline(Graphics::NullGraphicsBackend& backend)
{
    Graphics::ShaderDesc vs{};
    vs.stage = Graphics::ShaderStage::Vertex;
    vs.byteSize = 32u;
    Graphics::ShaderDesc fs = vs;
    fs.stage = Graphics::ShaderStage::Fragment;
    Graphics::PipelineDesc desc{};
    desc.vertexShader = backend.CreateShader(vs);
    desc.fragmentShader = backend.CreateShader(fs);
    return backend.CreatePipeline(desc);
}

Graphics::PipelineHandle CreateNullComputePipeline(Graphics::NullGraphicsBackend& backend)
{
    Graphics::ShaderDesc cs{};
    cs.debugName = "cs";
    cs.stage = Graphics::ShaderStage::Compute;
    cs.byteSize = 32u;
    return backend.CreatePipeline(
        Graphics::MakeComputePipelineDesc("compute", backend.CreateShader(cs), {}));
}

} // namespace

TEST(GraphicsNullBackendResources, StorageTexturesArePlainImagesInStorageFormats)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    Graphics::TextureDesc desc{};
    desc.width = 64u;
    desc.height = 32u;
    desc.mipLevels = 7u;
    desc.format = Graphics::ResourceFormat::R32Float;
    desc.usage = Graphics::TextureUsageFlags::Storage | Graphics::TextureUsageFlags::Sampled;
    EXPECT_TRUE(Graphics::IsValidTextureUsage(desc));
    const auto texture = backend.CreateTexture(desc);
    ASSERT_TRUE(texture.IsValid());
    const auto query = backend.QueryResource(Graphics::GraphicsResourceKind::Texture, texture);
    EXPECT_TRUE(Graphics::HasFlag(query.textureUsage, Graphics::TextureUsageFlags::Storage));
    EXPECT_EQ(query.textureMipLevels, 7u);
    EXPECT_EQ(query.approximateBytes,
              0u + (64u * 32u + 32u * 16u + 16u * 8u + 8u * 4u + 4u * 2u + 2u * 1u + 1u * 1u) * 4u);

    for (const auto format : {Graphics::ResourceFormat::R8Unorm,
                              Graphics::ResourceFormat::R8Uint,
                              Graphics::ResourceFormat::R32Uint,
                              Graphics::ResourceFormat::Rgba8Unorm,
                              Graphics::ResourceFormat::Rgba16Float})
    {
        desc.format = format;
        EXPECT_TRUE(Graphics::IsValidTextureUsage(desc)) << static_cast<int>(format);
    }
    // sRGB, BGRA and depth formats cannot be written by a compute shader.
    for (const auto format : {Graphics::ResourceFormat::Rgba8UnormSrgb,
                              Graphics::ResourceFormat::Bgra8Unorm,
                              Graphics::ResourceFormat::Depth32Float})
    {
        desc.format = format;
        EXPECT_FALSE(Graphics::IsValidTextureUsage(desc)) << static_cast<int>(format);
    }
    desc.format = Graphics::ResourceFormat::R8Unorm;

    // Nor is a storage texture a target, a cube, an array or past its mips.
    auto target = desc;
    target.usage = target.usage | Graphics::TextureUsageFlags::RenderTarget;
    EXPECT_FALSE(Graphics::IsValidTextureUsage(target));
    auto cube = desc;
    cube.width = 32u;
    cube.dimension = Graphics::TextureDimension::Cube;
    cube.arrayLayers = 6u;
    EXPECT_FALSE(Graphics::IsValidTextureUsage(cube));
    auto mips = desc;
    mips.mipLevels = 8u;
    EXPECT_FALSE(Graphics::IsValidTextureUsage(mips));
    EXPECT_FALSE(backend.CreateTexture(mips).IsValid());

    EXPECT_EQ(Graphics::BytesPerPixel(Graphics::ResourceFormat::R8Uint), 1u);
    EXPECT_EQ(Graphics::BytesPerPixel(Graphics::ResourceFormat::R32Uint), 4u);
    EXPECT_TRUE(Graphics::IsIntegerFormat(Graphics::ResourceFormat::R8Uint));
    EXPECT_FALSE(Graphics::IsIntegerFormat(Graphics::ResourceFormat::R8Unorm));
}

TEST(GraphicsNullBackendResources, ComputePipelinesNameOnlyTheirShader)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));
    Graphics::ShaderDesc shader{};
    shader.byteSize = 32u;
    shader.stage = Graphics::ShaderStage::Compute;
    const auto compute = backend.CreateShader(shader);
    ASSERT_TRUE(compute.IsValid());

    auto desc = Graphics::MakeComputePipelineDesc("Compute", compute, {});
    EXPECT_TRUE(Graphics::IsComputePipeline(desc));
    EXPECT_TRUE(Graphics::IsValidComputePipelineDesc(desc));
    EXPECT_TRUE(backend.CreatePipeline(desc).IsValid());

    // Raster state has no place in a compute pipeline.
    auto withVertex = desc;
    withVertex.vertexShader = compute;
    EXPECT_FALSE(backend.CreatePipeline(withVertex).IsValid());
    auto withTarget = desc;
    withTarget.colorTargetCount = 1u;
    withTarget.colorFormat = Graphics::ResourceFormat::Rgba8Unorm;
    EXPECT_FALSE(backend.CreatePipeline(withTarget).IsValid());
    auto withDepth = desc;
    withDepth.depthTest = true;
    EXPECT_FALSE(backend.CreatePipeline(withDepth).IsValid());
    auto withLayout = desc;
    withLayout.vertexLayout.push_back({});
    EXPECT_FALSE(backend.CreatePipeline(withLayout).IsValid());
    EXPECT_EQ(backend.GetLastResourceFailure(),
              Graphics::GraphicsResourceFailure::InvalidPipelineDesc);
}

TEST(BindingLayout, StorageTexturesAreOneRequiredComputeElement)
{
    Graphics::GraphicsBindingLayoutSlot storage{};
    storage.slot = 3u;
    storage.stableId = 300u;
    storage.type = Graphics::GraphicsBindingType::StorageTexture;
    storage.stages = Graphics::kGraphicsShaderStageCompute;
    Graphics::GraphicsBindingLayoutDesc layout{};
    layout.slots.push_back(storage);
    EXPECT_TRUE(Graphics::ValidateGraphicsBindingLayout(layout).valid);
    EXPECT_EQ(Graphics::GraphicsStorageTextureName(3u), "SagaStorage3");

    const auto rejects = [&](auto change) {
        auto bad = layout;
        change(bad.slots[0]);
        return Graphics::ValidateGraphicsBindingLayout(bad).code ==
               Graphics::GraphicsBindingValidationCode::InvalidStorageTexture;
    };
    EXPECT_TRUE(rejects([](auto& slot) { slot.stages = Graphics::kGraphicsShaderStageFragment; }));
    EXPECT_TRUE(rejects([](auto& slot) { slot.arrayCount = 2u; }));
    EXPECT_TRUE(rejects([](auto& slot) { slot.required = false; }));
    EXPECT_TRUE(rejects([](auto& slot) { slot.pairedSamplerSlot = 4u; }));
}

TEST(GraphicsNullBackendResources, StorageTexturesMayBeVolumesOfOneMip)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    Graphics::TextureDesc desc{};
    desc.width = 16u;
    desc.height = 8u;
    desc.depth = 4u;
    desc.dimension = Graphics::TextureDimension::Texture3D;
    desc.format = Graphics::ResourceFormat::Rgba16Float;
    desc.usage = Graphics::TextureUsageFlags::Storage | Graphics::TextureUsageFlags::Sampled;
    EXPECT_TRUE(Graphics::IsValidTextureUsage(desc));
    const auto texture = backend.CreateTexture(desc);
    ASSERT_TRUE(texture.IsValid());
    const auto query = backend.QueryResource(Graphics::GraphicsResourceKind::Texture, texture);
    EXPECT_EQ(query.approximateBytes, 16u * 8u * 4u * 8u);

    // One mip, up to the most slices, never drawn into, and only a volume
    // has more than one slice.
    auto mips = desc;
    mips.mipLevels = 2u;
    EXPECT_FALSE(Graphics::IsValidTextureUsage(mips));
    auto deep = desc;
    deep.depth = Graphics::kMaxGraphicsTexture3DDepth + 1u;
    EXPECT_FALSE(Graphics::IsValidTextureUsage(deep));
    deep.depth = Graphics::kMaxGraphicsTexture3DDepth;
    EXPECT_TRUE(Graphics::IsValidTextureUsage(deep));
    auto target = desc;
    target.usage = Graphics::TextureUsageFlags::RenderTarget | Graphics::TextureUsageFlags::Sampled;
    EXPECT_FALSE(Graphics::IsValidTextureUsage(target));
    auto flat = desc;
    flat.dimension = Graphics::TextureDimension::Texture2D;
    EXPECT_FALSE(Graphics::IsValidTextureUsage(flat));
    EXPECT_FALSE(backend.CreateTexture(flat).IsValid());
}

TEST(BindingSet, StorageTexturesNameAMipOfAStorageTexture)
{
    Graphics::NullGraphicsBackend backend;
    ASSERT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    Graphics::GraphicsBindingLayoutSlot storage{};
    storage.slot = 0u;
    storage.stableId = 300u;
    storage.type = Graphics::GraphicsBindingType::StorageTexture;
    storage.stages = Graphics::kGraphicsShaderStageCompute;
    Graphics::GraphicsBindingLayoutDesc layoutDesc{};
    layoutDesc.slots.push_back(storage);
    Graphics::GraphicsBindingLayoutSlot sampled{};
    sampled.slot = 1u;
    sampled.stableId = 301u;
    sampled.type = Graphics::GraphicsBindingType::SampledTexture;
    sampled.stages = Graphics::kGraphicsShaderStageCompute;
    layoutDesc.slots.push_back(sampled);
    const auto layout = backend.CreateBindingLayout(layoutDesc);
    ASSERT_TRUE(layout.IsValid());

    Graphics::TextureDesc storageDesc{};
    storageDesc.width = 4u;
    storageDesc.height = 4u;
    storageDesc.format = Graphics::ResourceFormat::R32Float;
    storageDesc.mipLevels = 3u;
    storageDesc.usage = Graphics::TextureUsageFlags::Storage | Graphics::TextureUsageFlags::Sampled;
    const auto writable = backend.CreateTexture(storageDesc);
    Graphics::TextureDesc sampledDesc{};
    sampledDesc.width = 4u;
    sampledDesc.height = 4u;
    const auto sampledOnly = backend.CreateTexture(sampledDesc);
    ASSERT_TRUE(writable.IsValid());
    ASSERT_TRUE(sampledOnly.IsValid());

    const auto makeSet =
        [&](Graphics::TextureHandle target, std::uint16_t mip, std::uint16_t sampledMip) {
            Graphics::GraphicsBindingSetDesc set{};
            set.layout = layout;
            Graphics::GraphicsBindingResourceRef write{};
            write.slot = 0u;
            write.stableId = 300u;
            write.kind = Graphics::GraphicsResourceKind::Texture;
            write.handle = target;
            write.mipLevel = mip;
            set.resources.push_back(write);
            Graphics::GraphicsBindingResourceRef read{};
            read.slot = 1u;
            read.stableId = 301u;
            read.kind = Graphics::GraphicsResourceKind::Texture;
            read.handle = sampledOnly;
            read.mipLevel = sampledMip;
            set.resources.push_back(read);
            return set;
        };
    EXPECT_TRUE(backend.CreateBindingSet(makeSet(writable, 2u, 0u)).IsValid());
    // The mip must exist and the texture must be a storage texture; a mip on
    // any other slot type is a mistake.
    EXPECT_FALSE(backend.CreateBindingSet(makeSet(writable, 3u, 0u)).IsValid());
    EXPECT_FALSE(backend.CreateBindingSet(makeSet(sampledOnly, 0u, 0u)).IsValid());
    EXPECT_FALSE(backend.CreateBindingSet(makeSet(writable, 0u, 1u)).IsValid());
    EXPECT_EQ(backend.GetLastResourceFailure(),
              Graphics::GraphicsResourceFailure::InvalidBindingSetDesc);
}

TEST(GraphicsCommandList, AComputePassDispatchesAndDrawsNothing)
{
    Graphics::GraphicsCommandList list;
    ASSERT_TRUE(list.BeginComputePass());
    EXPECT_TRUE(list.IsComputePassOpen());
    EXPECT_FALSE(list.IsRenderPassOpen());
    // A dispatch needs a pipeline and at least one group on every axis.
    EXPECT_FALSE(list.Dispatch(4u, 4u));
    EXPECT_EQ(list.Diagnostics().lastError, Graphics::GraphicsCommandError::PipelineNotSet);
    ASSERT_TRUE(list.SetPipeline(FakeHandle<Graphics::PipelineHandle>()));
    ASSERT_TRUE(list.SetBindingSet(FakeHandle<Graphics::BindingSetHandle>()));
    ASSERT_TRUE(list.SetConstants(0u, std::array<float, 4>{}));
    EXPECT_FALSE(list.Dispatch(4u, 0u));
    EXPECT_EQ(list.Diagnostics().lastError, Graphics::GraphicsCommandError::EmptyDispatch);
    ASSERT_TRUE(list.Dispatch(4u, 2u));

    // Drawing state belongs to render passes.
    EXPECT_FALSE(list.SetVertexBuffer(FakeHandle<Graphics::BufferHandle>()));
    EXPECT_EQ(list.Diagnostics().lastError, Graphics::GraphicsCommandError::ComputePassOpen);
    EXPECT_FALSE(list.Draw({3u}));
    EXPECT_FALSE(list.EndRenderPass());
    EXPECT_EQ(list.Diagnostics().lastError, Graphics::GraphicsCommandError::ComputePassOpen);
    ASSERT_TRUE(list.EndComputePass());
    ASSERT_TRUE(list.Close());

    const auto commands = list.Commands();
    ASSERT_EQ(commands.size(), 6u);
    EXPECT_TRUE(std::holds_alternative<Graphics::BeginComputePassCommand>(commands[0]));
    const auto* dispatch = std::get_if<Graphics::DispatchCommand>(&commands[4]);
    ASSERT_NE(dispatch, nullptr);
    EXPECT_EQ(dispatch->groupCountX, 4u);
    EXPECT_EQ(dispatch->groupCountY, 2u);
    EXPECT_EQ(dispatch->groupCountZ, 1u);
    EXPECT_TRUE(std::holds_alternative<Graphics::EndComputePassCommand>(commands[5]));
    EXPECT_EQ(list.Diagnostics().computePassCount, 1u);
    EXPECT_EQ(list.Diagnostics().dispatchCount, 1u);
    EXPECT_EQ(list.Diagnostics().drawCount, 0u);
}

TEST(GraphicsCommandList, OnePassOfEitherKindIsOpenAtATime)
{
    Graphics::GraphicsCommandList list;
    EXPECT_FALSE(list.Dispatch(1u));
    EXPECT_EQ(list.Diagnostics().lastError, Graphics::GraphicsCommandError::ComputePassNotOpen);
    EXPECT_FALSE(list.EndComputePass());

    ASSERT_TRUE(list.BeginRenderPass(ColorPass(Graphics::SwapchainTextureHandle())));
    EXPECT_FALSE(list.BeginComputePass());
    EXPECT_EQ(list.Diagnostics().lastError, Graphics::GraphicsCommandError::RenderPassAlreadyOpen);
    EXPECT_FALSE(list.Dispatch(1u));
    ASSERT_TRUE(list.EndRenderPass());

    ASSERT_TRUE(list.BeginComputePass());
    EXPECT_FALSE(list.BeginRenderPass(ColorPass(Graphics::SwapchainTextureHandle())));
    EXPECT_FALSE(list.BeginTimingScope("Compute"));
    EXPECT_FALSE(list.GenerateMips(FakeHandle<Graphics::TextureHandle>()));
    EXPECT_FALSE(list.Close());
    EXPECT_EQ(list.Diagnostics().lastError, Graphics::GraphicsCommandError::RenderPassStillOpen);
    ASSERT_TRUE(list.EndComputePass());
    // The pipeline of one compute pass does not carry into the next.
    ASSERT_TRUE(list.BeginComputePass());
    EXPECT_FALSE(list.Dispatch(1u));
    EXPECT_EQ(list.Diagnostics().lastError, Graphics::GraphicsCommandError::PipelineNotSet);
    ASSERT_TRUE(list.EndComputePass());
    EXPECT_TRUE(list.Close());
}

TEST(GraphicsNullBackendSubmit, EachPassTakesPipelinesOfItsOwnKind)
{
    auto backend = InitializedNullBackend();
    const auto graphics = CreateNullPipeline(backend);
    const auto compute = CreateNullComputePipeline(backend);
    ASSERT_TRUE(graphics.IsValid());
    ASSERT_TRUE(compute.IsValid());
    EXPECT_TRUE(
        backend.QueryResource(Graphics::GraphicsResourceKind::Pipeline, compute).computePipeline);
    EXPECT_FALSE(
        backend.QueryResource(Graphics::GraphicsResourceKind::Pipeline, graphics).computePipeline);

    const auto submitCompute = [&](Graphics::PipelineHandle pipeline) {
        Graphics::GraphicsCommandList list;
        EXPECT_TRUE(list.BeginComputePass());
        EXPECT_TRUE(list.SetPipeline(pipeline));
        EXPECT_TRUE(list.Dispatch(8u, 8u));
        EXPECT_TRUE(list.EndComputePass());
        EXPECT_TRUE(list.Close());
        return backend.Submit(list);
    };
    EXPECT_TRUE(submitCompute(compute));
    EXPECT_EQ(backend.GetLastSubmitFailure(), Graphics::GraphicsSubmitFailure::None);
    EXPECT_FALSE(submitCompute(graphics));
    EXPECT_EQ(backend.GetLastSubmitFailure(),
              Graphics::GraphicsSubmitFailure::PipelineKindMismatch);

    Graphics::GraphicsCommandList draw;
    ASSERT_TRUE(draw.BeginRenderPass(ColorPass(backend.GetSwapchainTexture())));
    ASSERT_TRUE(draw.SetPipeline(compute));
    ASSERT_TRUE(draw.Draw({3u}));
    ASSERT_TRUE(draw.EndRenderPass());
    ASSERT_TRUE(draw.Close());
    EXPECT_FALSE(backend.Submit(draw));
    EXPECT_EQ(backend.GetLastSubmitFailure(),
              Graphics::GraphicsSubmitFailure::PipelineKindMismatch);
}
