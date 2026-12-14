// SPDX-License-Identifier: MPL-2.0
#include "DiligentDebugDraw.h"
#include "DeviceContext.h"
#include "MapHelper.hpp"
#include "RenderDevice.h"

#include <algorithm>
#include <cstring>
#include <type_traits>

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

constexpr char kGlyphVS[] = R"(
struct Output { float4 position : SV_Position; float4 color : COLOR0; float2 uv : TEX_COORD; };
Output main(float4 position : ATTRIB0, float4 color : ATTRIB1, float2 uv : ATTRIB2)
{
    Output o;
    o.position = position;
    o.color = color;
    o.uv = uv;
    return o;
})";

constexpr char kGlyphPS[] = R"(
Texture2D g_Atlas;
SamplerState g_Atlas_sampler;
float4 main(float4 position : SV_Position, float4 color : COLOR0, float2 uv : TEX_COORD) : SV_Target
{
    return float4(color.rgb, color.a * g_Atlas.Sample(g_Atlas_sampler, uv).a);
})";
} // namespace

DebugDrawPass::Pipeline* DebugDrawPass::GetPipeline(Diligent::IRenderDevice& device,
    Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth, Mode mode, bool text)
{
    using namespace Diligent;
    for (auto& p : pipelines)
        if (p.color == color && p.depth == depth && p.mode == mode && p.text == text) return &p;

    auto& vertex = text ? glyphVS : vs;
    auto& pixel = text ? glyphPS : ps;
    ShaderCreateInfo shader;
    shader.SourceLanguage = SHADER_SOURCE_LANGUAGE_HLSL;
    shader.EntryPoint = "main";
    shader.Desc.UseCombinedTextureSamplers = True;
    if (!vertex)
    {
        shader.Desc.ShaderType = SHADER_TYPE_VERTEX;
        shader.Desc.Name = "DebugDraw VS";
        shader.Source = text ? kGlyphVS : kVS;
        device.CreateShader(shader, &vertex);
    }
    if (!pixel)
    {
        shader.Desc.ShaderType = SHADER_TYPE_PIXEL;
        shader.Desc.Name = "DebugDraw PS";
        shader.Source = text ? kGlyphPS : kPS;
        device.CreateShader(shader, &pixel);
    }
    if (!vertex || !pixel) return nullptr;

    GraphicsPipelineStateCreateInfo ci;
    ci.PSODesc.Name = "DebugDraw";
    ci.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    ci.pVS = vertex;
    ci.pPS = pixel;
    auto& gp = ci.GraphicsPipeline;
    gp.NumRenderTargets = 1;
    gp.RTVFormats[0] = color;
    gp.DSVFormat = depth;
    gp.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    gp.RasterizerDesc.CullMode = CULL_MODE_NONE;
    gp.DepthStencilDesc.DepthEnable = mode != Mode::Overlay && depth != TEX_FORMAT_UNKNOWN;
    gp.DepthStencilDesc.DepthWriteEnable = !text && mode == Mode::Tested && depth != TEX_FORMAT_UNKNOWN;
    gp.DepthStencilDesc.DepthFunc = mode == Mode::Hidden ? COMPARISON_FUNC_GREATER : COMPARISON_FUNC_LESS_EQUAL;
    auto& blend = gp.BlendDesc.RenderTargets[0];
    blend.BlendEnable = True;
    blend.SrcBlend = BLEND_FACTOR_SRC_ALPHA;
    blend.DestBlend = BLEND_FACTOR_INV_SRC_ALPHA;
    blend.SrcBlendAlpha = BLEND_FACTOR_ONE;
    blend.DestBlendAlpha = BLEND_FACTOR_INV_SRC_ALPHA;
    const LayoutElement layout[] = {{0,0,4,VT_FLOAT32,False},{1,0,4,VT_FLOAT32,False},{2,0,2,VT_FLOAT32,False}};
    gp.InputLayout.LayoutElements = layout;
    gp.InputLayout.NumElements = text ? 3 : 2;
    SamplerDesc sampler;
    sampler.MinFilter = sampler.MagFilter = sampler.MipFilter = FILTER_TYPE_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = TEXTURE_ADDRESS_CLAMP;
    const ImmutableSamplerDesc immutable{SHADER_TYPE_PIXEL, "g_Atlas", sampler};
    if (text)
    {
        ci.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
        ci.PSODesc.ResourceLayout.ImmutableSamplers = &immutable;
        ci.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
    }
    RefCntAutoPtr<IPipelineState> pso;
    device.CreateGraphicsPipelineState(ci, &pso);
    if (!pso) return nullptr;
    RefCntAutoPtr<IShaderResourceBinding> binding;
    if (text)
    {
        pso->CreateShaderResourceBinding(&binding, true);
        if (!binding) return nullptr;
    }
    pipelines.push_back({color, depth, mode, text, pso, binding});
    return &pipelines.back();
}

template<class V>
void DebugDrawPass::Draw(Diligent::IRenderDevice& device, Diligent::IDeviceContext& ctx,
    Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth,
    Mode mode, const std::vector<V>& vertices, Diligent::ITextureView* atlas)
{
    using namespace Diligent;
    if (vertices.empty() || (mode == Mode::Hidden && depth == TEX_FORMAT_UNKNOWN)) return;
    constexpr bool text = std::is_same_v<V, DebugDraw::GlyphVertex>;
    if constexpr (text)
        if (!atlas) return;
    auto* pso = GetPipeline(device, color, depth, mode, text);
    if (!pso) return;
    static_assert(sizeof(DebugDraw::Vertex) == sizeof(float)*8);
    static_assert(sizeof(DebugDraw::GlyphVertex) == sizeof(float)*10);
    const auto bytes = vertices.size() * sizeof(V);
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
        MapHelper<V> data(&ctx, buffer, MAP_WRITE, MAP_FLAG_DISCARD);
        if (!data) return;
        std::memcpy(static_cast<V*>(data), vertices.data(), bytes);
    }
    IBuffer* vb = buffer;
    Uint64 offset = 0;
    ctx.SetPipelineState(pso->state);
    if constexpr (text)
    {
        auto* variable = pso->binding->GetVariableByName(SHADER_TYPE_PIXEL, "g_Atlas");
        if (!variable) return;
        variable->Set(atlas);
        ctx.CommitShaderResources(pso->binding, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    }
    ctx.SetVertexBuffers(0, 1, &vb, &offset, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                         SET_VERTEX_BUFFERS_FLAG_RESET);
    DrawAttribs draw;
    draw.NumVertices = static_cast<Uint32>(vertices.size());
    draw.Flags = DRAW_FLAG_VERIFY_ALL;
    ctx.Draw(draw);
}

void DebugDrawPass::DrawWorld(Diligent::IRenderDevice& device, Diligent::IDeviceContext& ctx,
    Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth, Diligent::ITextureView* atlas)
{
    Draw(device,ctx,color,depth,Mode::Tested,batches.tested);
    Draw(device,ctx,color,depth,Mode::Hidden,batches.hidden);
    Draw(device,ctx,color,depth,Mode::Overlay,batches.overlay);
    Draw(device,ctx,color,depth,Mode::Tested,batches.text.tested,atlas);
    Draw(device,ctx,color,depth,Mode::Hidden,batches.text.hidden,atlas);
    Draw(device,ctx,color,depth,Mode::Overlay,batches.text.overlay,atlas);
}

void DebugDrawPass::DrawScreen(Diligent::IRenderDevice& device, Diligent::IDeviceContext& ctx,
    Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth, Diligent::ITextureView* atlas)
{
    Draw(device,ctx,color,depth,Mode::Overlay,batches.screen);
    Draw(device,ctx,color,depth,Mode::Overlay,batches.text.screen,atlas);
}
} // namespace SagaEngine::Render::Backend
