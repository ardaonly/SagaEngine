// SPDX-License-Identifier: MPL-2.0
/// @file RenderGraphGpuTests.cpp
/// @brief The render graph on real GPU textures: a pass draws into an
///        offscreen color and depth target, the next pass samples that color
///        onto the swapchain, and the pixels are read back.

#include "BindingGpuTestFixture.h"

#include "SagaEngine/Render/RenderGraph/RenderGraph.h"
#include "SagaEngine/Render/RenderGraph/RenderGraphFrameExecutor.h"

#include <SDL.h>

#include <map>

using namespace SagaEngine::Render::Backend;

namespace
{

namespace Graphics = SagaEngine::Graphics;
namespace RG = SagaEngine::Render::RG;

/// Forwards every call to the Diligent graphics backend, except the frame
/// brackets: those go to the test's render backend, which can read the
/// swapchain back before it presents.
class CapturingBackend final : public Graphics::IGraphicsBackend
{
public:
    CapturingBackend(Graphics::IGraphicsBackend& graphics,
                     TestDiligentRenderBackend& frames)
        : m_graphics(graphics)
        , m_frames(frames)
    {
    }

    bool Initialize(const Graphics::RenderBackendDesc& backend,
                    const Graphics::SwapchainDesc& swapchain) override
    {
        return m_graphics.Initialize(backend, swapchain);
    }
    void Shutdown() override { m_graphics.Shutdown(); }
    void Resize(std::uint32_t width, std::uint32_t height) override
    {
        m_graphics.Resize(width, height);
    }

    Graphics::TextureHandle CreateTexture(const Graphics::TextureDesc& desc) override
    {
        return m_graphics.CreateTexture(desc);
    }
    Graphics::TextureHandle CreateTexture(const Graphics::TextureDesc& desc,
                                          Graphics::GraphicsDataView data) override
    {
        return m_graphics.CreateTexture(desc, data);
    }
    Graphics::BufferHandle CreateBuffer(const Graphics::BufferDesc& desc) override
    {
        return m_graphics.CreateBuffer(desc);
    }
    Graphics::BufferHandle CreateBuffer(const Graphics::BufferDesc& desc,
                                        Graphics::GraphicsDataView data) override
    {
        return m_graphics.CreateBuffer(desc, data);
    }
    Graphics::ShaderHandle CreateShader(const Graphics::ShaderDesc& desc) override
    {
        return m_graphics.CreateShader(desc);
    }
    Graphics::PipelineHandle CreatePipeline(const Graphics::PipelineDesc& desc) override
    {
        return m_graphics.CreatePipeline(desc);
    }
    Graphics::SamplerHandle CreateSampler(const Graphics::SamplerDesc& desc) override
    {
        return m_graphics.CreateSampler(desc);
    }
    Graphics::BindingLayoutHandle CreateBindingLayout(
        const Graphics::GraphicsBindingLayoutDesc& desc) override
    {
        return m_graphics.CreateBindingLayout(desc);
    }
    Graphics::BindingSetHandle CreateBindingSet(
        const Graphics::GraphicsBindingSetDesc& desc) override
    {
        return m_graphics.CreateBindingSet(desc);
    }

    void DestroyTexture(Graphics::TextureHandle handle) override
    {
        ++destroyedTextureCount;
        m_graphics.DestroyTexture(handle);
    }
    void DestroyBuffer(Graphics::BufferHandle handle) override
    {
        m_graphics.DestroyBuffer(handle);
    }
    void DestroyShader(Graphics::ShaderHandle handle) override
    {
        m_graphics.DestroyShader(handle);
    }
    void DestroyPipeline(Graphics::PipelineHandle handle) override
    {
        m_graphics.DestroyPipeline(handle);
    }
    void DestroySampler(Graphics::SamplerHandle handle) override
    {
        m_graphics.DestroySampler(handle);
    }
    void DestroyBindingLayout(Graphics::BindingLayoutHandle handle) override
    {
        m_graphics.DestroyBindingLayout(handle);
    }
    void DestroyBindingSet(Graphics::BindingSetHandle handle) override
    {
        m_graphics.DestroyBindingSet(handle);
    }

    void BeginFrame() override { m_frames.BeginFrame(); }
    void EndFrame() override
    {
        captureResult = m_frames.CaptureCurrentColorFrame(capture);
        m_frames.EndFrame();
    }

    Graphics::TextureHandle GetSwapchainTexture() const noexcept override
    {
        return m_graphics.GetSwapchainTexture();
    }
    Graphics::GraphicsExtent GetSwapchainExtent() const noexcept override
    {
        return m_graphics.GetSwapchainExtent();
    }
    bool Submit(const Graphics::GraphicsCommandList& commands) override
    {
        return m_graphics.Submit(commands);
    }
    Graphics::GraphicsSubmitFailure GetLastSubmitFailure() const noexcept override
    {
        return m_graphics.GetLastSubmitFailure();
    }

    Graphics::RenderBackendStatus GetStatus() const noexcept override
    {
        return m_graphics.GetStatus();
    }
    Graphics::RenderBackendCapabilities GetCapabilities() const noexcept override
    {
        return m_graphics.GetCapabilities();
    }
    Graphics::GraphicsResourceMemoryReport GetResourceMemoryReport()
        const noexcept override
    {
        return m_graphics.GetResourceMemoryReport();
    }
    Graphics::GraphicsResourceFailure GetLastResourceFailure()
        const noexcept override
    {
        return m_graphics.GetLastResourceFailure();
    }
    Graphics::GraphicsResourceLeakSummary GetLastShutdownResourceLeakSummary()
        const noexcept override
    {
        return m_graphics.GetLastShutdownResourceLeakSummary();
    }
    Graphics::GraphicsResourceQueryResult QueryResource(
        Graphics::GraphicsResourceKind kind,
        Graphics::GraphicsHandle handle) const override
    {
        return m_graphics.QueryResource(kind, handle);
    }

    RenderFrameCapture capture{};
    RenderCaptureResult captureResult = RenderCaptureResult::kCopyFailed;
    std::uint32_t destroyedTextureCount = 0;

private:
    Graphics::IGraphicsBackend& m_graphics;
    TestDiligentRenderBackend& m_frames;
};

struct Quad
{
    Graphics::BufferHandle vertices{};
    Graphics::BufferHandle indices{};
};

void DrawQuad(Graphics::GraphicsCommandList& commands,
              Graphics::PipelineHandle pipeline,
              Graphics::BindingSetHandle bindingSet,
              const Quad& quad)
{
    ASSERT_TRUE(commands.SetPipeline(pipeline));
    ASSERT_TRUE(commands.SetBindingSet(bindingSet));
    ASSERT_TRUE(commands.SetVertexBuffer(quad.vertices));
    ASSERT_TRUE(commands.SetIndexBuffer(quad.indices));
    ASSERT_TRUE(commands.DrawIndexed({6u}));
}

} // namespace

class RenderGraphGPU : public BindingGPU
{
protected:
    void SetUp() override
    {
        BindingGPU::SetUp();
        if (IsSkipped())
        {
            return;
        }
        m_gfx = CreateNativeGraphicsBackend();
        m_capturing = std::make_unique<CapturingBackend>(*m_gfx, m_Backend);
        m_layout = m_gfx->CreateBindingLayout(MakeNativeAlbedoBindingLayout());
        m_sampler = CreateNativeSampler(*m_gfx, true, false);
        m_quad.vertices =
            CreateNativeTexturedVertexBuffer(*m_gfx, TexturedQuadVertices());
        m_quad.indices = CreateNativeQuadIndexBuffer(*m_gfx);
        const auto red = CreateNativeTexture(*m_gfx, SolidTexture(255u, 0u, 0u));
        m_redSet = m_gfx->CreateBindingSet(
            MakeNativeAlbedoBindingSet(m_layout, red, m_sampler));
        m_offscreenPipeline = CreatePipeline(
            Graphics::ResourceFormat::Rgba8Unorm, true);
        m_swapchainPipeline = CreateNativeAlbedoPipeline(*m_gfx, m_layout);
    }

    void TearDown() override
    {
        if (m_capturing)
        {
            m_executor.ReleasePooledTextures(*m_capturing);
        }
        m_capturing.reset();
        m_gfx.reset();
        BindingGPU::TearDown();
    }

    /// Albedo pipeline for an offscreen target with a Depth32 depth target.
    [[nodiscard]] Graphics::PipelineHandle CreatePipeline(
        Graphics::ResourceFormat colorFormat,
        bool depthTest)
    {
        Graphics::PipelineDesc desc{};
        desc.debugName = "RenderGraphGPUOffscreenPipeline";
        desc.vertexShader =
            CreateNativeAlbedoShader(*m_gfx, Graphics::ShaderStage::Vertex);
        desc.fragmentShader =
            CreateNativeAlbedoShader(*m_gfx, Graphics::ShaderStage::Fragment);
        desc.bindingLayout = m_layout;
        desc.colorFormat = colorFormat;
        desc.depthFormat = Graphics::ResourceFormat::Depth32Float;
        desc.depthTest = depthTest;
        desc.depthWrite = depthTest;
        desc.cullMode = Graphics::CullMode::None;
        desc.vertexLayout.push_back({
            0u, 0u,
            static_cast<std::uint32_t>(offsetof(NativeTexturedVertex, position)),
            Graphics::VertexElementFormat::Float32x3});
        desc.vertexLayout.push_back({
            1u, 0u,
            static_cast<std::uint32_t>(offsetof(NativeTexturedVertex, uv)),
            Graphics::VertexElementFormat::Float32x2});
        return m_gfx->CreatePipeline(desc);
    }

    /// Binding set that samples @p texture, made once per pooled texture. The
    /// pool hands the same handle back each frame, so this stays small.
    [[nodiscard]] Graphics::BindingSetHandle SampleSet(Graphics::TextureHandle texture)
    {
        const auto key = (static_cast<std::uint64_t>(texture.index) << 32u) |
                         texture.generation;
        auto found = m_sampleSets.find(key);
        if (found == m_sampleSets.end())
        {
            found = m_sampleSets
                        .emplace(key, m_gfx->CreateBindingSet(MakeNativeAlbedoBindingSet(
                                          m_layout, texture, m_sampler)))
                        .first;
        }
        return found->second;
    }

    /// scene: clear the offscreen color green and its depth to @p clearDepth,
    /// then draw the red quad at depth 0.5. present: clear the swapchain blue
    /// and draw the offscreen color on the same quad.
    void BuildGraph(RG::RenderGraph& graph, float clearDepth)
    {
        RG::RGTextureDesc colorDesc;
        colorDesc.debugName = "scene color";
        colorDesc.sizing = RG::RGTextureSizing::MatchSwapchain;
        RG::RGTextureDesc depthDesc;
        depthDesc.debugName = "scene depth";
        depthDesc.sizing = RG::RGTextureSizing::MatchSwapchain;
        depthDesc.format = Graphics::ResourceFormat::Depth32Float;
        depthDesc.usage = Graphics::TextureUsageFlags::DepthStencil;

        const auto color = graph.AddTexture(colorDesc);
        const auto depth = graph.AddTexture(depthDesc);
        const auto swapchain = graph.ImportSwapchain();

        graph.AddPass(
            "scene",
            {},
            {{color, RG::RGAccess::Write}, {depth, RG::RGAccess::Write}},
            [this, color, depth, clearDepth](RG::RGPassContext& context)
            {
                Graphics::GraphicsRenderPassDesc pass{};
                pass.colorCount = 1u;
                pass.colors[0].target = context.Texture(color);
                pass.colors[0].load = Graphics::GraphicsLoadOp::Clear;
                pass.colors[0].clearColor = {0.0f, 1.0f, 0.0f, 1.0f};
                pass.depth.target = context.Texture(depth);
                pass.depth.load = Graphics::GraphicsLoadOp::Clear;
                pass.depth.clearDepth = clearDepth;
                auto& commands = context.Commands();
                ASSERT_TRUE(commands.BeginRenderPass(pass));
                DrawQuad(commands, m_offscreenPipeline, m_redSet, m_quad);
                ASSERT_TRUE(commands.EndRenderPass());
            });
        graph.AddPass(
            "present",
            {{color, RG::RGAccess::Read}},
            {{swapchain, RG::RGAccess::Write}},
            [this, color, swapchain](RG::RGPassContext& context)
            {
                Graphics::GraphicsRenderPassDesc pass{};
                pass.colorCount = 1u;
                pass.colors[0].target = context.Texture(swapchain);
                pass.colors[0].load = Graphics::GraphicsLoadOp::Clear;
                pass.colors[0].clearColor = {0.0f, 0.0f, 1.0f, 1.0f};
                auto& commands = context.Commands();
                ASSERT_TRUE(commands.BeginRenderPass(pass));
                DrawQuad(commands,
                         m_swapchainPipeline,
                         SampleSet(context.Texture(color)),
                         m_quad);
                ASSERT_TRUE(commands.EndRenderPass());
            });
    }

    [[nodiscard]] SagaTests::Render::Rgba8 Row(float fraction) const
    {
        const auto& capture = m_capturing->capture;
        return SagaTests::Render::PixelAt(
            capture,
            static_cast<std::uint32_t>(fraction * static_cast<float>(capture.width)),
            capture.height / 2u);
    }

    std::unique_ptr<DiligentBackend> m_gfx;
    std::unique_ptr<CapturingBackend> m_capturing;
    RG::RenderGraphFrameExecutor m_executor;
    Graphics::BindingLayoutHandle m_layout{};
    Graphics::SamplerHandle m_sampler{};
    Quad m_quad{};
    Graphics::BindingSetHandle m_redSet{};
    Graphics::PipelineHandle m_offscreenPipeline{};
    Graphics::PipelineHandle m_swapchainPipeline{};
    std::map<std::uint64_t, Graphics::BindingSetHandle> m_sampleSets;
};

TEST_F(RenderGraphGPU, OffscreenColorIsSampledOntoTheSwapchain)
{
    ASSERT_TRUE(m_offscreenPipeline.IsValid());
    RG::RenderGraph graph;
    BuildGraph(graph, 1.0f);
    ASSERT_TRUE(graph.Compile());

    const auto result = m_executor.Execute(graph, *m_capturing);

    ASSERT_TRUE(result.submitted)
        << "skip " << static_cast<int>(result.skipReason) << " submit "
        << static_cast<int>(m_gfx->GetLastSubmitFailure());
    EXPECT_EQ(result.rejectedResourceAccessCount, 0u);
    ASSERT_EQ(m_capturing->captureResult, RenderCaptureResult::kSuccess);
    // Outside the presented quad: the swapchain clear.
    EXPECT_TRUE(SagaTests::Render::ColorNear(Row(0.05f), Blue(), 12u));
    // Inside it, near its edge: the offscreen clear, sampled.
    EXPECT_TRUE(SagaTests::Render::ColorNear(Row(0.15f), Green(), 12u));
    // Centre: the red quad drawn offscreen, sampled.
    EXPECT_TRUE(SagaTests::Render::ColorNear(Row(0.5f), Red(), 12u));
}

TEST_F(RenderGraphGPU, DepthTargetHidesAQuadBehindIt)
{
    RG::RenderGraph graph;
    BuildGraph(graph, 0.25f);
    ASSERT_TRUE(graph.Compile());

    const auto result = m_executor.Execute(graph, *m_capturing);

    ASSERT_TRUE(result.submitted);
    ASSERT_EQ(m_capturing->captureResult, RenderCaptureResult::kSuccess);
    EXPECT_TRUE(SagaTests::Render::ColorNear(Row(0.5f), Green(), 12u));
}

TEST_F(RenderGraphGPU, PooledTargetsSurviveFramesAndFollowResize)
{
    RG::RenderGraph graph;
    BuildGraph(graph, 1.0f);
    ASSERT_TRUE(graph.Compile());

    ASSERT_TRUE(m_executor.Execute(graph, *m_capturing).submitted);
    ASSERT_TRUE(m_executor.Execute(graph, *m_capturing).submitted);
    EXPECT_EQ(m_executor.PooledTextureCount(), 2u);
    EXPECT_EQ(m_capturing->destroyedTextureCount, 0u);

    // Vulkan sizes the swapchain from the window, so the window moves first.
    SDL_SetWindowSize(m_Window, 400, 300);
    m_gfx->Resize(400u, 300u);
    ASSERT_EQ(m_gfx->GetSwapchainExtent(), (Graphics::GraphicsExtent{400u, 300u}));
    const auto result = m_executor.Execute(graph, *m_capturing);

    ASSERT_TRUE(result.submitted);
    EXPECT_EQ(m_capturing->destroyedTextureCount, 2u);
    EXPECT_EQ(m_executor.PooledTextureCount(), 2u);
    ASSERT_EQ(m_capturing->captureResult, RenderCaptureResult::kSuccess);
    EXPECT_EQ(m_capturing->capture.width, 400u);
    EXPECT_TRUE(SagaTests::Render::ColorNear(Row(0.5f), Red(), 12u));
}

TEST_F(RenderGraphGPU, GraphDumpIsTheSameEveryBuild)
{
    RG::RenderGraph first;
    BuildGraph(first, 1.0f);
    ASSERT_TRUE(first.Compile());
    RG::RenderGraph second;
    BuildGraph(second, 1.0f);
    ASSERT_TRUE(second.Compile());

    EXPECT_EQ(first.DumpLastCompile(), second.DumpLastCompile());
    EXPECT_NE(first.DumpLastCompile().find("imported=swapchain"),
              std::string::npos);
}
