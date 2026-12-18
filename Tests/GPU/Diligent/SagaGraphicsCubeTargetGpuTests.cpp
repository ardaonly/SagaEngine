// SPDX-License-Identifier: MPL-2.0
/// @file SagaGraphicsCubeTargetGpuTests.cpp
/// @brief A cube render target takes draws into each face and mip, makes its
///        mips on the GPU and is sampled by direction like any cube map. The
///        environment map passes find each texel's direction the same way.

#include "BindingGpuTestFixture.h"

#include "SagaEngine/Graphics/Commands/GraphicsCommandList.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentEnvironmentShaders.inl"
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include <cmath>
#include <cstddef>
#include <vector>

using namespace SagaEngine::Render::Backend;

namespace
{

namespace Graphics = SagaEngine::Graphics;

/// Matches cbuffer SagaConstants2 below: g_Data[0].xyz is the direction to
/// read, g_Data[0].w the mip and g_Data[1].x moves the column sideways.
struct LookupConstants
{
    std::array<std::array<float, 4>, 2> data{};
};

constexpr std::uint32_t kCubeSize = 32u;
constexpr std::uint32_t kCubeMips = 4u;
constexpr std::size_t kFaces = 6u;

/// Face order of a cube target: +X, -X, +Y, -Y, +Z, -Z.
constexpr std::array<std::array<float, 3>, kFaces> kFaceDirections{{
    {1.0f, 0.0f, 0.0f},
    {-1.0f, 0.0f, 0.0f},
    {0.0f, 1.0f, 0.0f},
    {0.0f, -1.0f, 0.0f},
    {0.0f, 0.0f, 1.0f},
    {0.0f, 0.0f, -1.0f},
}};

constexpr std::array<std::array<float, 4>, kFaces> kFaceColors{{
    {1.0f, 0.0f, 0.0f, 1.0f},
    {0.0f, 1.0f, 0.0f, 1.0f},
    {0.0f, 0.0f, 1.0f, 1.0f},
    {1.0f, 1.0f, 0.0f, 1.0f},
    {0.0f, 1.0f, 1.0f, 1.0f},
    {1.0f, 0.0f, 1.0f, 1.0f},
}};

/// Screen x of column `i` of six, in NDC.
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

constexpr auto kNone = Graphics::GraphicsSubmitFailure::None;

} // namespace

class CubeTargetGPU : public BindingGPU
{
protected:
    void SetUp() override
    {
        BindingGPU::SetUp();
        m_gfx = CreateNativeGraphicsBackend();
        ASSERT_TRUE(m_gfx);
        m_vertices = CreateNativeTexturedVertexBuffer(*m_gfx, TexturedQuadVertices());
        m_indices = CreateNativeQuadIndexBuffer(*m_gfx);
        m_sampler = CreateNativeSampler(*m_gfx, false, false);
        ASSERT_TRUE(m_sampler.IsValid());

        Graphics::TextureDesc cube{};
        cube.debugName = "CubeTargetGPU";
        cube.width = kCubeSize;
        cube.height = kCubeSize;
        cube.dimension = Graphics::TextureDimension::Cube;
        cube.arrayLayers = 6u;
        cube.mipLevels = kCubeMips;
        cube.format = Graphics::ResourceFormat::Rgba8Unorm;
        cube.usage = Graphics::TextureUsageFlags::RenderTarget |
                     Graphics::TextureUsageFlags::Sampled;
        m_cube = m_gfx->CreateTexture(cube);
        ASSERT_TRUE(m_cube.IsValid());

        CreateLookup();
    }

    void TearDown() override
    {
        m_gfx.reset();
        BindingGPU::TearDown();
    }

    /// Records a pass that only clears one mip of one face of the cube.
    static void ClearFace(Graphics::GraphicsCommandList& list,
                          Graphics::TextureHandle cube,
                          std::uint16_t face,
                          std::uint16_t mip,
                          const std::array<float, 4>& color)
    {
        Graphics::GraphicsRenderPassDesc pass{};
        pass.colorCount = 1u;
        pass.colors[0].target = cube;
        pass.colors[0].load = Graphics::GraphicsLoadOp::Clear;
        pass.colors[0].clearColor = color;
        pass.colors[0].mipLevel = mip;
        pass.colors[0].arrayLayer = face;
        ASSERT_TRUE(list.BeginRenderPass(pass));
        ASSERT_TRUE(list.EndRenderPass());
    }

    /// Records a swapchain pass that draws one column per lookup, each
    /// showing the cube in the direction and at the mip it names.
    void DrawLookups(Graphics::GraphicsCommandList& list,
                     const std::vector<std::pair<std::array<float, 3>, float>>& lookups)
    {
        Graphics::GraphicsRenderPassDesc pass{};
        pass.colorCount = 1u;
        pass.colors[0].target = m_gfx->GetSwapchainTexture();
        pass.colors[0].load = Graphics::GraphicsLoadOp::Clear;
        ASSERT_TRUE(list.BeginRenderPass(pass));
        ASSERT_TRUE(list.SetPipeline(m_pipeline));
        ASSERT_TRUE(list.SetBindingSet(m_bindingSet));
        ASSERT_TRUE(list.SetVertexBuffer(m_vertices));
        ASSERT_TRUE(list.SetIndexBuffer(m_indices));
        for (std::size_t i = 0; i < lookups.size(); ++i)
        {
            LookupConstants constants{};
            const auto& [direction, mip] = lookups[i];
            constants.data[0] = {direction[0], direction[1], direction[2], mip};
            constants.data[1] = {ColumnX(i), 0.0f, 0.0f, 0.0f};
            ASSERT_TRUE(list.SetConstants(2u, constants));
            ASSERT_TRUE(list.DrawIndexed({6u}));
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

    [[nodiscard]] static float SrgbEncoded(float linear)
    {
        return linear <= 0.0031308f ? linear * 12.92f
                                    : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
    }

    static void ExpectColumn(const RenderFrameCapture& capture,
                             std::size_t column,
                             const std::array<float, 4>& color)
    {
        const auto x = static_cast<std::uint32_t>((ColumnX(column) + 1.0f) * 0.5f * capture.width);
        const auto pixel = SagaTests::Render::PixelAt(capture, x, capture.height / 2u);
        const auto expected = ToRgba8(color);
        EXPECT_TRUE(SagaTests::Render::ColorNear(pixel, expected, 12u))
            << "column " << column << " got " << +pixel.r << "," << +pixel.g << "," << +pixel.b
            << " want " << +expected.r << "," << +expected.g << "," << +expected.b;
    }

    /// Draws into every face the direction the environment passes compute
    /// for each of its texels, as a colour.
    void DrawEnvironmentDirections(Graphics::GraphicsCommandList& list)
    {
        Graphics::GraphicsBindingLayoutDesc layout{};
        layout.debugName = "EnvironmentDirectionLayout";
        Graphics::GraphicsBindingLayoutSlot constants{};
        constants.slot = 2u;
        constants.stableId = 510u;
        constants.type = Graphics::GraphicsBindingType::InlineConstants;
        constants.frequency = Graphics::GraphicsBindingFrequency::Draw;
        constants.constantBytes = sizeof(EnvironmentConstants);
        layout.slots.push_back(constants);
        const auto layoutHandle = m_gfx->CreateBindingLayout(layout);
        ASSERT_TRUE(layoutHandle.IsValid());
        Graphics::GraphicsBindingSetDesc set{};
        set.debugName = "EnvironmentDirectionSet";
        set.layout = layoutHandle;
        const auto setHandle = m_gfx->CreateBindingSet(set);
        ASSERT_TRUE(setHandle.IsValid());

        Graphics::ShaderDesc vs{};
        vs.debugName = "EnvironmentDirectionVS";
        vs.stage = Graphics::ShaderStage::Vertex;
        vs.sourceIdentity = vs.debugName;
        vs.source = FullscreenVertexShaderSource();
        Graphics::ShaderDesc ps{};
        ps.debugName = "EnvironmentDirectionPS";
        ps.stage = Graphics::ShaderStage::Fragment;
        ps.sourceIdentity = ps.debugName;
        ps.source = std::string(EnvironmentShaders::kEnvironmentCommon) + R"(
float4 main(in FullscreenOutput In) : SV_Target
{
    return float4(CubeDirection(g_Pass.x, In.UV) * 0.5 + 0.5, 1.0);
}
)";
        Graphics::PipelineDesc desc{};
        desc.debugName = "EnvironmentDirectionPipeline";
        desc.vertexShader = m_gfx->CreateShader(vs);
        desc.fragmentShader = m_gfx->CreateShader(ps);
        desc.bindingLayout = layoutHandle;
        desc.colorFormat = Graphics::ResourceFormat::Rgba8Unorm;
        desc.depthFormat = Graphics::ResourceFormat::Unknown;
        desc.depthTest = false;
        desc.depthWrite = false;
        desc.cullMode = Graphics::CullMode::None;
        const auto pipeline = m_gfx->CreatePipeline(desc);
        ASSERT_TRUE(pipeline.IsValid());

        for (std::uint16_t face = 0; face < kFaces; ++face)
        {
            Graphics::GraphicsRenderPassDesc pass{};
            pass.colorCount = 1u;
            pass.colors[0].target = m_cube;
            pass.colors[0].load = Graphics::GraphicsLoadOp::DontCare;
            pass.colors[0].arrayLayer = face;
            EnvironmentConstants faceConstants{};
            faceConstants.pass.x = static_cast<float>(face);
            ASSERT_TRUE(list.BeginRenderPass(pass));
            ASSERT_TRUE(list.SetPipeline(pipeline));
            ASSERT_TRUE(list.SetBindingSet(setHandle));
            ASSERT_TRUE(list.SetConstants(2u, faceConstants));
            ASSERT_TRUE(list.Draw({3u, 1u, 0u, 0u}));
            ASSERT_TRUE(list.EndRenderPass());
        }
    }

    std::unique_ptr<DiligentBackend> m_gfx;
    Graphics::TextureHandle m_cube{};

private:
    void CreateLookup()
    {
        Graphics::GraphicsBindingLayoutDesc layout{};
        layout.debugName = "CubeLookupLayout";
        Graphics::GraphicsBindingLayoutSlot texture{};
        texture.slot = 0u;
        texture.stableId = 500u;
        texture.type = Graphics::GraphicsBindingType::SampledTexture;
        texture.pairedSamplerSlot = 1u;
        layout.slots.push_back(texture);
        Graphics::GraphicsBindingLayoutSlot sampler{};
        sampler.slot = 1u;
        sampler.stableId = 501u;
        sampler.type = Graphics::GraphicsBindingType::Sampler;
        layout.slots.push_back(sampler);
        Graphics::GraphicsBindingLayoutSlot constants{};
        constants.slot = 2u;
        constants.stableId = 502u;
        constants.type = Graphics::GraphicsBindingType::InlineConstants;
        constants.stages = Graphics::kGraphicsShaderStageVertex |
                           Graphics::kGraphicsShaderStageFragment;
        constants.frequency = Graphics::GraphicsBindingFrequency::Draw;
        constants.constantBytes = sizeof(LookupConstants);
        layout.slots.push_back(constants);
        const auto layoutHandle = m_gfx->CreateBindingLayout(layout);
        ASSERT_TRUE(layoutHandle.IsValid());

        Graphics::GraphicsBindingSetDesc set{};
        set.debugName = "CubeLookupSet";
        set.layout = layoutHandle;
        Graphics::GraphicsBindingResourceRef textureRef{};
        textureRef.slot = 0u;
        textureRef.stableId = 500u;
        textureRef.kind = Graphics::GraphicsResourceKind::Texture;
        textureRef.handle = m_cube;
        set.resources.push_back(textureRef);
        Graphics::GraphicsBindingResourceRef samplerRef{};
        samplerRef.slot = 1u;
        samplerRef.stableId = 501u;
        samplerRef.kind = Graphics::GraphicsResourceKind::Sampler;
        samplerRef.handle = m_sampler;
        set.resources.push_back(samplerRef);
        m_bindingSet = m_gfx->CreateBindingSet(set);
        ASSERT_TRUE(m_bindingSet.IsValid());

        static constexpr const char* kConstants = R"(
cbuffer SagaConstants2
{
    float4 g_Data[2];
};
)";
        Graphics::ShaderDesc vs{};
        vs.debugName = "CubeLookupVS";
        vs.stage = Graphics::ShaderStage::Vertex;
        vs.sourceIdentity = vs.debugName;
        vs.source = std::string(kConstants) + R"(
struct VSInput
{
    float3 Pos : ATTRIB0;
    float2 Uv : ATTRIB1;
};

float4 main(VSInput input) : SV_POSITION
{
    return float4(input.Pos.x * 0.1 + g_Data[1].x, input.Pos.y, input.Pos.z, 1.0);
}
)";
        Graphics::ShaderDesc ps = vs;
        ps.debugName = "CubeLookupPS";
        ps.stage = Graphics::ShaderStage::Fragment;
        ps.sourceIdentity = ps.debugName;
        ps.source = std::string(kConstants) + R"(
TextureCube SagaTexture0;
SamplerState SagaTexture0_sampler;

float4 main() : SV_Target
{
    return SagaTexture0.SampleLevel(SagaTexture0_sampler, g_Data[0].xyz, g_Data[0].w);
}
)";

        const auto services = m_Backend.RuntimeForIntegrationTesting().Services();
        const auto& scDesc = services.SwapChain()->GetDesc();
        Graphics::PipelineDesc desc{};
        desc.debugName = "CubeLookupPipeline";
        desc.vertexShader = m_gfx->CreateShader(vs);
        desc.fragmentShader = m_gfx->CreateShader(ps);
        desc.bindingLayout = layoutHandle;
        desc.colorFormat = scDesc.ColorBufferFormat == Diligent::TEX_FORMAT_BGRA8_UNORM ||
                                   scDesc.ColorBufferFormat == Diligent::TEX_FORMAT_BGRA8_UNORM_SRGB
                               ? Graphics::ResourceFormat::Bgra8Unorm
                               : Graphics::ResourceFormat::Rgba8Unorm;
        desc.depthFormat = Graphics::ResourceFormat::Unknown;
        desc.depthTest = false;
        desc.depthWrite = false;
        desc.cullMode = Graphics::CullMode::None;
        desc.vertexLayout.push_back(
            {0u,
             0u,
             static_cast<std::uint32_t>(offsetof(NativeTexturedVertex, position)),
             Graphics::VertexElementFormat::Float32x3});
        desc.vertexLayout.push_back({1u,
                                     0u,
                                     static_cast<std::uint32_t>(offsetof(NativeTexturedVertex, uv)),
                                     Graphics::VertexElementFormat::Float32x2});
        m_pipeline = m_gfx->CreatePipeline(desc);
        ASSERT_TRUE(m_pipeline.IsValid());
    }

    Graphics::PipelineHandle m_pipeline{};
    Graphics::BindingSetHandle m_bindingSet{};
    Graphics::BufferHandle m_vertices{};
    Graphics::BufferHandle m_indices{};
    Graphics::SamplerHandle m_sampler{};
};

TEST_F(CubeTargetGPU, EachFaceIsSampledInItsOwnDirection)
{
    Graphics::GraphicsCommandList list;
    std::vector<std::pair<std::array<float, 3>, float>> lookups;
    for (std::uint16_t face = 0; face < kFaces; ++face)
    {
        ClearFace(list, m_cube, face, 0u, kFaceColors[face]);
        lookups.push_back({kFaceDirections[face], 0.0f});
    }
    DrawLookups(list, lookups);
    ASSERT_TRUE(list.Close());

    const auto capture = SubmitFrame(list);

    for (std::size_t face = 0; face < kFaces; ++face)
    {
        ExpectColumn(capture, face, kFaceColors[face]);
    }
}

TEST_F(CubeTargetGPU, APassDrawsIntoTheMipItNames)
{
    constexpr std::array<float, 4> kWhite{1.0f, 1.0f, 1.0f, 1.0f};
    Graphics::GraphicsCommandList list;
    ClearFace(list, m_cube, 2u, 0u, kWhite);
    ClearFace(list, m_cube, 2u, 2u, kFaceColors[2]);
    DrawLookups(list, {{kFaceDirections[2], 0.0f}, {kFaceDirections[2], 2.0f}});
    ASSERT_TRUE(list.Close());

    const auto capture = SubmitFrame(list);

    ExpectColumn(capture, 0u, kWhite);
    ExpectColumn(capture, 1u, kFaceColors[2]);
}

TEST_F(CubeTargetGPU, GeneratedMipsFollowTheFirstMipOfEveryFace)
{
    Graphics::GraphicsCommandList list;
    std::vector<std::pair<std::array<float, 3>, float>> lookups;
    for (std::uint16_t face = 0; face < kFaces; ++face)
    {
        // The last mip starts black so only mip generation can colour it.
        ClearFace(list, m_cube, face, kCubeMips - 1u, {0.0f, 0.0f, 0.0f, 1.0f});
        ClearFace(list, m_cube, face, 0u, kFaceColors[face]);
        lookups.push_back({kFaceDirections[face], static_cast<float>(kCubeMips - 1u)});
    }
    ASSERT_TRUE(list.GenerateMips(m_cube));
    DrawLookups(list, lookups);
    ASSERT_TRUE(list.Close());

    const auto capture = SubmitFrame(list);

    for (std::size_t face = 0; face < kFaces; ++face)
    {
        ExpectColumn(capture, face, kFaceColors[face]);
    }
}

TEST_F(CubeTargetGPU, EnvironmentTexelsFaceWhereTheCubeIsRead)
{
    // Off-centre directions on every face, so a face drawn mirrored or
    // turned shows up as the wrong colour.
    const std::array<std::array<float, 3>, kFaces> directions{{
        {1.0f, 0.4f, 0.3f},
        {-1.0f, -0.3f, 0.4f},
        {0.3f, 1.0f, -0.4f},
        {-0.4f, -1.0f, 0.3f},
        {0.4f, -0.3f, 1.0f},
        {-0.3f, 0.4f, -1.0f},
    }};
    Graphics::GraphicsCommandList list;
    DrawEnvironmentDirections(list);
    std::vector<std::pair<std::array<float, 3>, float>> lookups;
    for (const auto& direction : directions)
        lookups.push_back({direction, 0.0f});
    DrawLookups(list, lookups);
    ASSERT_TRUE(list.Close());

    const auto capture = SubmitFrame(list);

    for (std::size_t i = 0; i < directions.size(); ++i)
    {
        const auto& d = directions[i];
        const float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        // The cube keeps the colour as written; the back buffer stores it as sRGB.
        const auto encoded = [&](float axis) { return SrgbEncoded(axis / length * 0.5f + 0.5f); };
        ExpectColumn(capture, i, {encoded(d[0]), encoded(d[1]), encoded(d[2]), 1.0f});
    }
}
