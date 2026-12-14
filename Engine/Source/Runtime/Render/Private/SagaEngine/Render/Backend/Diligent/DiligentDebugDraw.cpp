// SPDX-License-Identifier: MPL-2.0
#include "DiligentDebugDraw.h"
#include "DeviceContext.h"
#include "MapHelper.hpp"
#include "RenderDevice.h"

#include <algorithm>
#include <cstring>

namespace SagaEngine::Render::Backend
{
namespace
{
constexpr char kVS[] = R"(
struct Output { float4 position : SV_Position; float4 color : COLOR0; };
Output main(float4 position : ATTRIB0, float4 color : ATTRIB1)
{
    Output o;
    o.position = position;
    o.color = color;
    return o;
})";

constexpr char kPS[] = R"(
float4 main(float4 position : SV_Position, float4 color : COLOR0) : SV_Target
{
    return color;
})";
} // namespace

Diligent::IPipelineState* DebugDrawPass::GetPipeline(Diligent::IRenderDevice& device,
    Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth, Mode mode)
{
    using namespace Diligent;
    for (auto& p : pipelines)
        if (p.color == color && p.depth == depth && p.mode == mode) return p.state;

    ShaderCreateInfo shader;
    shader.SourceLanguage = SHADER_SOURCE_LANGUAGE_HLSL;
    shader.EntryPoint = "main";
    shader.Desc.UseCombinedTextureSamplers = True;
    if (!vs)
    {
        shader.Desc.ShaderType = SHADER_TYPE_VERTEX;
        shader.Desc.Name = "DebugDraw VS";
        shader.Source = kVS;
        device.CreateShader(shader, &vs);
    }
    if (!ps)
    {
        shader.Desc.ShaderType = SHADER_TYPE_PIXEL;
        shader.Desc.Name = "DebugDraw PS";
        shader.Source = kPS;
        device.CreateShader(shader, &ps);
    }
    if (!vs || !ps) return nullptr;

    GraphicsPipelineStateCreateInfo ci;
    ci.PSODesc.Name = "DebugDraw";
    ci.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    ci.pVS = vs;
    ci.pPS = ps;
    auto& gp = ci.GraphicsPipeline;
    gp.NumRenderTargets = 1;
    gp.RTVFormats[0] = color;
    gp.DSVFormat = depth;
    gp.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    gp.RasterizerDesc.CullMode = CULL_MODE_NONE;
    gp.DepthStencilDesc.DepthEnable = mode != Mode::Overlay && depth != TEX_FORMAT_UNKNOWN;
    gp.DepthStencilDesc.DepthWriteEnable = mode == Mode::Tested && depth != TEX_FORMAT_UNKNOWN;
    gp.DepthStencilDesc.DepthFunc = mode == Mode::Hidden ? COMPARISON_FUNC_GREATER : COMPARISON_FUNC_LESS_EQUAL;
    auto& blend = gp.BlendDesc.RenderTargets[0];
    blend.BlendEnable = True;
    blend.SrcBlend = BLEND_FACTOR_SRC_ALPHA;
    blend.DestBlend = BLEND_FACTOR_INV_SRC_ALPHA;
    blend.SrcBlendAlpha = BLEND_FACTOR_ONE;
    blend.DestBlendAlpha = BLEND_FACTOR_INV_SRC_ALPHA;
    const LayoutElement layout[] = {{0,0,4,VT_FLOAT32,False},{1,0,4,VT_FLOAT32,False}};
    gp.InputLayout.LayoutElements = layout;
    gp.InputLayout.NumElements = 2;
    RefCntAutoPtr<IPipelineState> pso;
    device.CreateGraphicsPipelineState(ci, &pso);
    if (!pso) return nullptr;
    pipelines.push_back({color, depth, mode, pso});
    return pipelines.back().state;
}

void DebugDrawPass::Draw(Diligent::IRenderDevice& device, Diligent::IDeviceContext& ctx,
    Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth,
    Mode mode, const DebugDraw::Vertices& vertices)
{
    using namespace Diligent;
    if (vertices.empty() || (mode == Mode::Hidden && depth == TEX_FORMAT_UNKNOWN)) return;
    auto* pso = GetPipeline(device, color, depth, mode);
    if (!pso) return;
    static_assert(sizeof(DebugDraw::Vertex) == sizeof(float)*8);
    const auto bytes = vertices.size() * sizeof(DebugDraw::Vertex);
    if (!buffer || buffer->GetDesc().Size < bytes)
    {
        BufferDesc desc;
        desc.Name = "DebugDraw stream";
        desc.Size = std::max<Uint64>(65536, bytes + bytes/2);
        desc.BindFlags = BIND_VERTEX_BUFFER;
        desc.Usage = USAGE_DYNAMIC;
        desc.CPUAccessFlags = CPU_ACCESS_WRITE;
        buffer.Release();
        device.CreateBuffer(desc, nullptr, &buffer);
        if (!buffer) return;
    }
    {
        MapHelper<DebugDraw::Vertex> data(&ctx, buffer, MAP_WRITE, MAP_FLAG_DISCARD);
        if (!data) return;
        std::memcpy(static_cast<DebugDraw::Vertex*>(data), vertices.data(), bytes);
    }
    IBuffer* vb = buffer;
    Uint64 offset = 0;
    ctx.SetPipelineState(pso);
    ctx.SetVertexBuffers(0, 1, &vb, &offset, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                         SET_VERTEX_BUFFERS_FLAG_RESET);
    DrawAttribs draw;
    draw.NumVertices = static_cast<Uint32>(vertices.size());
    draw.Flags = DRAW_FLAG_VERIFY_ALL;
    ctx.Draw(draw);
}

void DebugDrawPass::DrawWorld(Diligent::IRenderDevice& device, Diligent::IDeviceContext& ctx,
    Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth)
{
    Draw(device,ctx,color,depth,Mode::Tested,batches.tested);
    Draw(device,ctx,color,depth,Mode::Hidden,batches.hidden);
    Draw(device,ctx,color,depth,Mode::Overlay,batches.overlay);
}

void DebugDrawPass::DrawScreen(Diligent::IRenderDevice& device, Diligent::IDeviceContext& ctx,
    Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth)
{
    Draw(device,ctx,color,depth,Mode::Overlay,batches.screen);
}
} // namespace SagaEngine::Render::Backend
