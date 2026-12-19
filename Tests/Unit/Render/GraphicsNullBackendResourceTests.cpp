// SPDX-License-Identifier: MPL-2.0
/// @file GraphicsNullBackendResourceTests.cpp
/// @brief R4A resource validation and accounting tests for NullGraphicsBackend.

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace
{

namespace Graphics = SagaEngine::Graphics;

static_assert(!std::is_copy_constructible_v<Graphics::NullGraphicsBackend>);
static_assert(!std::is_copy_assignable_v<Graphics::NullGraphicsBackend>);
static_assert(std::is_move_constructible_v<Graphics::NullGraphicsBackend>);
static_assert(std::is_move_assignable_v<Graphics::NullGraphicsBackend>);
static_assert(
    std::is_nothrow_move_constructible_v<Graphics::NullGraphicsBackend>);
static_assert(
    std::is_nothrow_move_assignable_v<Graphics::NullGraphicsBackend>);
static_assert(std::is_destructible_v<Graphics::NullGraphicsBackend>);

Graphics::RenderBackendDesc MakeHeadlessDesc() noexcept
{
    Graphics::RenderBackendDesc desc{};
    desc.headless = true;
    return desc;
}

Graphics::TextureDesc MakeTextureDesc() noexcept
{
    Graphics::TextureDesc desc{};
    desc.width = 4u;
    desc.height = 4u;
    desc.format = Graphics::ResourceFormat::Rgba8Unorm;
    return desc;
}

Graphics::BufferDesc MakeBufferDesc() noexcept
{
    Graphics::BufferDesc desc{};
    desc.sizeBytes = 128u;
    return desc;
}

Graphics::ShaderDesc MakeShaderDesc() noexcept
{
    Graphics::ShaderDesc desc{};
    desc.byteSize = 32u;
    return desc;
}

template <std::size_t N>
Graphics::GraphicsDataView MakeDataView(
    const std::array<std::uint8_t, N>& data) noexcept
{
    return {data.data(), static_cast<std::uint64_t>(data.size()), 0u, 0u};
}

TEST(GraphicsNullBackendResources, ValidatesTextureAndBufferDescriptors)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    auto texture = MakeTextureDesc();
    texture.width = 0u;
    EXPECT_FALSE(backend.CreateTexture(texture).IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidTextureDesc);

    texture = MakeTextureDesc();
    texture.format = Graphics::ResourceFormat::Unknown;
    EXPECT_FALSE(backend.CreateTexture(texture).IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidTextureDesc);

    Graphics::BufferDesc buffer{};
    EXPECT_FALSE(backend.CreateBuffer(buffer).IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidBufferDesc);

    const auto report = backend.GetResourceMemoryReport();
    EXPECT_EQ(report.liveTextureCount, 0u);
    EXPECT_EQ(report.liveBufferCount, 0u);
    EXPECT_EQ(report.totalLiveBytes, 0u);
    EXPECT_EQ(report.failedCreateCount, 3u);
}

TEST(GraphicsNullBackendResources, RejectsInvalidDescriptions)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    Graphics::ShaderDesc shader{};
    EXPECT_FALSE(backend.CreateShader(shader).IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidShaderDesc);

    shader = MakeShaderDesc();
    shader.stage = static_cast<Graphics::ShaderStage>(255);
    EXPECT_FALSE(backend.CreateShader(shader).IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidShaderDesc);

    Graphics::PipelineDesc pipeline{};
    pipeline.colorTargetCount = 0u;
    EXPECT_FALSE(backend.CreatePipeline(pipeline).IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidPipelineDesc);

    pipeline = {};
    pipeline.topology = static_cast<Graphics::PrimitiveTopology>(255);
    EXPECT_FALSE(backend.CreatePipeline(pipeline).IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidPipelineDesc);

    Graphics::SamplerDesc sampler{};
    sampler.minFilter = static_cast<Graphics::FilterMode>(255);
    EXPECT_FALSE(backend.CreateSampler(sampler).IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidSamplerDesc);

    EXPECT_EQ(backend.GetResourceMemoryReport().failedCreateCount, 5u);
}

TEST(GraphicsNullBackendResources, RejectsDescriptorRangeAndEnumEdges)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    auto texture = MakeTextureDesc();
    texture.depth = 0u;
    EXPECT_FALSE(backend.CreateTexture(texture).IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidTextureDesc);

    texture = MakeTextureDesc();
    texture.mipLevels = 0u;
    EXPECT_FALSE(backend.CreateTexture(texture).IsValid());

    texture = MakeTextureDesc();
    texture.arrayLayers = 0u;
    EXPECT_FALSE(backend.CreateTexture(texture).IsValid());

    texture = MakeTextureDesc();
    texture.format = static_cast<Graphics::ResourceFormat>(255);
    EXPECT_FALSE(backend.CreateTexture(texture).IsValid());

    auto pipeline = Graphics::PipelineDesc{};
    pipeline.colorTargetCount = 9u;
    EXPECT_FALSE(backend.CreatePipeline(pipeline).IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidPipelineDesc);

    pipeline = {};
    pipeline.colorFormat = static_cast<Graphics::ResourceFormat>(255);
    EXPECT_FALSE(backend.CreatePipeline(pipeline).IsValid());

    pipeline = {};
    pipeline.depthFormat = Graphics::ResourceFormat::Unknown;
    EXPECT_FALSE(backend.CreatePipeline(pipeline).IsValid());

    auto sampler = Graphics::SamplerDesc{};
    sampler.magFilter = static_cast<Graphics::FilterMode>(255);
    EXPECT_FALSE(backend.CreateSampler(sampler).IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidSamplerDesc);

    sampler = {};
    sampler.addressV = static_cast<Graphics::AddressMode>(255);
    EXPECT_FALSE(backend.CreateSampler(sampler).IsValid());

    sampler = {};
    sampler.addressW = static_cast<Graphics::AddressMode>(255);
    EXPECT_FALSE(backend.CreateSampler(sampler).IsValid());

    const auto report = backend.GetResourceMemoryReport();
    EXPECT_EQ(report.failedCreateCount, 10u);
    EXPECT_EQ(report.totalLiveBytes, 0u);
}

TEST(GraphicsNullBackendResources, PipelinesWithoutDepthMustNotTestOrWriteIt)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    auto pipeline = Graphics::PipelineDesc{};
    pipeline.depthFormat = Graphics::ResourceFormat::Unknown;
    pipeline.depthTest = false;
    pipeline.depthWrite = true;
    EXPECT_FALSE(backend.CreatePipeline(pipeline).IsValid());

    pipeline.depthTest = true;
    pipeline.depthWrite = false;
    EXPECT_FALSE(backend.CreatePipeline(pipeline).IsValid());

    pipeline.depthTest = false;
    pipeline.depthWrite = false;
    EXPECT_TRUE(backend.CreatePipeline(pipeline).IsValid());

    EXPECT_TRUE(Graphics::IsValidPipelineDepth(pipeline));
    pipeline.depthFormat = static_cast<Graphics::ResourceFormat>(255);
    EXPECT_FALSE(Graphics::IsValidPipelineDepth(pipeline));
}

TEST(GraphicsNullBackendResources, DepthCompareIsLessOrLessEqual)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    auto pipeline = Graphics::PipelineDesc{};
    EXPECT_EQ(pipeline.depthCompare, Graphics::DepthCompare::Less);
    pipeline.depthCompare = Graphics::DepthCompare::LessEqual;
    EXPECT_TRUE(backend.CreatePipeline(pipeline).IsValid());

    pipeline.depthCompare = static_cast<Graphics::DepthCompare>(7);
    EXPECT_FALSE(Graphics::IsValidPipelineDepth(pipeline));
    EXPECT_FALSE(backend.CreatePipeline(pipeline).IsValid());
}

TEST(GraphicsNullBackendResources, TextureArraysHoldOneToSixtyFourLayers)
{
    Graphics::TextureDesc desc{};
    desc.width = 64u;
    desc.height = 64u;
    desc.dimension = Graphics::TextureDimension::Texture2DArray;
    desc.format = Graphics::ResourceFormat::Depth32Float;
    desc.usage = Graphics::TextureUsageFlags::DepthStencil | Graphics::TextureUsageFlags::Sampled;
    desc.arrayLayers = 1u;
    EXPECT_TRUE(Graphics::IsValidTextureUsage(desc));
    desc.arrayLayers = Graphics::kMaxGraphicsTextureArrayLayers;
    EXPECT_TRUE(Graphics::IsValidTextureUsage(desc));
    desc.arrayLayers = Graphics::kMaxGraphicsTextureArrayLayers + 1u;
    EXPECT_FALSE(Graphics::IsValidTextureUsage(desc));

    // Color arrays are targets too; a packed depth-stencil array still
    // cannot be sampled.
    desc.arrayLayers = 4u;
    desc.format = Graphics::ResourceFormat::Depth24Stencil8;
    EXPECT_FALSE(Graphics::IsValidTextureUsage(desc));
    desc.format = Graphics::ResourceFormat::Rgba16Float;
    desc.usage = Graphics::TextureUsageFlags::RenderTarget | Graphics::TextureUsageFlags::Sampled;
    EXPECT_TRUE(Graphics::IsValidTextureUsage(desc));
}

TEST(GraphicsNullBackendResources, DepthOnlyPipelinesNameNoColorTarget)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    auto pipeline = Graphics::PipelineDesc{};
    pipeline.colorTargetCount = 0u;
    pipeline.colorFormat = Graphics::ResourceFormat::Unknown;
    pipeline.depthFormat = Graphics::ResourceFormat::Depth32Float;
    pipeline.cullMode = Graphics::CullMode::Front;
    pipeline.slopeScaledDepthBias = 1.5f;
    EXPECT_TRUE(Graphics::IsValidPipelineTargets(pipeline));
    EXPECT_TRUE(backend.CreatePipeline(pipeline).IsValid());

    // A depth-only pipeline still needs a depth attachment to write.
    pipeline.depthFormat = Graphics::ResourceFormat::Unknown;
    pipeline.depthTest = false;
    pipeline.depthWrite = false;
    EXPECT_FALSE(Graphics::IsValidPipelineTargets(pipeline));
    EXPECT_FALSE(backend.CreatePipeline(pipeline).IsValid());

    pipeline = Graphics::PipelineDesc{};
    pipeline.colorTargetCount = 0u;
    pipeline.colorFormat = Graphics::ResourceFormat::Unknown;
    pipeline.cullMode = static_cast<Graphics::CullMode>(255);
    EXPECT_FALSE(backend.CreatePipeline(pipeline).IsValid());

    pipeline.cullMode = Graphics::CullMode::Back;
    pipeline.slopeScaledDepthBias = -1.0f;
    EXPECT_FALSE(backend.CreatePipeline(pipeline).IsValid());

    // A color pipeline cannot name Unknown as its color format.
    pipeline = Graphics::PipelineDesc{};
    pipeline.colorFormat = Graphics::ResourceFormat::Unknown;
    EXPECT_FALSE(Graphics::IsValidPipelineTargets(pipeline));
    EXPECT_FALSE(backend.CreatePipeline(pipeline).IsValid());
}

TEST(GraphicsNullBackendResources, SamplerAnisotropyStaysInRange)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    Graphics::SamplerDesc sampler{};
    sampler.maxAnisotropy = 8u;
    EXPECT_TRUE(backend.CreateSampler(sampler).IsValid());

    sampler.maxAnisotropy = 0u;
    EXPECT_FALSE(backend.CreateSampler(sampler).IsValid());

    sampler.maxAnisotropy = 17u;
    EXPECT_FALSE(backend.CreateSampler(sampler).IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidSamplerDesc);
}

TEST(GraphicsNullBackendResources, ComparisonSamplersTakeNoAnisotropy)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    Graphics::SamplerDesc sampler{};
    sampler.compare = Graphics::SamplerCompare::LessEqual;
    EXPECT_TRUE(backend.CreateSampler(sampler).IsValid());
    sampler.compare = Graphics::SamplerCompare::GreaterEqual;
    EXPECT_TRUE(backend.CreateSampler(sampler).IsValid());

    sampler.maxAnisotropy = 4u;
    EXPECT_FALSE(backend.CreateSampler(sampler).IsValid());

    sampler.maxAnisotropy = 1u;
    sampler.compare = static_cast<Graphics::SamplerCompare>(9);
    EXPECT_FALSE(backend.CreateSampler(sampler).IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidSamplerDesc);
}

TEST(GraphicsNullBackendResources, TracksLiveAndPeakMemory)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    const auto texture = backend.CreateTexture(MakeTextureDesc());
    const auto buffer = backend.CreateBuffer(MakeBufferDesc());
    const auto shader = backend.CreateShader(MakeShaderDesc());
    const auto pipeline = backend.CreatePipeline({});
    const auto sampler = backend.CreateSampler({});

    EXPECT_TRUE(texture.IsValid());
    EXPECT_TRUE(buffer.IsValid());
    EXPECT_TRUE(shader.IsValid());
    EXPECT_TRUE(pipeline.IsValid());
    EXPECT_TRUE(sampler.IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::None);

    auto report = backend.GetResourceMemoryReport();
    EXPECT_EQ(report.liveTextureCount, 1u);
    EXPECT_EQ(report.liveBufferCount, 1u);
    EXPECT_EQ(report.liveShaderCount, 1u);
    EXPECT_EQ(report.livePipelineCount, 1u);
    EXPECT_EQ(report.liveSamplerCount, 1u);
    EXPECT_EQ(report.textureBytes, 64u);
    EXPECT_EQ(report.bufferBytes, 128u);
    EXPECT_EQ(report.shaderBytes, 32u);
    EXPECT_EQ(report.pipelineBytes, 0u);
    EXPECT_EQ(report.samplerBytes, 0u);
    EXPECT_EQ(report.totalLiveBytes, 224u);
    EXPECT_EQ(report.peakLiveBytes, 224u);

    backend.DestroyBuffer(buffer);
    report = backend.GetResourceMemoryReport();
    EXPECT_EQ(report.liveBufferCount, 0u);
    EXPECT_EQ(report.bufferBytes, 0u);
    EXPECT_EQ(report.totalLiveBytes, 96u);
    EXPECT_EQ(report.peakLiveBytes, 224u);
}

TEST(GraphicsNullBackendResources, StaleDoubleAndInvalidDestroyAreNoOps)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    const auto first = backend.CreateTexture(MakeTextureDesc());
    ASSERT_TRUE(first.IsValid());
    backend.DestroyTexture(first);

    const auto afterFirstDestroy = backend.GetResourceMemoryReport();
    EXPECT_EQ(afterFirstDestroy.liveTextureCount, 0u);
    EXPECT_EQ(afterFirstDestroy.totalLiveBytes, 0u);
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::None);

    backend.DestroyTexture({});
    backend.DestroyTexture(first);
    backend.DestroyTexture(first);

    const auto afterNoOps = backend.GetResourceMemoryReport();
    EXPECT_EQ(afterNoOps.liveTextureCount, 0u);
    EXPECT_EQ(afterNoOps.totalLiveBytes, 0u);
    EXPECT_EQ(afterNoOps.failedCreateCount, 0u);
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::None);

    const auto second = backend.CreateTexture(MakeTextureDesc());
    ASSERT_TRUE(second.IsValid());
    EXPECT_EQ(second.index, first.index);
    EXPECT_EQ(second.generation, first.generation + 1u);

    backend.DestroyTexture(first);
    EXPECT_EQ(backend.GetResourceMemoryReport().liveTextureCount, 1u);
}

TEST(GraphicsNullBackendResources, ShutdownClearsLiveResources)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    EXPECT_TRUE(backend.CreateTexture(MakeTextureDesc()).IsValid());
    EXPECT_TRUE(backend.CreateBuffer(MakeBufferDesc()).IsValid());
    ASSERT_NE(backend.GetResourceMemoryReport().totalLiveBytes, 0u);

    backend.Shutdown();

    const auto leakSummary = backend.GetLastShutdownResourceLeakSummary();
    EXPECT_TRUE(leakSummary.hadLiveResources);
    EXPECT_EQ(leakSummary.leakedTextureCount, 1u);
    EXPECT_EQ(leakSummary.leakedBufferCount, 1u);
    EXPECT_EQ(leakSummary.textureBytes, 64u);
    EXPECT_EQ(leakSummary.bufferBytes, 128u);
    EXPECT_EQ(leakSummary.totalLeakedBytes, 192u);

    const auto report = backend.GetResourceMemoryReport();
    EXPECT_EQ(report.liveTextureCount, 0u);
    EXPECT_EQ(report.liveBufferCount, 0u);
    EXPECT_EQ(report.totalLiveBytes, 0u);
    EXPECT_NE(report.peakLiveBytes, 0u);
    EXPECT_EQ(backend.GetStatus().health, Graphics::RenderBackendHealth::Shutdown);

    backend.DestroyTexture({});
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::None);
}

TEST(GraphicsNullBackendResources, DestroyNoOpsDoNotUpdateFailure)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    const auto texture = backend.CreateTexture(MakeTextureDesc());
    ASSERT_TRUE(texture.IsValid());
    backend.DestroyTexture(texture);

    auto replacement = backend.CreateTexture(MakeTextureDesc());
    ASSERT_TRUE(replacement.IsValid());
    ASSERT_NE(replacement.generation, texture.generation);
    backend.DestroyTexture(texture);
    backend.DestroyTexture({});
    backend.DestroyTexture(replacement);
    backend.DestroyTexture(replacement);
    backend.Shutdown();
    backend.DestroyTexture(replacement);

    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::None);
    EXPECT_EQ(backend.GetResourceMemoryReport().failedCreateCount, 0u);
}

TEST(GraphicsNullBackendResources, RegisteredHandlesReportBackingState)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    const auto texture = backend.CreateTexture(MakeTextureDesc());
    const auto buffer = backend.CreateBuffer(MakeBufferDesc());
    ASSERT_TRUE(texture.IsValid());
    ASSERT_TRUE(buffer.IsValid());

    EXPECT_EQ(
        backend.GetTextureBackingForTesting(texture),
        Graphics::GraphicsResourceBacking::RegisteredOnly);
    EXPECT_EQ(
        backend.GetBufferBackingForTesting(buffer),
        Graphics::GraphicsResourceBacking::RegisteredOnly);
    EXPECT_EQ(
        backend.GetTextureBackingForTesting({}),
        Graphics::GraphicsResourceBacking::Invalid);

    backend.DestroyTexture(texture);
    EXPECT_EQ(
        backend.GetTextureBackingForTesting(texture),
        Graphics::GraphicsResourceBacking::Invalid);

    const auto nextTexture = backend.CreateTexture(MakeTextureDesc());
    ASSERT_TRUE(nextTexture.IsValid());
    backend.Shutdown();
    EXPECT_EQ(
        backend.GetTextureBackingForTesting(nextTexture),
        Graphics::GraphicsResourceBacking::Invalid);
}

TEST(GraphicsNullBackendResources, QueryHelpersReportLiveKindAndBytes)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    auto textureDesc = MakeTextureDesc();
    textureDesc.debugName = "albedo";
    auto bufferDesc = MakeBufferDesc();
    bufferDesc.debugName = "vertices";
    auto shaderDesc = MakeShaderDesc();
    shaderDesc.debugName = "solid-vs";
    Graphics::PipelineDesc pipelineDesc{};
    pipelineDesc.debugName = "opaque-pipeline";
    Graphics::SamplerDesc samplerDesc{};
    samplerDesc.debugName = "linear-clamp";

    const auto texture = backend.CreateTexture(textureDesc);
    const auto buffer = backend.CreateBuffer(bufferDesc);
    const auto shader = backend.CreateShader(shaderDesc);
    const auto pipeline = backend.CreatePipeline(pipelineDesc);
    const auto sampler = backend.CreateSampler(samplerDesc);
    ASSERT_TRUE(texture.IsValid());
    ASSERT_TRUE(buffer.IsValid());
    ASSERT_TRUE(shader.IsValid());
    ASSERT_TRUE(pipeline.IsValid());
    ASSERT_TRUE(sampler.IsValid());

    auto query = backend.QueryTextureForTesting(texture);
    EXPECT_TRUE(query.live);
    EXPECT_EQ(query.kind, Graphics::GraphicsResourceKind::Texture);
    EXPECT_EQ(query.backing, Graphics::GraphicsResourceBacking::RegisteredOnly);
    EXPECT_EQ(query.approximateBytes, 64u);
    EXPECT_EQ(query.debugName, "albedo");

    query = backend.QueryResource(
        Graphics::GraphicsResourceKind::Texture,
        texture);
    EXPECT_TRUE(query.live);
    EXPECT_EQ(query.kind, Graphics::GraphicsResourceKind::Texture);
    EXPECT_EQ(query.debugName, "albedo");

    query = backend.QueryBufferForTesting(buffer);
    EXPECT_TRUE(query.live);
    EXPECT_EQ(query.kind, Graphics::GraphicsResourceKind::Buffer);
    EXPECT_EQ(query.backing, Graphics::GraphicsResourceBacking::RegisteredOnly);
    EXPECT_EQ(query.approximateBytes, 128u);
    EXPECT_EQ(query.debugName, "vertices");

    query = backend.QueryShaderForTesting(shader);
    EXPECT_TRUE(query.live);
    EXPECT_EQ(query.kind, Graphics::GraphicsResourceKind::Shader);
    EXPECT_EQ(query.backing, Graphics::GraphicsResourceBacking::RegisteredOnly);
    EXPECT_EQ(query.approximateBytes, 32u);
    EXPECT_EQ(query.debugName, "solid-vs");

    query = backend.QueryPipelineForTesting(pipeline);
    EXPECT_TRUE(query.live);
    EXPECT_EQ(query.kind, Graphics::GraphicsResourceKind::Pipeline);
    EXPECT_EQ(query.backing, Graphics::GraphicsResourceBacking::RegisteredOnly);
    EXPECT_EQ(query.approximateBytes, 0u);
    EXPECT_EQ(query.debugName, "opaque-pipeline");

    query = backend.QuerySamplerForTesting(sampler);
    EXPECT_TRUE(query.live);
    EXPECT_EQ(query.kind, Graphics::GraphicsResourceKind::Sampler);
    EXPECT_EQ(query.backing, Graphics::GraphicsResourceBacking::RegisteredOnly);
    EXPECT_EQ(query.approximateBytes, 0u);
    EXPECT_EQ(query.debugName, "linear-clamp");

    backend.DestroyBuffer(buffer);
    query = backend.QueryBufferForTesting(buffer);
    EXPECT_FALSE(query.live);
    EXPECT_EQ(query.kind, Graphics::GraphicsResourceKind::Invalid);
    EXPECT_EQ(query.backing, Graphics::GraphicsResourceBacking::Invalid);

    backend.Shutdown();
    query = backend.QueryTextureForTesting(texture);
    EXPECT_FALSE(query.live);
    EXPECT_EQ(query.approximateBytes, 0u);
}

TEST(GraphicsNullBackendResources, CreateRequiresInitializedBackend)
{
    Graphics::NullGraphicsBackend backend;

    EXPECT_FALSE(backend.CreateTexture(MakeTextureDesc()).IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::BackendNotInitialized);

    const auto report = backend.GetResourceMemoryReport();
    EXPECT_EQ(report.failedCreateCount, 1u);
    EXPECT_EQ(report.totalLiveBytes, 0u);
}

TEST(GraphicsNullBackendResources, InitialTextureDataRequiresFullMip0Payload)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    std::array<std::uint8_t, 64> pixels{};
    const auto texture =
        backend.CreateTexture(MakeTextureDesc(), MakeDataView(pixels));
    ASSERT_TRUE(texture.IsValid());

    const auto report = backend.GetResourceMemoryReport();
    EXPECT_EQ(report.liveTextureCount, 1u);
    EXPECT_EQ(report.textureBytes, 64u);
    EXPECT_EQ(report.totalLiveBytes, 64u);
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::None);
}

TEST(GraphicsNullBackendResources, RejectsPartialTextureInitialData)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    std::array<std::uint8_t, 63> pixels{};
    EXPECT_FALSE(
        backend.CreateTexture(MakeTextureDesc(), MakeDataView(pixels))
            .IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidInitialData);
    EXPECT_EQ(backend.GetResourceMemoryReport().totalLiveBytes, 0u);
}

TEST(GraphicsNullBackendResources, RejectsOversizedTextureInitialData)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    std::array<std::uint8_t, 65> pixels{};
    EXPECT_FALSE(
        backend.CreateTexture(MakeTextureDesc(), MakeDataView(pixels))
            .IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidInitialData);
}

TEST(GraphicsNullBackendResources, RejectsInvalidTexturePitch)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    std::array<std::uint8_t, 64> pixels{};
    Graphics::GraphicsDataView rowPitchTooSmall{
        pixels.data(),
        static_cast<std::uint64_t>(pixels.size()),
        15u,
        0u,
    };
    EXPECT_FALSE(
        backend.CreateTexture(MakeTextureDesc(), rowPitchTooSmall).IsValid());

    Graphics::GraphicsDataView slicePitchTooSmall{
        pixels.data(),
        static_cast<std::uint64_t>(pixels.size()),
        16u,
        63u,
    };
    EXPECT_FALSE(
        backend.CreateTexture(MakeTextureDesc(), slicePitchTooSmall).IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidInitialData);
}

TEST(GraphicsNullBackendResources, RejectsNullPointerWithNonZeroInitialDataSize)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    Graphics::GraphicsDataView invalidView{};
    invalidView.sizeBytes = 64u;
    EXPECT_FALSE(
        backend.CreateTexture(MakeTextureDesc(), invalidView).IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidInitialData);
}

TEST(GraphicsNullBackendResources, EmptyInitialDataWithNonNullPointerIsValid)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    std::array<std::uint8_t, 1> byte{};
    Graphics::GraphicsDataView emptyView{byte.data(), 0u, 0u, 0u};
    EXPECT_TRUE(backend.CreateTexture(MakeTextureDesc(), emptyView).IsValid());
    EXPECT_TRUE(backend.CreateBuffer(MakeBufferDesc(), emptyView).IsValid());
}

TEST(GraphicsNullBackendResources, InitialBufferDataRejectsOversizedPayload)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    std::array<std::uint8_t, 128> validBytes{};
    EXPECT_TRUE(
        backend.CreateBuffer(MakeBufferDesc(), MakeDataView(validBytes))
            .IsValid());

    std::array<std::uint8_t, 129> oversizedBytes{};
    EXPECT_FALSE(
        backend.CreateBuffer(MakeBufferDesc(), MakeDataView(oversizedBytes))
            .IsValid());
    EXPECT_EQ(
        backend.GetLastResourceFailure(),
        Graphics::GraphicsResourceFailure::InvalidInitialData);
}

TEST(GraphicsNullBackendResources, DestroyAndShutdownClearInitialDataResources)
{
    Graphics::NullGraphicsBackend backend;
    EXPECT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    std::array<std::uint8_t, 64> pixels{};
    const auto texture =
        backend.CreateTexture(MakeTextureDesc(), MakeDataView(pixels));
    ASSERT_TRUE(texture.IsValid());
    backend.DestroyTexture(texture);
    EXPECT_EQ(backend.GetResourceMemoryReport().liveTextureCount, 0u);

    EXPECT_TRUE(
        backend.CreateTexture(MakeTextureDesc(), MakeDataView(pixels))
            .IsValid());
    backend.Shutdown();
    EXPECT_EQ(backend.GetResourceMemoryReport().liveTextureCount, 0u);
    EXPECT_EQ(backend.GetResourceMemoryReport().totalLiveBytes, 0u);
}

TEST(GraphicsNullBackendResources, MoveConstructTransfersRegistryOwnership)
{
    Graphics::NullGraphicsBackend backend;
    ASSERT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    const auto texture = backend.CreateTexture(MakeTextureDesc());
    const auto buffer = backend.CreateBuffer(MakeBufferDesc());
    ASSERT_TRUE(texture.IsValid());
    ASSERT_TRUE(buffer.IsValid());

    Graphics::NullGraphicsBackend moved(std::move(backend));
    EXPECT_TRUE(moved.QueryTextureForTesting(texture).live);
    EXPECT_TRUE(moved.QueryBufferForTesting(buffer).live);
    EXPECT_EQ(moved.GetResourceMemoryReport().liveTextureCount, 1u);
    EXPECT_EQ(moved.GetResourceMemoryReport().liveBufferCount, 1u);

    EXPECT_FALSE(backend.QueryTextureForTesting(texture).live);
    EXPECT_EQ(backend.GetResourceMemoryReport().totalLiveBytes, 0u);
    backend.DestroyTexture(texture);
    backend.Shutdown();

    EXPECT_TRUE(moved.QueryTextureForTesting(texture).live);
    moved.DestroyTexture(texture);
    moved.DestroyBuffer(buffer);
    EXPECT_EQ(moved.GetResourceMemoryReport().totalLiveBytes, 0u);
}

TEST(GraphicsNullBackendResources, MoveAssignTransfersUniqueRegistryOwnership)
{
    Graphics::NullGraphicsBackend source;
    ASSERT_TRUE(source.Initialize(MakeHeadlessDesc(), {}));
    const auto texture = source.CreateTexture(MakeTextureDesc());
    ASSERT_TRUE(texture.IsValid());

    Graphics::NullGraphicsBackend target;
    ASSERT_TRUE(target.Initialize(MakeHeadlessDesc(), {}));
    const auto oldBuffer = target.CreateBuffer(MakeBufferDesc());
    ASSERT_TRUE(oldBuffer.IsValid());

    target = std::move(source);

    EXPECT_TRUE(target.QueryTextureForTesting(texture).live);
    EXPECT_FALSE(target.QueryBufferForTesting(oldBuffer).live);
    EXPECT_EQ(target.GetResourceMemoryReport().liveTextureCount, 1u);
    EXPECT_EQ(target.GetResourceMemoryReport().liveBufferCount, 0u);

    source.Shutdown();
    source.DestroyTexture(texture);
    EXPECT_TRUE(target.QueryTextureForTesting(texture).live);

    target.Shutdown();
    EXPECT_FALSE(target.QueryTextureForTesting(texture).live);
}

TEST(GraphicsNullBackendResources, SelfMoveAssignKeepsRegistryOwnedOnce)
{
    Graphics::NullGraphicsBackend backend;
    ASSERT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));
    const auto texture = backend.CreateTexture(MakeTextureDesc());
    ASSERT_TRUE(texture.IsValid());

    backend = std::move(backend);

    EXPECT_TRUE(backend.QueryTextureForTesting(texture).live);
    EXPECT_EQ(backend.GetResourceMemoryReport().liveTextureCount, 1u);

    backend.Shutdown();
    EXPECT_FALSE(backend.QueryTextureForTesting(texture).live);
    EXPECT_EQ(backend.GetResourceMemoryReport().totalLiveBytes, 0u);
}

TEST(GraphicsNullBackendResources, AcceptsColorAndDepthRenderTargets)
{
    Graphics::NullGraphicsBackend backend;
    ASSERT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    auto color = MakeTextureDesc();
    color.format = Graphics::ResourceFormat::Rgba16Float;
    color.usage = Graphics::TextureUsageFlags::RenderTarget |
                  Graphics::TextureUsageFlags::Sampled;
    EXPECT_TRUE(backend.CreateTexture(color).IsValid());

    auto depth = MakeTextureDesc();
    depth.format = Graphics::ResourceFormat::Depth24Stencil8;
    depth.usage = Graphics::TextureUsageFlags::DepthStencil;
    EXPECT_TRUE(backend.CreateTexture(depth).IsValid());
}

TEST(GraphicsNullBackendResources, AcceptsBgraSrgbForSwapchainShapedTargets)
{
    // Many swapchains present in BGRA order with sRGB encoding, so a pipeline
    // that draws into the back buffer has to be able to name that format.
    Graphics::NullGraphicsBackend backend;
    ASSERT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    auto pipeline = Graphics::PipelineDesc{};
    pipeline.colorFormat = Graphics::ResourceFormat::Bgra8UnormSrgb;
    EXPECT_TRUE(backend.CreatePipeline(pipeline).IsValid());

    auto color = MakeTextureDesc();
    color.format = Graphics::ResourceFormat::Bgra8UnormSrgb;
    color.usage = Graphics::TextureUsageFlags::RenderTarget;
    const auto texture = backend.CreateTexture(color);
    ASSERT_TRUE(texture.IsValid());
    // Four bytes a pixel, like the other 8-bit colour formats.
    EXPECT_EQ(backend.GetResourceMemoryReport().totalLiveBytes, 64u);
}

TEST(GraphicsNullBackendResources, RejectsRenderTargetsThatDoNotFit)
{
    Graphics::NullGraphicsBackend backend;
    ASSERT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    auto depthFormatColor = MakeTextureDesc();
    depthFormatColor.format = Graphics::ResourceFormat::Depth32Float;
    depthFormatColor.usage = Graphics::TextureUsageFlags::RenderTarget;
    EXPECT_FALSE(backend.CreateTexture(depthFormatColor).IsValid());

    auto colorFormatDepth = MakeTextureDesc();
    colorFormatDepth.usage = Graphics::TextureUsageFlags::DepthStencil;
    EXPECT_FALSE(backend.CreateTexture(colorFormatDepth).IsValid());

    auto both = MakeTextureDesc();
    both.usage = Graphics::TextureUsageFlags::RenderTarget |
                 Graphics::TextureUsageFlags::DepthStencil;
    EXPECT_FALSE(backend.CreateTexture(both).IsValid());

    // A float depth target may be sampled, as a shadow map is; a packed
    // depth-stencil one may not.
    auto sampledDepth = MakeTextureDesc();
    sampledDepth.format = Graphics::ResourceFormat::Depth32Float;
    sampledDepth.usage = Graphics::TextureUsageFlags::DepthStencil |
                         Graphics::TextureUsageFlags::Sampled;
    EXPECT_TRUE(backend.CreateTexture(sampledDepth).IsValid());
    sampledDepth.format = Graphics::ResourceFormat::Depth24Stencil8;
    EXPECT_FALSE(backend.CreateTexture(sampledDepth).IsValid());

    // A 4x4 image has three mips: 4, 2 and 1.
    auto pastTheMipChain = MakeTextureDesc();
    pastTheMipChain.mipLevels = 4u;
    pastTheMipChain.usage = Graphics::TextureUsageFlags::RenderTarget;
    EXPECT_FALSE(backend.CreateTexture(pastTheMipChain).IsValid());
    EXPECT_EQ(backend.GetLastResourceFailure(),
              Graphics::GraphicsResourceFailure::InvalidTextureDesc);

    auto mippedDepth = MakeTextureDesc();
    mippedDepth.format = Graphics::ResourceFormat::Depth32Float;
    mippedDepth.mipLevels = 2u;
    mippedDepth.usage = Graphics::TextureUsageFlags::DepthStencil;
    EXPECT_FALSE(backend.CreateTexture(mippedDepth).IsValid());

    auto layeredImage = MakeTextureDesc();
    layeredImage.arrayLayers = 2u;
    layeredImage.usage = Graphics::TextureUsageFlags::RenderTarget;
    EXPECT_FALSE(backend.CreateTexture(layeredImage).IsValid());

    auto cube = MakeTextureDesc();
    cube.dimension = Graphics::TextureDimension::Cube;
    cube.arrayLayers = 6u;
    cube.usage = Graphics::TextureUsageFlags::RenderTarget;
    auto flatCube = cube;
    flatCube.height = 2u;
    EXPECT_FALSE(backend.CreateTexture(flatCube).IsValid());
    auto fourFaces = cube;
    fourFaces.arrayLayers = 4u;
    EXPECT_FALSE(backend.CreateTexture(fourFaces).IsValid());
    auto depthCube = cube;
    depthCube.format = Graphics::ResourceFormat::Depth32Float;
    depthCube.usage = Graphics::TextureUsageFlags::DepthStencil;
    EXPECT_FALSE(backend.CreateTexture(depthCube).IsValid());
}

TEST(GraphicsNullBackendResources, ColorTargetsCanBeCubesWithMips)
{
    Graphics::NullGraphicsBackend backend;
    ASSERT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));

    auto mipped = MakeTextureDesc();
    mipped.mipLevels = 3u;
    mipped.usage = Graphics::TextureUsageFlags::RenderTarget |
                   Graphics::TextureUsageFlags::Sampled;
    const auto image = backend.CreateTexture(mipped);
    ASSERT_TRUE(image.IsValid());
    // 16 + 4 + 1 pixels of four bytes.
    EXPECT_EQ(backend.GetResourceMemoryReport().totalLiveBytes, 84u);

    auto cubeDesc = mipped;
    cubeDesc.dimension = Graphics::TextureDimension::Cube;
    cubeDesc.arrayLayers = 6u;
    const auto cube = backend.CreateTexture(cubeDesc);
    ASSERT_TRUE(cube.IsValid());
    EXPECT_EQ(backend.GetResourceMemoryReport().totalLiveBytes, 84u * 7u);

    const auto query = backend.QueryResource(Graphics::GraphicsResourceKind::Texture, cube);
    EXPECT_EQ(query.textureMipLevels, 3u);
    EXPECT_EQ(query.textureArrayLayers, 6u);
    EXPECT_EQ(query.textureUsage, cubeDesc.usage);
}

TEST(GraphicsNullBackendResources, RenderTargetsStartWithoutData)
{
    Graphics::NullGraphicsBackend backend;
    ASSERT_TRUE(backend.Initialize(MakeHeadlessDesc(), {}));
    const std::array<std::uint8_t, 64> pixels{};

    auto color = MakeTextureDesc();
    color.usage = Graphics::TextureUsageFlags::RenderTarget;
    EXPECT_FALSE(backend.CreateTexture(color, MakeDataView(pixels)).IsValid());
    EXPECT_EQ(backend.GetLastResourceFailure(),
              Graphics::GraphicsResourceFailure::InvalidInitialData);
}

TEST(GraphicsNullBackendResources, SwapchainExtentFollowsResize)
{
    Graphics::NullGraphicsBackend backend;
    Graphics::SwapchainDesc swapchain{};
    swapchain.width = 320u;
    swapchain.height = 200u;
    ASSERT_TRUE(backend.Initialize({}, swapchain));
    EXPECT_EQ(backend.GetSwapchainExtent(),
              (Graphics::GraphicsExtent{320u, 200u}));

    backend.Resize(640u, 480u);
    EXPECT_EQ(backend.GetSwapchainExtent(),
              (Graphics::GraphicsExtent{640u, 480u}));

    Graphics::NullGraphicsBackend headless;
    ASSERT_TRUE(headless.Initialize(MakeHeadlessDesc(), {}));
    EXPECT_EQ(headless.GetSwapchainExtent(), Graphics::GraphicsExtent{});
}

} // namespace
