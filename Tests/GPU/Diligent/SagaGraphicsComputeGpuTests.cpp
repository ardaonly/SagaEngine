// SPDX-License-Identifier: MPL-2.0
/// @file SagaGraphicsComputeGpuTests.cpp
/// @brief Compute passes on the graphics adapter: a dispatch writes the mip of
///        a storage texture its binding set names, a later dispatch reads what
///        an earlier one wrote, the single-channel formats hold what a
///        compute shader stores in them, and a volume is written whole and
///        sampled between its slices.

#include "BindingGpuTestFixture.h"

#include "SagaEngine/Graphics/Commands/GraphicsCommandList.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

using namespace SagaEngine::Render::Backend;

namespace
{

namespace Graphics = SagaEngine::Graphics;

constexpr std::uint32_t kSize = 32u;
constexpr std::uint32_t kMips = 3u;
constexpr auto kNone = Graphics::GraphicsSubmitFailure::None;

/// Matches cbuffer SagaConstants2 of the lookup shaders: g_Data[0].x is the
/// mip to read and g_Data[0].y moves the column sideways.
struct LookupConstants
{
    std::array<float, 4> data{};
};

/// Matches cbuffer SagaConstants0 of the compute shaders.
struct FillConstants
{
    std::array<float, 4> color{};
};

/// Screen x of column `i`, in NDC.
constexpr float ColumnX(std::size_t i) noexcept
{
    return -0.75f + 0.3f * static_cast<float>(i);
}

SagaTests::Render::Rgba8 ToRgba8(const std::array<float, 4>& color)
{
    const auto channel = [](float value) {
        return static_cast<std::uint8_t>(value * 255.0f + 0.5f);
    };
    return {channel(color[0]), channel(color[1]), channel(color[2]), channel(color[3])};
}

[[nodiscard]] Graphics::GraphicsBindingLayoutSlot ComputeConstantsSlot()
{
    Graphics::GraphicsBindingLayoutSlot constants{};
    constants.slot = 0u;
    constants.stableId = 600u;
    constants.type = Graphics::GraphicsBindingType::InlineConstants;
    constants.stages = Graphics::kGraphicsShaderStageCompute;
    constants.frequency = Graphics::GraphicsBindingFrequency::Draw;
    constants.constantBytes = sizeof(FillConstants);
    return constants;
}

[[nodiscard]] Graphics::GraphicsBindingLayoutSlot StorageSlot(std::uint32_t slot,
                                                              Graphics::GraphicsBindingStableId id)
{
    Graphics::GraphicsBindingLayoutSlot storage{};
    storage.slot = slot;
    storage.stableId = id;
    storage.type = Graphics::GraphicsBindingType::StorageTexture;
    storage.stages = Graphics::kGraphicsShaderStageCompute;
    storage.frequency = Graphics::GraphicsBindingFrequency::Pass;
    return storage;
}

[[nodiscard]] Graphics::GraphicsBindingResourceRef TextureRef(std::uint32_t slot,
                                                              Graphics::GraphicsBindingStableId id,
                                                              Graphics::TextureHandle texture,
                                                              std::uint16_t mip = 0u)
{
    Graphics::GraphicsBindingResourceRef ref{};
    ref.slot = slot;
    ref.stableId = id;
    ref.kind = Graphics::GraphicsResourceKind::Texture;
    ref.handle = texture;
    ref.mipLevel = mip;
    return ref;
}

} // namespace

class ComputeGPU : public BindingGPU
{
protected:
    void SetUp() override
    {
        BindingGPU::SetUp();
        m_gfx = CreateNativeGraphicsBackend();
        ASSERT_TRUE(m_gfx);
        m_sampler = CreateNativeSampler(*m_gfx, false, false);
        ASSERT_TRUE(m_sampler.IsValid());
    }

    void TearDown() override
    {
        m_gfx.reset();
        BindingGPU::TearDown();
    }

    [[nodiscard]] Graphics::TextureHandle CreateStorage(Graphics::ResourceFormat format,
                                                        std::uint16_t mips)
    {
        Graphics::TextureDesc desc{};
        desc.debugName = "ComputeGPUStorage";
        desc.width = kSize;
        desc.height = kSize;
        desc.mipLevels = mips;
        desc.format = format;
        desc.usage = Graphics::TextureUsageFlags::Storage | Graphics::TextureUsageFlags::Sampled;
        return m_gfx->CreateTexture(desc);
    }

    [[nodiscard]] Graphics::ShaderHandle CreateComputeShader(const char* name,
                                                             const std::string& body)
    {
        Graphics::ShaderDesc cs{};
        cs.debugName = name;
        cs.sourceIdentity = name;
        cs.stage = Graphics::ShaderStage::Compute;
        cs.source = R"(
cbuffer SagaConstants0
{
    float4 g_Color;
};
)" + body;
        return m_gfx->CreateShader(cs);
    }

    [[nodiscard]] Graphics::PipelineHandle CreateComputePipeline(
        const char* name, Graphics::ShaderHandle shader, Graphics::BindingLayoutHandle layout)
    {
        return m_gfx->CreatePipeline(Graphics::MakeComputePipelineDesc(name, shader, layout));
    }

    /// A pipeline that draws one column per lookup of `texture`, reading the
    /// mip each lookup names. Integer textures are read with Load and shown
    /// as their value over 255.
    void CreateLookup(Graphics::TextureHandle texture, bool integer)
    {
        Graphics::GraphicsBindingLayoutDesc layout{};
        layout.debugName = "ComputeLookupLayout";
        Graphics::GraphicsBindingLayoutSlot textureSlot{};
        textureSlot.slot = 0u;
        textureSlot.stableId = 610u;
        textureSlot.type = Graphics::GraphicsBindingType::SampledTexture;
        textureSlot.pairedSamplerSlot = integer ? Graphics::kInvalidGraphicsBindingSlot : 1u;
        layout.slots.push_back(textureSlot);
        if (!integer)
        {
            Graphics::GraphicsBindingLayoutSlot sampler{};
            sampler.slot = 1u;
            sampler.stableId = 611u;
            sampler.type = Graphics::GraphicsBindingType::Sampler;
            layout.slots.push_back(sampler);
        }
        Graphics::GraphicsBindingLayoutSlot constants{};
        constants.slot = 2u;
        constants.stableId = 612u;
        constants.type = Graphics::GraphicsBindingType::InlineConstants;
        constants.stages = Graphics::kGraphicsShaderStageVertex |
                           Graphics::kGraphicsShaderStageFragment;
        constants.frequency = Graphics::GraphicsBindingFrequency::Draw;
        constants.constantBytes = sizeof(LookupConstants);
        layout.slots.push_back(constants);
        const auto layoutHandle = m_gfx->CreateBindingLayout(layout);
        ASSERT_TRUE(layoutHandle.IsValid());

        Graphics::GraphicsBindingSetDesc set{};
        set.debugName = "ComputeLookupSet";
        set.layout = layoutHandle;
        set.resources.push_back(TextureRef(0u, 610u, texture));
        if (!integer)
        {
            Graphics::GraphicsBindingResourceRef samplerRef{};
            samplerRef.slot = 1u;
            samplerRef.stableId = 611u;
            samplerRef.kind = Graphics::GraphicsResourceKind::Sampler;
            samplerRef.handle = m_sampler;
            set.resources.push_back(samplerRef);
        }
        m_lookupSet = m_gfx->CreateBindingSet(set);
        ASSERT_TRUE(m_lookupSet.IsValid());

        static constexpr const char* kConstants = R"(
cbuffer SagaConstants2
{
    float4 g_Data;
};
)";
        Graphics::ShaderDesc vs{};
        vs.debugName = "ComputeLookupVS";
        vs.stage = Graphics::ShaderStage::Vertex;
        vs.sourceIdentity = vs.debugName;
        vs.source = std::string(kConstants) + R"(
// A narrow full-height column around x = g_Data.y, from two triangles.
float4 main(uint vertexId : SV_VertexID) : SV_POSITION
{
    const float2 corners[6] = {float2(-1, -1), float2(1, -1), float2(1, 1),
                               float2(-1, -1), float2(1, 1), float2(-1, 1)};
    float2 corner = corners[vertexId];
    return float4(corner.x * 0.05 + g_Data.y, corner.y, 0.5, 1.0);
}
)";
        Graphics::ShaderDesc ps = vs;
        ps.debugName = integer ? "ComputeLookupUintPS" : "ComputeLookupPS";
        ps.stage = Graphics::ShaderStage::Fragment;
        ps.sourceIdentity = ps.debugName;
        ps.source = std::string(kConstants) + (integer ? R"(
Texture2D<uint> SagaTexture0;

float4 main() : SV_Target
{
    return float4(SagaTexture0.Load(int3(4, 4, int(g_Data.x))) / 255.0, 0.0, 0.0, 1.0);
}
)"
                                                       : R"(
Texture2D SagaTexture0;
SamplerState SagaTexture0_sampler;

float4 main() : SV_Target
{
    return SagaTexture0.SampleLevel(SagaTexture0_sampler, float2(0.5, 0.5), g_Data.x);
}
)");

        // Draws straight into the back buffer, without depth.
        Graphics::PipelineDesc desc{};
        desc.debugName = "ComputeLookupPipeline";
        desc.depthFormat = Graphics::ResourceFormat::Unknown;
        desc.depthTest = false;
        desc.depthWrite = false;
        desc.cullMode = Graphics::CullMode::None;
        desc.colorFormat = BackBufferFormat();
        desc.vertexShader = m_gfx->CreateShader(vs);
        desc.fragmentShader = m_gfx->CreateShader(ps);
        desc.bindingLayout = layoutHandle;
        m_lookupPipeline = m_gfx->CreatePipeline(desc);
        ASSERT_TRUE(m_lookupPipeline.IsValid());
    }

    [[nodiscard]] Graphics::ResourceFormat BackBufferFormat()
    {
        const auto services = m_Backend.RuntimeForIntegrationTesting().Services();
        const auto format = services.SwapChain()->GetDesc().ColorBufferFormat;
        const bool bgra = format == Diligent::TEX_FORMAT_BGRA8_UNORM ||
                          format == Diligent::TEX_FORMAT_BGRA8_UNORM_SRGB;
        return bgra ? Graphics::ResourceFormat::Bgra8Unorm : Graphics::ResourceFormat::Rgba8Unorm;
    }

    /// Records a swapchain pass with one column per mip in `mips`.
    void DrawLookups(Graphics::GraphicsCommandList& list, const std::vector<float>& mips)
    {
        Graphics::GraphicsRenderPassDesc pass{};
        pass.colorCount = 1u;
        pass.colors[0].target = m_gfx->GetSwapchainTexture();
        pass.colors[0].load = Graphics::GraphicsLoadOp::Clear;
        ASSERT_TRUE(list.BeginRenderPass(pass));
        ASSERT_TRUE(list.SetPipeline(m_lookupPipeline));
        ASSERT_TRUE(list.SetBindingSet(m_lookupSet));
        for (std::size_t i = 0; i < mips.size(); ++i)
        {
            LookupConstants constants{};
            constants.data = {mips[i], ColumnX(i), 0.0f, 0.0f};
            ASSERT_TRUE(list.SetConstants(2u, constants));
            ASSERT_TRUE(list.Draw({6u}));
        }
        ASSERT_TRUE(list.EndRenderPass());
    }

    [[nodiscard]] RenderFrameCapture SubmitFrame(const Graphics::GraphicsCommandList& list)
    {
        RenderFrameCapture capture{};
        m_Backend.BeginFrame();
        EXPECT_TRUE(m_gfx->Submit(list));
        EXPECT_EQ(m_gfx->GetLastSubmitFailure(), kNone);
        EXPECT_EQ(m_Backend.CaptureCurrentColorFrame(capture), RenderCaptureResult::kSuccess);
        m_Backend.EndFrame();
        return capture;
    }

    /// The back buffer stores `color` sRGB encoded.
    static void ExpectColumn(const RenderFrameCapture& capture,
                             std::size_t column,
                             const std::array<float, 4>& color)
    {
        const auto encode = [](float linear) {
            return linear <= 0.0031308f ? linear * 12.92f
                                        : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
        };
        const auto x = static_cast<std::uint32_t>((ColumnX(column) + 1.0f) * 0.5f * capture.width);
        const auto pixel = SagaTests::Render::PixelAt(capture, x, capture.height / 2u);
        const auto expected = ToRgba8(
            {encode(color[0]), encode(color[1]), encode(color[2]), color[3]});
        EXPECT_TRUE(SagaTests::Render::ColorNear(pixel, expected, 12u))
            << "column " << column << " got " << +pixel.r << "," << +pixel.g << "," << +pixel.b
            << " want " << +expected.r << "," << +expected.g << "," << +expected.b;
    }

    std::unique_ptr<DiligentBackend> m_gfx;
    Graphics::PipelineHandle m_lookupPipeline{};
    Graphics::BindingSetHandle m_lookupSet{};
    Graphics::SamplerHandle m_sampler{};
};

TEST_F(ComputeGPU, ADispatchWritesTheMipItsBindingSetNames)
{
    const auto texture = CreateStorage(Graphics::ResourceFormat::Rgba8Unorm, kMips);
    ASSERT_TRUE(texture.IsValid());

    Graphics::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "FillLayout";
    layout.slots = {ComputeConstantsSlot(), StorageSlot(1u, 601u)};
    const auto layoutHandle = m_gfx->CreateBindingLayout(layout);
    ASSERT_TRUE(layoutHandle.IsValid());
    const auto shader = CreateComputeShader("FillCS", R"(
RWTexture2D<float4> SagaStorage1;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint width;
    uint height;
    SagaStorage1.GetDimensions(width, height);
    if (id.x < width && id.y < height)
        SagaStorage1[id.xy] = g_Color;
}
)");
    ASSERT_TRUE(shader.IsValid());
    const auto pipeline = CreateComputePipeline("FillPipeline", shader, layoutHandle);
    ASSERT_TRUE(pipeline.IsValid());

    const std::array<std::array<float, 4>, kMips> colors{{
        {1.0f, 0.0f, 0.0f, 1.0f},
        {0.0f, 1.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f, 1.0f},
    }};
    std::array<Graphics::BindingSetHandle, kMips> sets{};
    for (std::uint16_t mip = 0; mip < kMips; ++mip)
    {
        Graphics::GraphicsBindingSetDesc set{};
        set.debugName = "FillSet" + std::to_string(mip);
        set.layout = layoutHandle;
        set.resources.push_back(TextureRef(1u, 601u, texture, mip));
        sets[mip] = m_gfx->CreateBindingSet(set);
        ASSERT_TRUE(sets[mip].IsValid());
    }
    CreateLookup(texture, false);

    Graphics::GraphicsCommandList list;
    ASSERT_TRUE(list.BeginComputePass());
    ASSERT_TRUE(list.SetPipeline(pipeline));
    for (std::uint16_t mip = 0; mip < kMips; ++mip)
    {
        ASSERT_TRUE(list.SetBindingSet(sets[mip]));
        ASSERT_TRUE(list.SetConstants(0u, FillConstants{colors[mip]}));
        const std::uint32_t groups = std::max((kSize >> mip) / 8u, 1u);
        ASSERT_TRUE(list.Dispatch(groups, groups));
    }
    ASSERT_TRUE(list.EndComputePass());
    DrawLookups(list, {0.0f, 1.0f, 2.0f});
    ASSERT_TRUE(list.Close());
    EXPECT_EQ(list.Diagnostics().dispatchCount, kMips);

    const auto capture = SubmitFrame(list);
    for (std::size_t mip = 0; mip < kMips; ++mip)
    {
        ExpectColumn(capture, mip, colors[mip]);
    }
}

TEST_F(ComputeGPU, ALaterDispatchReadsWhatAnEarlierOneWrote)
{
    const auto first = CreateStorage(Graphics::ResourceFormat::R32Float, 1u);
    const auto second = CreateStorage(Graphics::ResourceFormat::Rgba8Unorm, 1u);
    ASSERT_TRUE(first.IsValid());
    ASSERT_TRUE(second.IsValid());

    Graphics::GraphicsBindingLayoutDesc writeLayout{};
    writeLayout.debugName = "WriteLayout";
    writeLayout.slots = {ComputeConstantsSlot(), StorageSlot(1u, 601u)};
    const auto writeLayoutHandle = m_gfx->CreateBindingLayout(writeLayout);
    const auto writeShader = CreateComputeShader("WriteCS", R"(
RWTexture2D<float> SagaStorage1;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    SagaStorage1[id.xy] = g_Color.x;
}
)");
    const auto writePipeline = CreateComputePipeline("WritePipeline",
                                                     writeShader,
                                                     writeLayoutHandle);
    ASSERT_TRUE(writePipeline.IsValid());
    Graphics::GraphicsBindingSetDesc writeSet{};
    writeSet.debugName = "WriteSet";
    writeSet.layout = writeLayoutHandle;
    writeSet.resources.push_back(TextureRef(1u, 601u, first));
    const auto writeSetHandle = m_gfx->CreateBindingSet(writeSet);
    ASSERT_TRUE(writeSetHandle.IsValid());

    // Reads the float the first dispatch stored and spreads it over red and
    // green, so a missing barrier would show as black.
    Graphics::GraphicsBindingLayoutDesc readLayout{};
    readLayout.debugName = "ReadLayout";
    Graphics::GraphicsBindingLayoutSlot source{};
    source.slot = 2u;
    source.stableId = 602u;
    source.type = Graphics::GraphicsBindingType::SampledTexture;
    source.stages = Graphics::kGraphicsShaderStageCompute;
    readLayout.slots = {ComputeConstantsSlot(), StorageSlot(1u, 601u), source};
    const auto readLayoutHandle = m_gfx->CreateBindingLayout(readLayout);
    const auto readShader = CreateComputeShader("ReadCS", R"(
RWTexture2D<float4> SagaStorage1;
Texture2D<float> SagaTexture2;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    float value = SagaTexture2.Load(int3(id.xy, 0));
    SagaStorage1[id.xy] = float4(value, value * g_Color.y, 0.0, 1.0);
}
)");
    const auto readPipeline = CreateComputePipeline("ReadPipeline", readShader, readLayoutHandle);
    ASSERT_TRUE(readPipeline.IsValid());
    Graphics::GraphicsBindingSetDesc readSet{};
    readSet.debugName = "ReadSet";
    readSet.layout = readLayoutHandle;
    readSet.resources.push_back(TextureRef(1u, 601u, second));
    readSet.resources.push_back(TextureRef(2u, 602u, first));
    const auto readSetHandle = m_gfx->CreateBindingSet(readSet);
    ASSERT_TRUE(readSetHandle.IsValid());
    CreateLookup(second, false);

    Graphics::GraphicsCommandList list;
    ASSERT_TRUE(list.BeginComputePass());
    ASSERT_TRUE(list.SetPipeline(writePipeline));
    ASSERT_TRUE(list.SetBindingSet(writeSetHandle));
    ASSERT_TRUE(list.SetConstants(0u, FillConstants{{0.8f, 0.0f, 0.0f, 0.0f}}));
    ASSERT_TRUE(list.Dispatch(kSize / 8u, kSize / 8u));
    ASSERT_TRUE(list.EndComputePass());
    ASSERT_TRUE(list.BeginComputePass());
    ASSERT_TRUE(list.SetPipeline(readPipeline));
    ASSERT_TRUE(list.SetBindingSet(readSetHandle));
    ASSERT_TRUE(list.SetConstants(0u, FillConstants{{0.0f, 0.5f, 0.0f, 0.0f}}));
    ASSERT_TRUE(list.Dispatch(kSize / 8u, kSize / 8u));
    ASSERT_TRUE(list.EndComputePass());
    DrawLookups(list, {0.0f});
    ASSERT_TRUE(list.Close());
    EXPECT_EQ(list.Diagnostics().computePassCount, 2u);

    const auto capture = SubmitFrame(list);
    ExpectColumn(capture, 0u, {0.8f, 0.4f, 0.0f, 1.0f});
}

TEST_F(ComputeGPU, ByteIntegersKeepTheValueAComputeShaderStores)
{
    const auto texture = CreateStorage(Graphics::ResourceFormat::R8Uint, 1u);
    ASSERT_TRUE(texture.IsValid());

    Graphics::GraphicsBindingLayoutDesc layout{};
    layout.debugName = "UintLayout";
    layout.slots = {ComputeConstantsSlot(), StorageSlot(1u, 601u)};
    const auto layoutHandle = m_gfx->CreateBindingLayout(layout);
    const auto shader = CreateComputeShader("UintCS", R"(
RWTexture2D<uint> SagaStorage1;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    SagaStorage1[id.xy] = uint(g_Color.x);
}
)");
    const auto pipeline = CreateComputePipeline("UintPipeline", shader, layoutHandle);
    ASSERT_TRUE(pipeline.IsValid());
    Graphics::GraphicsBindingSetDesc set{};
    set.debugName = "UintSet";
    set.layout = layoutHandle;
    set.resources.push_back(TextureRef(1u, 601u, texture));
    const auto setHandle = m_gfx->CreateBindingSet(set);
    ASSERT_TRUE(setHandle.IsValid());
    CreateLookup(texture, true);

    Graphics::GraphicsCommandList list;
    ASSERT_TRUE(list.BeginComputePass());
    ASSERT_TRUE(list.SetPipeline(pipeline));
    ASSERT_TRUE(list.SetBindingSet(setHandle));
    ASSERT_TRUE(list.SetConstants(0u, FillConstants{{204.0f, 0.0f, 0.0f, 0.0f}}));
    ASSERT_TRUE(list.Dispatch(kSize / 8u, kSize / 8u));
    ASSERT_TRUE(list.EndComputePass());
    DrawLookups(list, {0.0f});
    ASSERT_TRUE(list.Close());

    const auto capture = SubmitFrame(list);
    ExpectColumn(capture, 0u, {0.8f, 0.0f, 0.0f, 1.0f});
}

TEST_F(ComputeGPU, AVolumeIsWrittenWholeAndSampledBetweenItsSlices)
{
    constexpr std::uint32_t kSlices = 4u;
    Graphics::TextureDesc volumeDesc{};
    volumeDesc.debugName = "ComputeGPUVolume";
    volumeDesc.width = 8u;
    volumeDesc.height = 8u;
    volumeDesc.depth = kSlices;
    volumeDesc.dimension = Graphics::TextureDimension::Texture3D;
    volumeDesc.format = Graphics::ResourceFormat::Rgba16Float;
    volumeDesc.usage = Graphics::TextureUsageFlags::Storage | Graphics::TextureUsageFlags::Sampled;
    const auto volume = m_gfx->CreateTexture(volumeDesc);
    const auto result = CreateStorage(Graphics::ResourceFormat::Rgba8Unorm, 1u);
    ASSERT_TRUE(volume.IsValid());
    ASSERT_TRUE(result.IsValid());

    // Every slice holds its index over the last one.
    Graphics::GraphicsBindingLayoutDesc writeLayout{};
    writeLayout.debugName = "VolumeWriteLayout";
    writeLayout.slots = {ComputeConstantsSlot(), StorageSlot(1u, 601u)};
    const auto writeLayoutHandle = m_gfx->CreateBindingLayout(writeLayout);
    const auto writeShader = CreateComputeShader("VolumeWriteCS", R"(
RWTexture3D<float4> SagaStorage1;

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    SagaStorage1[id] = float4(float(id.z) / g_Color.x, 0.0, 0.0, 1.0);
}
)");
    const auto writePipeline = CreateComputePipeline("VolumeWritePipeline",
                                                     writeShader,
                                                     writeLayoutHandle);
    ASSERT_TRUE(writePipeline.IsValid());
    Graphics::GraphicsBindingSetDesc writeSet{};
    writeSet.debugName = "VolumeWriteSet";
    writeSet.layout = writeLayoutHandle;
    writeSet.resources.push_back(TextureRef(1u, 601u, volume));
    const auto writeSetHandle = m_gfx->CreateBindingSet(writeSet);
    ASSERT_TRUE(writeSetHandle.IsValid());

    // Samples halfway between the second and third slices into red and at
    // the last slice's centre into green.
    Graphics::GraphicsBindingLayoutDesc readLayout{};
    readLayout.debugName = "VolumeReadLayout";
    Graphics::GraphicsBindingLayoutSlot source{};
    source.slot = 2u;
    source.stableId = 602u;
    source.type = Graphics::GraphicsBindingType::SampledTexture;
    source.stages = Graphics::kGraphicsShaderStageCompute;
    source.pairedSamplerSlot = 3u;
    Graphics::GraphicsBindingLayoutSlot sampler{};
    sampler.slot = 3u;
    sampler.stableId = 603u;
    sampler.type = Graphics::GraphicsBindingType::Sampler;
    sampler.stages = Graphics::kGraphicsShaderStageCompute;
    readLayout.slots = {ComputeConstantsSlot(), StorageSlot(1u, 601u), source, sampler};
    const auto readLayoutHandle = m_gfx->CreateBindingLayout(readLayout);
    const auto readShader = CreateComputeShader("VolumeReadCS", R"(
RWTexture2D<float4> SagaStorage1;
Texture3D SagaTexture2;
SamplerState SagaTexture2_sampler;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    float between = SagaTexture2.SampleLevel(SagaTexture2_sampler, float3(0.5, 0.5, g_Color.x), 0.0).r;
    float last = SagaTexture2.SampleLevel(SagaTexture2_sampler, float3(0.5, 0.5, g_Color.y), 0.0).r;
    SagaStorage1[id.xy] = float4(between, last, 0.0, 1.0);
}
)");
    const auto readPipeline = CreateComputePipeline("VolumeReadPipeline",
                                                    readShader,
                                                    readLayoutHandle);
    ASSERT_TRUE(readPipeline.IsValid());
    Graphics::GraphicsBindingSetDesc readSet{};
    readSet.debugName = "VolumeReadSet";
    readSet.layout = readLayoutHandle;
    readSet.resources.push_back(TextureRef(1u, 601u, result));
    readSet.resources.push_back(TextureRef(2u, 602u, volume));
    Graphics::GraphicsBindingResourceRef samplerRef{};
    samplerRef.slot = 3u;
    samplerRef.stableId = 603u;
    samplerRef.kind = Graphics::GraphicsResourceKind::Sampler;
    samplerRef.handle = m_sampler;
    readSet.resources.push_back(samplerRef);
    const auto readSetHandle = m_gfx->CreateBindingSet(readSet);
    ASSERT_TRUE(readSetHandle.IsValid());
    CreateLookup(result, false);

    Graphics::GraphicsCommandList list;
    ASSERT_TRUE(list.BeginComputePass());
    ASSERT_TRUE(list.SetPipeline(writePipeline));
    ASSERT_TRUE(list.SetBindingSet(writeSetHandle));
    ASSERT_TRUE(list.SetConstants(0u, FillConstants{{float(kSlices - 1u), 0.0f, 0.0f, 0.0f}}));
    ASSERT_TRUE(list.Dispatch(2u, 2u, 1u));
    ASSERT_TRUE(list.EndComputePass());
    ASSERT_TRUE(list.BeginComputePass());
    ASSERT_TRUE(list.SetPipeline(readPipeline));
    ASSERT_TRUE(list.SetBindingSet(readSetHandle));
    ASSERT_TRUE(list.SetConstants(0u, FillConstants{{0.5f, 0.875f, 0.0f, 0.0f}}));
    ASSERT_TRUE(list.Dispatch(kSize / 8u, kSize / 8u));
    ASSERT_TRUE(list.EndComputePass());
    DrawLookups(list, {0.0f});
    ASSERT_TRUE(list.Close());

    const auto capture = SubmitFrame(list);
    ExpectColumn(capture, 0u, {0.5f, 1.0f, 0.0f, 1.0f});
}
