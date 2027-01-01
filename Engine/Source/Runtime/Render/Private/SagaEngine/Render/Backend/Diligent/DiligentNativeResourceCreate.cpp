// SPDX-License-Identifier: MPL-2.0
/// @file DiligentNativeResourceCreate.cpp
/// @brief Creating Diligent buffers, textures, samplers, shaders and pipelines
///        for tokens and handles.

#include "SagaEngine/Render/Backend/Diligent/DiligentNativeResourceOwner.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentNativeResourceOwnerImpl.h"

#include "SagaEngine/Render/Backend/Diligent/DiligentNativeTextureFactory.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentPipelineResourceLayout.h"

#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "Buffer.h"
#include "Texture.h"
#include "Sampler.h"
#include "Shader.h"
#include "PipelineState.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>
namespace SagaEngine::Render::Backend
{
using namespace DiligentNativeResourceDetail;

namespace Gfx = ::SagaEngine::Graphics;

namespace
{

template <typename HandleT>
[[nodiscard]] constexpr HandleT MakeHandle(
    std::uint32_t index,
    std::uint32_t generation) noexcept
{
    HandleT handle{};
    handle.index = index;
    handle.generation = generation;
    return handle;
}

void SetDiagnostic(std::string* out, const char* message)
{
    if (out)
    {
        *out = message;
    }
}

[[nodiscard]] Diligent::FILTER_TYPE ToFilter(Gfx::FilterMode mode) noexcept
{
    return mode == Gfx::FilterMode::Nearest ? Diligent::FILTER_TYPE_POINT
                                            : Diligent::FILTER_TYPE_LINEAR;
}

[[nodiscard]] Diligent::FILTER_TYPE ToComparisonFilter(Gfx::FilterMode mode) noexcept
{
    return mode == Gfx::FilterMode::Nearest ? Diligent::FILTER_TYPE_COMPARISON_POINT
                                            : Diligent::FILTER_TYPE_COMPARISON_LINEAR;
}

[[nodiscard]] Diligent::TEXTURE_ADDRESS_MODE ToAddress(
    Gfx::AddressMode mode) noexcept
{
    using namespace Diligent;
    switch (mode)
    {
    case Gfx::AddressMode::ClampToEdge:
        return TEXTURE_ADDRESS_CLAMP;
    case Gfx::AddressMode::Repeat:
        return TEXTURE_ADDRESS_WRAP;
    case Gfx::AddressMode::MirrorRepeat:
        return TEXTURE_ADDRESS_MIRROR;
    default:
        return TEXTURE_ADDRESS_UNKNOWN;
    }
}

[[nodiscard]] Diligent::CULL_MODE ToCullMode(Gfx::CullMode mode) noexcept
{
    switch (mode)
    {
    case Gfx::CullMode::Back:
        return Diligent::CULL_MODE_BACK;
    case Gfx::CullMode::Front:
        return Diligent::CULL_MODE_FRONT;
    case Gfx::CullMode::None:
    default:
        return Diligent::CULL_MODE_NONE;
    }
}

[[nodiscard]] Diligent::SHADER_TYPE ToShaderType(
    Gfx::ShaderStage stage) noexcept
{
    switch (stage)
    {
    case Gfx::ShaderStage::Vertex:
        return Diligent::SHADER_TYPE_VERTEX;
    case Gfx::ShaderStage::Fragment:
        return Diligent::SHADER_TYPE_PIXEL;
    case Gfx::ShaderStage::Compute:
        return Diligent::SHADER_TYPE_COMPUTE;
    default:
        return Diligent::SHADER_TYPE_UNKNOWN;
    }
}

[[nodiscard]] Diligent::PRIMITIVE_TOPOLOGY ToTopology(
    Gfx::PrimitiveTopology topology) noexcept
{
    using namespace Diligent;
    switch (topology)
    {
    case Gfx::PrimitiveTopology::TriangleList:
        return PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    case Gfx::PrimitiveTopology::TriangleStrip:
        return PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    case Gfx::PrimitiveTopology::LineList:
        return PRIMITIVE_TOPOLOGY_LINE_LIST;
    default:
        return PRIMITIVE_TOPOLOGY_UNDEFINED;
    }
}

[[nodiscard]] Diligent::LayoutElement ToLayoutElement(
    const Gfx::VertexAttributeDesc& attr) noexcept
{
    using namespace Diligent;
    switch (attr.format)
    {
    case Gfx::VertexElementFormat::Float32:
        return {attr.semanticIndex, attr.bufferSlot, 1u, VT_FLOAT32, False,
                attr.offsetBytes};
    case Gfx::VertexElementFormat::Float32x2:
        return {attr.semanticIndex, attr.bufferSlot, 2u, VT_FLOAT32, False,
                attr.offsetBytes};
    case Gfx::VertexElementFormat::Float32x3:
        return {attr.semanticIndex, attr.bufferSlot, 3u, VT_FLOAT32, False,
                attr.offsetBytes};
    case Gfx::VertexElementFormat::Float32x4:
        return {attr.semanticIndex, attr.bufferSlot, 4u, VT_FLOAT32, False,
                attr.offsetBytes};
    case Gfx::VertexElementFormat::Uint8x4Norm:
        return {attr.semanticIndex, attr.bufferSlot, 4u, VT_UINT8, True,
                attr.offsetBytes};
    case Gfx::VertexElementFormat::Uint8x4:
    default:
        return {attr.semanticIndex, attr.bufferSlot, 4u, VT_UINT8, False,
                attr.offsetBytes};
    }
}

[[nodiscard]] std::vector<std::uint8_t> CopyBufferPayload(
    const Gfx::BufferDesc& desc,
    Gfx::GraphicsDataView initialData)
{
    std::vector<std::uint8_t> payload(
        static_cast<std::size_t>(desc.sizeBytes),
        0u);
    if (initialData.data && initialData.sizeBytes != 0u)
    {
        std::memcpy(
            payload.data(),
            initialData.data,
            static_cast<std::size_t>(initialData.sizeBytes));
    }
    return payload;
}

} // namespace

std::uint64_t DiligentNativeResourceOwner::CreateBufferForToken(
    DiligentNativeBufferToken token,
    const Gfx::BufferDesc& desc,
    Gfx::GraphicsDataView initialData,
    std::string* diagnostic)
{
    if (token.kind != DiligentNativeResourceKind::Buffer ||
        m_Impl->ContainsToken(m_Impl->buffers, token))
    {
        SetDiagnostic(diagnostic, "Duplicate or wrong-kind native buffer token");
        return 0u;
    }

    if (!CanCreateNative())
    {
        SetDiagnostic(diagnostic, "Diligent device services are not bound");
        return 0u;
    }

    if (!IsBufferSizeSupported(desc.sizeBytes))
    {
        SetDiagnostic(diagnostic, "Unsupported Saga buffer size");
        return 0u;
    }

    if (initialData.sizeBytes != 0u &&
        (!initialData.data || initialData.sizeBytes > desc.sizeBytes))
    {
        SetDiagnostic(diagnostic, "Invalid Saga buffer initial data");
        return 0u;
    }

    const auto bindFlags = ToBindFlags(desc.usage);
    if (bindFlags == Diligent::BIND_NONE)
    {
        SetDiagnostic(diagnostic, "Unsupported Saga buffer usage");
        return 0u;
    }

    auto payload = CopyBufferPayload(desc, initialData);

    Diligent::BufferDesc nativeDesc;
    nativeDesc.Name = desc.debugName.empty() ? nullptr : desc.debugName.c_str();
    nativeDesc.Size = desc.sizeBytes;
    nativeDesc.BindFlags = bindFlags;
    nativeDesc.Usage = desc.dynamic ? Diligent::USAGE_DYNAMIC
                                    : Diligent::USAGE_IMMUTABLE;
    nativeDesc.CPUAccessFlags =
        desc.dynamic ? Diligent::CPU_ACCESS_WRITE
                     : Diligent::CPU_ACCESS_NONE;

    Diligent::BufferData data;
    data.pData = payload.data();
    data.DataSize = desc.sizeBytes;

    Diligent::RefCntAutoPtr<Diligent::IBuffer> buffer;
    m_Impl->services.Device()->CreateBuffer(nativeDesc, &data, &buffer);
    if (!buffer)
    {
        SetDiagnostic(diagnostic, "Diligent buffer creation failed");
        return 0u;
    }

    const auto serial = m_Impl->nextSerial++;
    m_Impl->buffers.push_back(
        {token, {}, serial, serial, 0u, 0u, desc.sizeBytes, desc.debugName,
         true, false, {buffer}});
    return serial;
}

std::uint64_t DiligentNativeResourceOwner::CreateTextureForToken(
    DiligentNativeTextureToken token,
    const Gfx::TextureDesc& desc,
    Gfx::GraphicsDataView initialData,
    std::string* diagnostic)
{
    if (token.kind != DiligentNativeResourceKind::Texture ||
        m_Impl->ContainsToken(m_Impl->textures, token))
    {
        SetDiagnostic(diagnostic, "Duplicate or wrong-kind native texture token");
        return 0u;
    }

    if (!CanCreateNative())
    {
        SetDiagnostic(diagnostic, "Diligent device services are not bound");
        return 0u;
    }

    auto native = CreateNativeTexture(
        *m_Impl->services.Device(), desc, initialData, diagnostic);
    if (!native.texture)
    {
        return 0u;
    }

    const auto serial = m_Impl->nextSerial++;
    m_Impl->textures.push_back(
        {token, {}, serial, serial, 0u, 0u, native.bytes, desc.debugName,
         true, false, std::move(native)});
    return serial;
}

std::uint64_t DiligentNativeResourceOwner::CreateSamplerForToken(
    DiligentNativeSamplerToken token,
    const Gfx::SamplerDesc& desc,
    std::string* diagnostic)
{
    if (token.kind != DiligentNativeResourceKind::Sampler ||
        m_Impl->ContainsToken(m_Impl->samplers, token))
    {
        SetDiagnostic(diagnostic, "Duplicate or wrong-kind native sampler token");
        return 0u;
    }

    if (!CanCreateNative())
    {
        SetDiagnostic(diagnostic, "Diligent device services are not bound");
        return 0u;
    }

    const bool pointClamp =
        desc.minFilter == Gfx::FilterMode::Nearest &&
        desc.magFilter == Gfx::FilterMode::Nearest &&
        desc.addressU == Gfx::AddressMode::ClampToEdge &&
        desc.addressV == Gfx::AddressMode::ClampToEdge;
    const bool linearClamp =
        desc.minFilter == Gfx::FilterMode::Linear &&
        desc.magFilter == Gfx::FilterMode::Linear &&
        desc.addressU == Gfx::AddressMode::ClampToEdge &&
        desc.addressV == Gfx::AddressMode::ClampToEdge;
    const bool linearWrap =
        desc.minFilter == Gfx::FilterMode::Linear &&
        desc.magFilter == Gfx::FilterMode::Linear &&
        desc.addressU == Gfx::AddressMode::Repeat &&
        desc.addressV == Gfx::AddressMode::Repeat;
    if (!pointClamp && !linearClamp && !linearWrap)
    {
        SetDiagnostic(diagnostic, "Unsupported native Saga sampler mode");
        return 0u;
    }

    Diligent::SamplerDesc nativeDesc;
    nativeDesc.Name = desc.debugName.empty() ? nullptr : desc.debugName.c_str();
    if (desc.maxAnisotropy > 1u)
    {
        nativeDesc.MinFilter = Diligent::FILTER_TYPE_ANISOTROPIC;
        nativeDesc.MagFilter = Diligent::FILTER_TYPE_ANISOTROPIC;
        nativeDesc.MipFilter = Diligent::FILTER_TYPE_ANISOTROPIC;
        nativeDesc.MaxAnisotropy = desc.maxAnisotropy;
    }
    else if (desc.compare != Gfx::SamplerCompare::None)
    {
        nativeDesc.MinFilter = ToComparisonFilter(desc.minFilter);
        nativeDesc.MagFilter = ToComparisonFilter(desc.magFilter);
        nativeDesc.MipFilter = Diligent::FILTER_TYPE_COMPARISON_POINT;
        nativeDesc.ComparisonFunc = desc.compare == Gfx::SamplerCompare::LessEqual
                                        ? Diligent::COMPARISON_FUNC_LESS_EQUAL
                                        : Diligent::COMPARISON_FUNC_GREATER_EQUAL;
    }
    else
    {
        nativeDesc.MinFilter = ToFilter(desc.minFilter);
        nativeDesc.MagFilter = ToFilter(desc.magFilter);
        nativeDesc.MipFilter = ToFilter(desc.minFilter);
    }
    nativeDesc.AddressU = ToAddress(desc.addressU);
    nativeDesc.AddressV = ToAddress(desc.addressV);
    nativeDesc.AddressW = ToAddress(desc.addressW);
    nativeDesc.MipLODBias = desc.mipLodBias;

    Diligent::RefCntAutoPtr<Diligent::ISampler> sampler;
    m_Impl->services.Device()->CreateSampler(nativeDesc, &sampler);
    if (!sampler)
    {
        SetDiagnostic(diagnostic, "Diligent sampler creation failed");
        return 0u;
    }

    const auto serial = m_Impl->nextSerial++;
    m_Impl->samplers.push_back(
        {token, {}, serial, serial, 0u, 0u, 0u, desc.debugName,
         true, false, {sampler, desc}});
    return serial;
}

std::uint64_t DiligentNativeResourceOwner::CreateShaderForToken(
    DiligentNativeShaderToken token,
    const Gfx::ShaderDesc& desc,
    std::string* diagnostic)
{
    if (token.kind != DiligentNativeResourceKind::Shader ||
        m_Impl->ContainsToken(m_Impl->shaders, token))
    {
        SetDiagnostic(diagnostic, "Duplicate or wrong-kind native shader token");
        return 0u;
    }

    if (!CanCreateNative())
    {
        SetDiagnostic(diagnostic, "Diligent device services are not bound");
        return 0u;
    }

    const auto shaderType = ToShaderType(desc.stage);
    if (shaderType == Diligent::SHADER_TYPE_UNKNOWN ||
        desc.source.empty() || desc.entryPoint.empty())
    {
        SetDiagnostic(diagnostic, "Native shaders require a stage, source and entry point");
        return 0u;
    }

    Diligent::ShaderCreateInfo ci;
    ci.SourceLanguage = Diligent::SHADER_SOURCE_LANGUAGE_HLSL;
    ci.Desc.UseCombinedTextureSamplers = Diligent::False;
    ci.Desc.ShaderType = shaderType;
    ci.Desc.Name = desc.debugName.empty() ? nullptr : desc.debugName.c_str();
    ci.EntryPoint = desc.entryPoint.c_str();
    ci.Source = desc.source.c_str();

    Diligent::RefCntAutoPtr<Diligent::IShader> shader;
    m_Impl->services.Device()->CreateShader(ci, &shader);
    if (!shader)
    {
        SetDiagnostic(diagnostic, "Diligent shader creation failed");
        return 0u;
    }

    const auto serial = m_Impl->nextSerial++;
    m_Impl->shaders.push_back(
        {token, {}, serial, serial, 0u, 0u,
         static_cast<std::uint64_t>(desc.source.size()), desc.debugName,
         true, false, {shader, desc}});
    return serial;
}

std::uint64_t DiligentNativeResourceOwner::CreatePipelineForToken(
    DiligentNativePipelineToken token,
    const Gfx::PipelineDesc& desc,
    std::string* diagnostic)
{
    if (Gfx::IsComputePipeline(desc))
    {
        const auto* csSlot = m_Impl->Find(m_Impl->shaders, desc.computeShader);
        return CreateComputePipelineForToken(
            token, csSlot ? csSlot->token : DiligentNativeShaderToken{}, desc, diagnostic);
    }
    const auto* vsSlot = m_Impl->Find(m_Impl->shaders, desc.vertexShader);
    const auto* psSlot = m_Impl->Find(m_Impl->shaders, desc.fragmentShader);
    return CreatePipelineForToken(
        token,
        vsSlot ? vsSlot->token : DiligentNativeShaderToken{},
        psSlot ? psSlot->token : DiligentNativeShaderToken{},
        desc,
        diagnostic);
}

std::uint64_t DiligentNativeResourceOwner::CreatePipelineForToken(
    DiligentNativePipelineToken token,
    DiligentNativeShaderToken vertexShader,
    DiligentNativeShaderToken fragmentShader,
    const Gfx::PipelineDesc& desc,
    std::string* diagnostic)
{
    if (token.kind != DiligentNativeResourceKind::Pipeline ||
        m_Impl->ContainsToken(m_Impl->pipelines, token))
    {
        SetDiagnostic(diagnostic, "Duplicate or wrong-kind native pipeline token");
        return 0u;
    }

    if (!CanCreateNative())
    {
        SetDiagnostic(diagnostic, "Diligent device services are not bound");
        return 0u;
    }

    const auto* vsSlot = m_Impl->Find(m_Impl->shaders, vertexShader);
    const auto* psSlot = m_Impl->Find(m_Impl->shaders, fragmentShader);
    auto* vs = vsSlot ? vsSlot->payload.shader.RawPtr() : nullptr;
    auto* ps = psSlot ? psSlot->payload.shader.RawPtr() : nullptr;
    // A depth-only pipeline (no color target) may leave the PS out.
    const bool depthOnly = desc.colorTargetCount == 0u;
    if (!vs || (!ps && !depthOnly) ||
        vsSlot->payload.desc.stage != Gfx::ShaderStage::Vertex ||
        (ps && psSlot->payload.desc.stage != Gfx::ShaderStage::Fragment))
    {
        SetDiagnostic(diagnostic, "Native pipeline requires native VS and PS handles");
        return 0u;
    }

    const auto colorFormat = ToNativeTextureFormat(desc.colorFormat);
    const auto depthFormat = ToNativeTextureFormat(desc.depthFormat);
    if ((colorFormat == Diligent::TEX_FORMAT_UNKNOWN) != depthOnly ||
        desc.sampleCount == 0u || (depthOnly && depthFormat == Diligent::TEX_FORMAT_UNKNOWN) ||
        (depthFormat == Diligent::TEX_FORMAT_UNKNOWN &&
         (desc.depthFormat != Gfx::ResourceFormat::Unknown || !Gfx::IsValidPipelineDepth(desc))))
    {
        SetDiagnostic(diagnostic, "Unsupported native pipeline format/sample state");
        return 0u;
    }

    std::vector<Diligent::LayoutElement> layout(desc.vertexLayout.size());
    std::transform(desc.vertexLayout.begin(), desc.vertexLayout.end(),
                   layout.begin(), ToLayoutElement);

    Diligent::GraphicsPipelineStateCreateInfo ci;
    ci.PSODesc.Name = desc.debugName.empty() ? nullptr : desc.debugName.c_str();
    ci.PSODesc.PipelineType = Diligent::PIPELINE_TYPE_GRAPHICS;
    const auto resourceLayout = BuildPipelineResourceLayout(
        desc.bindingCompatibilityLayout, ci.PSODesc.ResourceLayout);
    ci.pVS = vs;
    ci.pPS = ps;
    ci.GraphicsPipeline.NumRenderTargets = desc.colorTargetCount;
    if (!depthOnly)
    {
        ci.GraphicsPipeline.RTVFormats[0] = colorFormat;
    }
    ci.GraphicsPipeline.DSVFormat = depthFormat;
    ci.GraphicsPipeline.PrimitiveTopology = ToTopology(desc.topology);
    ci.GraphicsPipeline.SmplDesc.Count = desc.sampleCount;
    ci.GraphicsPipeline.DepthStencilDesc.DepthEnable =
        desc.depthTest ? Diligent::True : Diligent::False;
    ci.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable =
        desc.depthWrite ? Diligent::True : Diligent::False;
    ci.GraphicsPipeline.DepthStencilDesc.DepthFunc =
        desc.depthCompare == Gfx::DepthCompare::LessEqual ? Diligent::COMPARISON_FUNC_LESS_EQUAL
                                                         : Diligent::COMPARISON_FUNC_LESS;
    ci.GraphicsPipeline.RasterizerDesc.FrontCounterClockwise =
        desc.frontCounterClockwise ? Diligent::True : Diligent::False;
    ci.GraphicsPipeline.RasterizerDesc.CullMode = ToCullMode(desc.cullMode);
    ci.GraphicsPipeline.RasterizerDesc.SlopeScaledDepthBias =
        desc.slopeScaledDepthBias;
    if (!layout.empty())
    {
        ci.GraphicsPipeline.InputLayout.LayoutElements = layout.data();
        ci.GraphicsPipeline.InputLayout.NumElements =
            static_cast<Diligent::Uint32>(layout.size());
    }
    if (desc.alphaBlend)
    {
        auto& rt0 = ci.GraphicsPipeline.BlendDesc.RenderTargets[0];
        rt0.BlendEnable = Diligent::True;
        rt0.SrcBlend = desc.blendMode == Gfx::BlendMode::Alpha ? Diligent::BLEND_FACTOR_SRC_ALPHA
                                                               : Diligent::BLEND_FACTOR_ONE;
        rt0.DestBlend = desc.blendMode == Gfx::BlendMode::Additive
                            ? Diligent::BLEND_FACTOR_ONE
                            : Diligent::BLEND_FACTOR_INV_SRC_ALPHA;
        rt0.BlendOp = Diligent::BLEND_OPERATION_ADD;
        rt0.SrcBlendAlpha = Diligent::BLEND_FACTOR_ONE;
        rt0.DestBlendAlpha = Diligent::BLEND_FACTOR_INV_SRC_ALPHA;
        rt0.BlendOpAlpha = Diligent::BLEND_OPERATION_ADD;
        rt0.RenderTargetWriteMask = Diligent::COLOR_MASK_ALL;
    }

    Diligent::RefCntAutoPtr<Diligent::IPipelineState> pipeline;
    m_Impl->services.Device()->CreateGraphicsPipelineState(ci, &pipeline);
    if (!pipeline)
    {
        SetDiagnostic(diagnostic, "Diligent graphics pipeline creation failed");
        return 0u;
    }

    const auto serial = m_Impl->nextSerial++;
    m_Impl->pipelines.push_back(
        {token, {}, serial, serial, 0u, 0u, 0u, desc.debugName,
         true, false, {pipeline, desc}});
    return serial;
}

std::uint64_t DiligentNativeResourceOwner::CreateComputePipelineForToken(
    DiligentNativePipelineToken token,
    DiligentNativeShaderToken computeShader,
    const Gfx::PipelineDesc& desc,
    std::string* diagnostic)
{
    if (token.kind != DiligentNativeResourceKind::Pipeline ||
        m_Impl->ContainsToken(m_Impl->pipelines, token) || !CanCreateNative())
    {
        SetDiagnostic(diagnostic, "Duplicate native pipeline token or no device");
        return 0u;
    }
    const auto* csSlot = m_Impl->Find(m_Impl->shaders, computeShader);
    if (!csSlot || csSlot->payload.desc.stage != Gfx::ShaderStage::Compute ||
        !Gfx::IsValidComputePipelineDesc(desc))
    {
        SetDiagnostic(diagnostic, "Native compute pipeline requires a native compute shader");
        return 0u;
    }

    Diligent::ComputePipelineStateCreateInfo ci;
    ci.PSODesc.Name = desc.debugName.empty() ? nullptr : desc.debugName.c_str();
    ci.PSODesc.PipelineType = Diligent::PIPELINE_TYPE_COMPUTE;
    const auto resourceLayout = BuildPipelineResourceLayout(
        desc.bindingCompatibilityLayout, ci.PSODesc.ResourceLayout);
    ci.pCS = csSlot->payload.shader.RawPtr();

    Diligent::RefCntAutoPtr<Diligent::IPipelineState> pipeline;
    m_Impl->services.Device()->CreateComputePipelineState(ci, &pipeline);
    if (!pipeline)
    {
        SetDiagnostic(diagnostic, "Diligent compute pipeline creation failed");
        return 0u;
    }

    const auto serial = m_Impl->nextSerial++;
    m_Impl->pipelines.push_back(
        {token, {}, serial, serial, 0u, 0u, 0u, desc.debugName,
         true, false, {pipeline, desc}});
    return serial;
}

std::uint64_t DiligentNativeResourceOwner::CreateBufferForHandle(
    Gfx::BufferHandle handle,
    const Gfx::BufferDesc& desc,
    Gfx::GraphicsDataView initialData,
    std::string* diagnostic)
{
    const auto token = AllocateToken(DiligentNativeResourceKind::Buffer);
    const auto serial = CreateBufferForToken(
        token,
        desc,
        initialData,
        diagnostic);
    if (serial != 0u)
    {
        if (auto* slot = m_Impl->Find(m_Impl->buffers, token))
        {
            slot->handle = handle;
        }
    }
    return serial;
}

std::uint64_t DiligentNativeResourceOwner::CreateTextureForHandle(
    Gfx::TextureHandle handle,
    const Gfx::TextureDesc& desc,
    Gfx::GraphicsDataView initialData,
    std::string* diagnostic)
{
    const auto token = AllocateToken(DiligentNativeResourceKind::Texture);
    const auto serial = CreateTextureForToken(
        token,
        desc,
        initialData,
        diagnostic);
    if (serial != 0u)
    {
        if (auto* slot = m_Impl->Find(m_Impl->textures, token))
        {
            slot->handle = handle;
        }
    }
    return serial;
}

std::uint64_t DiligentNativeResourceOwner::CreateSamplerForHandle(
    Gfx::SamplerHandle handle,
    const Gfx::SamplerDesc& desc,
    std::string* diagnostic)
{
    const auto token = AllocateToken(DiligentNativeResourceKind::Sampler);
    const auto serial = CreateSamplerForToken(token, desc, diagnostic);
    if (serial != 0u)
    {
        if (auto* slot = m_Impl->Find(m_Impl->samplers, token))
        {
            slot->handle = handle;
        }
    }
    return serial;
}

std::uint64_t DiligentNativeResourceOwner::CreateShaderForHandle(
    Gfx::ShaderHandle handle,
    const Gfx::ShaderDesc& desc,
    std::string* diagnostic)
{
    const auto token = AllocateToken(DiligentNativeResourceKind::Shader);
    const auto serial = CreateShaderForToken(token, desc, diagnostic);
    if (serial != 0u)
    {
        if (auto* slot = m_Impl->Find(m_Impl->shaders, token))
        {
            slot->handle = handle;
        }
    }
    return serial;
}

std::uint64_t DiligentNativeResourceOwner::CreatePipelineForHandle(
    Gfx::PipelineHandle handle,
    const Gfx::PipelineDesc& desc,
    std::string* diagnostic)
{
    const auto token = AllocateToken(DiligentNativeResourceKind::Pipeline);
    const auto serial = CreatePipelineForToken(token, desc, diagnostic);
    if (serial != 0u)
    {
        if (auto* slot = m_Impl->Find(m_Impl->pipelines, token))
        {
            slot->handle = handle;
        }
    }
    return serial;
}

Gfx::BufferHandle DiligentNativeResourceOwner::CreateStandaloneBuffer(
    const Gfx::BufferDesc& desc,
    Gfx::GraphicsDataView initialData,
    std::string* diagnostic)
{
    const auto handle =
        MakeHandle<Gfx::BufferHandle>(m_Impl->nextBufferIndex++, 1u);
    return CreateBufferForHandle(handle, desc, initialData, diagnostic) == 0u
               ? Gfx::BufferHandle{}
               : handle;
}

Gfx::TextureHandle DiligentNativeResourceOwner::CreateStandaloneTexture(
    const Gfx::TextureDesc& desc,
    Gfx::GraphicsDataView initialData,
    std::string* diagnostic)
{
    const auto handle =
        MakeHandle<Gfx::TextureHandle>(m_Impl->nextTextureIndex++, 1u);
    return CreateTextureForHandle(handle, desc, initialData, diagnostic) == 0u
               ? Gfx::TextureHandle{}
               : handle;
}

} // namespace SagaEngine::Render::Backend
