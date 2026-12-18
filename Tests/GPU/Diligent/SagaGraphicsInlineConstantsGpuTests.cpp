// SPDX-License-Identifier: MPL-2.0
/// @file SagaGraphicsInlineConstantsGpuTests.cpp
/// @brief Inline constants set on a command list reach the shader of each draw
///        through the Diligent backend's per-frame upload ring.

#include "BindingGpuTestFixture.h"

#include "SagaEngine/Graphics/Commands/GraphicsCommandList.h"

#include <cstddef>
#include <vector>

using namespace SagaEngine::Render::Backend;

namespace
{

namespace Graphics = SagaEngine::Graphics;
namespace Runtime = SagaEngine::Graphics::Backends::Diligent::Runtime;

/// Matches cbuffer SagaConstants0 in the shaders below: g_Data[0] is the
/// color, g_Data[1].x moves the quad left or right.
template <std::size_t Float4Count>
struct QuadConstants
{
    std::array<std::array<float, 4>, Float4Count> data{};
};

template <std::size_t Float4Count>
QuadConstants<Float4Count> Quad(std::array<float, 4> color, float offsetX)
{
    QuadConstants<Float4Count> constants{};
    constants.data[0] = color;
    constants.data[1] = {offsetX, 0.0f, 0.0f, 0.0f};
    return constants;
}

constexpr std::array<float, 4> kRed{1.0f, 0.0f, 0.0f, 1.0f};
constexpr std::array<float, 4> kGreen{0.0f, 1.0f, 0.0f, 1.0f};
constexpr float kLeft = -0.5f;
constexpr float kRight = 0.5f;
constexpr auto kNone = Graphics::GraphicsSubmitFailure::None;
using Failures = std::vector<Graphics::GraphicsSubmitFailure>;

} // namespace

class InlineConstantsGPU : public BindingGPU
{
protected:
    void SetUp() override
    {
        BindingGPU::SetUp();
        m_gfx = CreateNativeGraphicsBackend();
        ASSERT_TRUE(m_gfx);
        m_vertices = CreateNativeTexturedVertexBuffer(*m_gfx, TexturedQuadVertices());
        m_indices = CreateNativeQuadIndexBuffer(*m_gfx);
    }

    void TearDown() override
    {
        m_gfx.reset();
        BindingGPU::TearDown();
    }

    /// A pipeline whose only binding is one inline constants slot of
    /// `Float4Count` float4s, read by both stages.
    template <std::size_t Float4Count>
    void CreateScene()
    {
        Graphics::GraphicsBindingLayoutDesc layout{};
        layout.debugName = "InlineConstantsLayout";
        Graphics::GraphicsBindingLayoutSlot slot{};
        slot.slot = 0u;
        slot.stableId = 400u;
        slot.type = Graphics::GraphicsBindingType::InlineConstants;
        slot.stages = Graphics::kGraphicsShaderStageVertex |
                      Graphics::kGraphicsShaderStageFragment;
        slot.frequency = Graphics::GraphicsBindingFrequency::Draw;
        slot.required = true;
        slot.constantBytes = static_cast<std::uint32_t>(Float4Count * 16u);
        layout.slots.push_back(slot);
        const auto layoutHandle = m_gfx->CreateBindingLayout(layout);
        ASSERT_TRUE(layoutHandle.IsValid());

        Graphics::GraphicsBindingSetDesc set{};
        set.debugName = "InlineConstantsSet";
        set.layout = layoutHandle;
        m_bindingSet = m_gfx->CreateBindingSet(set);
        ASSERT_TRUE(m_bindingSet.IsValid());

        m_pipeline = CreatePipeline(layoutHandle, Float4Count);
        ASSERT_TRUE(m_pipeline.IsValid());
    }

    void BeginQuadPass(
        Graphics::GraphicsCommandList& list,
        Graphics::GraphicsLoadOp load = Graphics::GraphicsLoadOp::Clear)
    {
        Graphics::GraphicsRenderPassDesc pass{};
        pass.colorCount = 1u;
        pass.colors[0].target = m_gfx->GetSwapchainTexture();
        pass.colors[0].load = load;
        ASSERT_TRUE(list.BeginRenderPass(pass));
        ASSERT_TRUE(list.SetPipeline(m_pipeline));
        ASSERT_TRUE(list.SetBindingSet(m_bindingSet));
        ASSERT_TRUE(list.SetVertexBuffer(m_vertices));
        ASSERT_TRUE(list.SetIndexBuffer(m_indices));
    }

    static void Finish(Graphics::GraphicsCommandList& list)
    {
        ASSERT_TRUE(list.EndRenderPass());
        ASSERT_TRUE(list.Close());
    }

    /// Submits every list in one frame, records each submit's failure and
    /// captures the frame.
    [[nodiscard]] RenderFrameCapture SubmitFrame(
        std::initializer_list<const Graphics::GraphicsCommandList*> lists,
        std::vector<Graphics::GraphicsSubmitFailure>& failures)
    {
        RenderFrameCapture capture{};
        m_Backend.BeginFrame();
        for (const auto* list : lists)
        {
            (void)m_gfx->Submit(*list);
            failures.push_back(m_gfx->GetLastSubmitFailure());
        }
        EXPECT_EQ(m_Backend.CaptureCurrentColorFrame(capture), RenderCaptureResult::kSuccess);
        m_Backend.EndFrame();
        return capture;
    }

    void ExpectColorAt(const RenderFrameCapture& capture, float ndcX, SagaTests::Render::Rgba8 color)
    {
        const auto x = static_cast<std::uint32_t>((ndcX + 1.0f) * 0.5f * capture.width);
        EXPECT_TRUE(SagaTests::Render::ColorNear(
            SagaTests::Render::PixelAt(capture, x, capture.height / 2u),
            color,
            12u))
            << "at ndc x " << ndcX;
    }

    std::unique_ptr<DiligentBackend> m_gfx;
    Graphics::PipelineHandle m_pipeline{};
    Graphics::BindingSetHandle m_bindingSet{};
    Graphics::BufferHandle m_vertices{};
    Graphics::BufferHandle m_indices{};

private:
    [[nodiscard]] Graphics::PipelineHandle CreatePipeline(
        Graphics::BindingLayoutHandle layout,
        std::size_t float4Count)
    {
        const std::string cbuffer = "cbuffer SagaConstants0\n{\n    float4 g_Data[" +
                                    std::to_string(float4Count) + "];\n};\n";
        const std::string vsSource = cbuffer + R"(
struct VSInput
{
    float3 Pos : ATTRIB0;
    float2 Uv : ATTRIB1;
};

float4 main(VSInput input) : SV_POSITION
{
    return float4(input.Pos.x * 0.5 + g_Data[1].x, input.Pos.y, input.Pos.z, 1.0);
}
)";
        const std::string psSource = cbuffer + R"(
float4 main() : SV_Target
{
    return g_Data[0];
}
)";
        Graphics::ShaderDesc vs{};
        vs.debugName = "InlineConstantsVS";
        vs.stage = Graphics::ShaderStage::Vertex;
        vs.entryPoint = "main";
        vs.sourceIdentity = vs.debugName + std::to_string(float4Count);
        vs.source = vsSource;
        Graphics::ShaderDesc ps = vs;
        ps.debugName = "InlineConstantsPS";
        ps.stage = Graphics::ShaderStage::Fragment;
        ps.sourceIdentity = ps.debugName + std::to_string(float4Count);
        ps.source = psSource;

        const auto services = m_Backend.RuntimeForIntegrationTesting().Services();
        const auto& scDesc = services.SwapChain()->GetDesc();
        Graphics::PipelineDesc desc{};
        desc.debugName = "InlineConstantsPipeline";
        desc.vertexShader = m_gfx->CreateShader(vs);
        desc.fragmentShader = m_gfx->CreateShader(ps);
        desc.bindingLayout = layout;
        desc.colorFormat =
            scDesc.ColorBufferFormat == Diligent::TEX_FORMAT_BGRA8_UNORM ||
                    scDesc.ColorBufferFormat == Diligent::TEX_FORMAT_BGRA8_UNORM_SRGB
                ? Graphics::ResourceFormat::Bgra8Unorm
                : Graphics::ResourceFormat::Rgba8Unorm;
        desc.depthFormat = scDesc.DepthBufferFormat == Diligent::TEX_FORMAT_D32_FLOAT
                               ? Graphics::ResourceFormat::Depth32Float
                               : Graphics::ResourceFormat::Depth24Stencil8;
        desc.depthTest = false;
        desc.depthWrite = false;
        desc.cullMode = Graphics::CullMode::None;
        desc.vertexLayout.push_back({
            0u,
            0u,
            static_cast<std::uint32_t>(offsetof(NativeTexturedVertex, position)),
            Graphics::VertexElementFormat::Float32x3});
        desc.vertexLayout.push_back({
            1u,
            0u,
            static_cast<std::uint32_t>(offsetof(NativeTexturedVertex, uv)),
            Graphics::VertexElementFormat::Float32x2});
        return m_gfx->CreatePipeline(desc);
    }
};

TEST_F(InlineConstantsGPU, EachDrawReadsTheConstantsSetBeforeIt)
{
    CreateScene<2>();
    Graphics::GraphicsCommandList list;
    BeginQuadPass(list);
    ASSERT_TRUE(list.SetConstants(0u, Quad<2>(kRed, kLeft)));
    ASSERT_TRUE(list.DrawIndexed({6u}));
    ASSERT_TRUE(list.SetConstants(0u, Quad<2>(kGreen, kRight)));
    ASSERT_TRUE(list.DrawIndexed({6u}));
    Finish(list);

    Failures submitted;
    const auto capture = SubmitFrame({&list}, submitted);

    ASSERT_EQ(submitted, Failures{kNone});
    ExpectColorAt(capture, kLeft, Red());
    ExpectColorAt(capture, kRight, Green());
    EXPECT_EQ(m_gfx->GetConstantUploadDiagnosticsForTesting().frameBytes, 64u);
}

TEST_F(InlineConstantsGPU, ConstantsStaySetForLaterDrawsOfThePass)
{
    CreateScene<2>();
    Graphics::GraphicsCommandList list;
    BeginQuadPass(list);
    ASSERT_TRUE(list.SetConstants(0u, Quad<2>(kGreen, kRight)));
    ASSERT_TRUE(list.DrawIndexed({6u}));
    ASSERT_TRUE(list.DrawIndexed({6u}));
    Finish(list);

    Failures submitted;
    const auto capture = SubmitFrame({&list}, submitted);

    ASSERT_EQ(submitted, Failures{kNone});
    ExpectColorAt(capture, kRight, Green());
    EXPECT_FALSE(SagaTests::Render::ColorNear(
        SagaTests::Render::PixelAt(capture, capture.width / 4u, capture.height / 2u),
        Green(),
        12u));
}

TEST_F(InlineConstantsGPU, AFullChunkSpillsIntoTheNextOneWithCorrectPixels)
{
    constexpr std::size_t kFloat4s = 512u; // 8 KB, the largest slot
    CreateScene<kFloat4s>();
    const auto perChunk =
        Runtime::DiligentConstantUploadRing::kChunkBytes / (kFloat4s * 16u);
    Graphics::GraphicsCommandList list;
    BeginQuadPass(list);
    ASSERT_TRUE(list.SetConstants(0u, Quad<kFloat4s>(kRed, kLeft)));
    ASSERT_TRUE(list.DrawIndexed({6u}));
    for (std::uint64_t i = 0; i < perChunk; ++i)
    {
        ASSERT_TRUE(list.SetConstants(0u, Quad<kFloat4s>(kRed, kLeft)));
    }
    ASSERT_TRUE(list.SetConstants(0u, Quad<kFloat4s>(kGreen, kRight)));
    ASSERT_TRUE(list.DrawIndexed({6u}));
    Finish(list);

    Failures submitted;
    const auto capture = SubmitFrame({&list}, submitted);

    ASSERT_EQ(submitted, Failures{kNone});
    ExpectColorAt(capture, kLeft, Red());
    ExpectColorAt(capture, kRight, Green());
    const auto diagnostics = m_gfx->GetConstantUploadDiagnosticsForTesting();
    EXPECT_GE(diagnostics.secondaryChunkCount, 1u);
    EXPECT_EQ(diagnostics.overflowCount, 0u);
}

TEST_F(InlineConstantsGPU, EveryFrameStartsWithAnEmptyRing)
{
    CreateScene<2>();
    for (int frame = 0; frame < 4; ++frame)
    {
        const bool left = frame % 2 == 0;
        Graphics::GraphicsCommandList list;
        BeginQuadPass(list);
        ASSERT_TRUE(list.SetConstants(
            0u,
            Quad<2>(left ? kRed : kGreen, left ? kLeft : kRight)));
        ASSERT_TRUE(list.DrawIndexed({6u}));
        Finish(list);

        Failures submitted;
        const auto capture = SubmitFrame({&list}, submitted);

        ASSERT_EQ(submitted, Failures{kNone}) << "frame " << frame;
        ExpectColorAt(capture, left ? kLeft : kRight, left ? Red() : Green());
        EXPECT_EQ(m_gfx->GetConstantUploadDiagnosticsForTesting().frameBytes, 32u)
            << "frame " << frame;
    }
}

TEST_F(InlineConstantsGPU, AFrameOverTheBudgetRefusesTheListThatOverflows)
{
    constexpr std::size_t kFloat4s = 256u;
    CreateScene<kFloat4s>();
    const auto half = Graphics::kMaxGraphicsFrameConstantBytes / (kFloat4s * 16u) / 2u;
    Graphics::GraphicsCommandList first;
    Graphics::GraphicsCommandList tooMuch;
    Graphics::GraphicsCommandList small;
    const auto makeList = [&](Graphics::GraphicsCommandList& list,
                              std::uint64_t updates,
                              std::array<float, 4> color,
                              float offset)
    {
        BeginQuadPass(
            list,
            &list == &first ? Graphics::GraphicsLoadOp::Clear
                            : Graphics::GraphicsLoadOp::Load);
        for (std::uint64_t i = 0; i < updates; ++i)
        {
            ASSERT_TRUE(list.SetConstants(0u, Quad<kFloat4s>(color, offset)));
        }
        ASSERT_TRUE(list.DrawIndexed({6u}));
        Finish(list);
    };
    makeList(first, half + half / 2u, kRed, kLeft);
    makeList(tooMuch, half, kGreen, kRight);
    makeList(small, 1u, kGreen, kRight);

    Failures submitted;
    const auto capture = SubmitFrame({&first, &tooMuch, &small}, submitted);

    ASSERT_EQ(
        submitted,
        (Failures{kNone, Graphics::GraphicsSubmitFailure::ConstantUploadOverflow, kNone}));
    ExpectColorAt(capture, kLeft, Red());
    ExpectColorAt(capture, kRight, Green());
    const auto diagnostics = m_gfx->GetConstantUploadDiagnosticsForTesting();
    EXPECT_EQ(diagnostics.overflowCount, 1u);
}
