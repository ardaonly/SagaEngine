// SPDX-License-Identifier: MPL-2.0
/// @file ResourceDescs.h
/// @brief Scalar public descriptors for Saga graphics resources.

#pragma once

#include "SagaEngine/Graphics/Bindings/GraphicsBindingTypes.h"
#include "SagaEngine/Graphics/Core/GraphicsTypes.h"
#include "SagaEngine/Graphics/Handles/GraphicsHandle.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace SagaEngine::Graphics
{

struct TextureDesc
{
    std::string        debugName;
    std::uint32_t      width       = 1;
    std::uint32_t      height      = 1;
    std::uint32_t      depth       = 1;
    std::uint16_t      mipLevels   = 1;
    std::uint16_t      arrayLayers = 1;
    ResourceFormat     format      = ResourceFormat::Rgba8Unorm;
    TextureDimension   dimension   = TextureDimension::Texture2D;
    TextureUsageFlags  usage       = TextureUsageFlags::Sampled;
};

/// Number of levels in a full mip chain for a width x height texture.
[[nodiscard]] constexpr std::uint32_t FullMipChainLength(
    std::uint32_t width, std::uint32_t height) noexcept
{
    std::uint32_t size = width > height ? width : height;
    std::uint32_t levels = 1u;
    while (size > 1u)
    {
        size >>= 1u;
        ++levels;
    }
    return levels;
}

/// Most layers a 2D texture array may have.
inline constexpr std::uint32_t kMaxGraphicsTextureArrayLayers = 64u;

/// Most slices a 3D texture may have.
inline constexpr std::uint32_t kMaxGraphicsTexture3DDepth = 256u;

/// Checks that the usage flags fit the texture. A color target is a 2D image,
/// a 2D array or a square cube (six layers in the order +X, -X, +Y, -Y, +Z,
/// -Z), with up to a full mip chain; a render pass draws into one mip of one
/// layer. A depth target is a 2D image or a 2D array with one mip; a pass
/// draws into one of its layers. Only a Depth32Float depth target may also
/// be sampled. A color target needs a color format and a depth target a
/// depth format, and a texture is never both. A storage texture, which a
/// compute shader writes one mip at a time, is a 2D image in a storage format
/// with up to a full mip chain, or a 3D one of one mip with up to
/// kMaxGraphicsTexture3DDepth slices that a shader writes whole; it may also
/// be sampled but not drawn into. Textures that are only sampled are not
/// limited here.
[[nodiscard]] constexpr bool IsValidTextureUsage(const TextureDesc& desc) noexcept
{
    const bool color = HasFlag(desc.usage, TextureUsageFlags::RenderTarget);
    const bool depth = HasFlag(desc.usage, TextureUsageFlags::DepthStencil);
    if (HasFlag(desc.usage, TextureUsageFlags::Storage))
    {
        const bool image = desc.dimension == TextureDimension::Texture2D && desc.depth == 1u &&
                           desc.mipLevels >= 1u &&
                           desc.mipLevels <= FullMipChainLength(desc.width, desc.height);
        const bool volume = desc.dimension == TextureDimension::Texture3D && desc.depth >= 1u &&
                            desc.depth <= kMaxGraphicsTexture3DDepth && desc.mipLevels == 1u;
        return !color && !depth && (image || volume) && desc.arrayLayers == 1u &&
               IsStorageFormat(desc.format);
    }
    if (!color && !depth)
    {
        return true;
    }
    if ((color && depth) || desc.depth != 1u || desc.mipLevels == 0u)
    {
        return false;
    }
    const bool plain = desc.dimension == TextureDimension::Texture2D &&
                       desc.arrayLayers == 1u;
    const bool array = desc.dimension == TextureDimension::Texture2DArray &&
                       desc.arrayLayers >= 1u &&
                       desc.arrayLayers <= kMaxGraphicsTextureArrayLayers;
    if (depth)
    {
        // Only a 32-bit float depth target may also be sampled (a shadow
        // map, for example); a packed depth-stencil format may not.
        return (plain || array) && desc.mipLevels == 1u && IsDepthFormat(desc.format) &&
               (!HasFlag(desc.usage, TextureUsageFlags::Sampled) ||
                desc.format == ResourceFormat::Depth32Float);
    }
    const bool cube = desc.dimension == TextureDimension::Cube &&
                      desc.arrayLayers == 6u && desc.width == desc.height;
    return (plain || array || cube) && IsColorFormat(desc.format) &&
           desc.mipLevels <= FullMipChainLength(desc.width, desc.height);
}

/// Copies the shape of a texture into a resource query result. Other kinds of
/// resource leave those fields at zero.
constexpr void DescribeQueriedResource(GraphicsResourceQueryResult& result,
                                       const TextureDesc& desc) noexcept
{
    result.textureMipLevels = desc.mipLevels;
    result.textureArrayLayers = desc.arrayLayers;
    result.textureUsage = desc.usage;
}

template <typename DescT>
constexpr void DescribeQueriedResource(GraphicsResourceQueryResult&, const DescT&) noexcept
{
}

struct BufferDesc
{
    std::string   debugName;
    std::uint64_t sizeBytes = 0;
    BufferUsage   usage     = BufferUsage::Vertex;
    bool          dynamic   = false;
};

struct ShaderDesc
{
    std::string   debugName;
    std::string   source;
    std::string   entryPoint = "main";
    std::string   sourceIdentity;
    ShaderStage   stage        = ShaderStage::Vertex;
    std::uint32_t byteSize     = 0;
    std::uint32_t variantKey   = 0;
    bool          debugSymbols = false;
};

struct VertexAttributeDesc
{
    std::uint32_t semanticIndex = 0;
    std::uint32_t bufferSlot = 0;
    std::uint32_t offsetBytes = 0;
    VertexElementFormat format = VertexElementFormat::Float32x3;
};

/// A graphics pipeline names a vertex shader and usually a fragment shader;
/// a compute pipeline names only `computeShader` and its binding layout and
/// runs inside a compute pass. MakeComputePipelineDesc fills one in.
struct PipelineDesc
{
    std::string       debugName;
    ShaderHandle      vertexShader{};
    ShaderHandle      fragmentShader{};
    ShaderHandle      computeShader{};
    std::vector<VertexAttributeDesc> vertexLayout;
    PrimitiveTopology topology         = PrimitiveTopology::TriangleList;
    ResourceFormat    colorFormat      = ResourceFormat::Bgra8Unorm;
    ResourceFormat    depthFormat      = ResourceFormat::Depth24Stencil8;
    std::uint8_t      colorTargetCount = 1;
    std::uint8_t      sampleCount      = 1;
    std::uint64_t     bindingCompatibilityKey = 0;
    bool              depthTest        = true;
    bool              depthWrite       = true;
    DepthCompare      depthCompare     = DepthCompare::Less;
    CullMode          cullMode         = CullMode::Back;
    bool              frontCounterClockwise = true;
    bool              alphaBlend       = false;
    /// How alphaBlend mixes the colour into the target.
    BlendMode blendMode = BlendMode::Alpha;
    /// Depth bias that grows with the triangle's depth slope, applied by the
    /// rasterizer. Shadow casters use it; every other pipeline leaves it 0.
    float             slopeScaledDepthBias = 0.0f;
    BindingLayoutHandle bindingLayout{};
    GraphicsBindingLayoutDesc bindingCompatibilityLayout{};
};

[[nodiscard]] constexpr bool IsComputePipeline(const PipelineDesc& desc) noexcept
{
    return desc.computeShader.IsValid();
}

/// A compute pipeline running `computeShader` with `bindingLayout`, with the
/// raster fields set to what a compute pipeline must leave empty.
[[nodiscard]] inline PipelineDesc MakeComputePipelineDesc(std::string debugName,
                                                          ShaderHandle computeShader,
                                                          BindingLayoutHandle bindingLayout)
{
    PipelineDesc desc{};
    desc.debugName = std::move(debugName);
    desc.computeShader = computeShader;
    desc.bindingLayout = bindingLayout;
    desc.colorTargetCount = 0u;
    desc.colorFormat = ResourceFormat::Unknown;
    desc.depthFormat = ResourceFormat::Unknown;
    desc.depthTest = false;
    desc.depthWrite = false;
    desc.cullMode = CullMode::None;
    return desc;
}

/// Checks a compute pipeline: no other shader, no vertex input, no targets
/// and no depth or raster state.
[[nodiscard]] constexpr bool IsValidComputePipelineDesc(const PipelineDesc& desc) noexcept
{
    return desc.computeShader.IsValid() && !desc.vertexShader.IsValid() &&
           !desc.fragmentShader.IsValid() && desc.vertexLayout.empty() &&
           desc.colorTargetCount == 0u && desc.colorFormat == ResourceFormat::Unknown &&
           desc.depthFormat == ResourceFormat::Unknown && !desc.depthTest && !desc.depthWrite &&
           !desc.alphaBlend && desc.blendMode == BlendMode::Alpha &&
           desc.slopeScaledDepthBias == 0.0f;
}

/// Records whether a queried pipeline is a compute pipeline.
inline void DescribeQueriedResource(GraphicsResourceQueryResult& result,
                                    const PipelineDesc& desc) noexcept
{
    result.computePipeline = IsComputePipeline(desc);
}

/// Checks the depth state of a pipeline. A pipeline that draws without a depth
/// attachment names ResourceFormat::Unknown as its depth format and then may
/// neither test nor write depth. Any other depth format must be a known one,
/// and the depth test a known comparison.
[[nodiscard]] constexpr bool IsValidPipelineDepth(const PipelineDesc& desc) noexcept
{
    if (desc.depthCompare != DepthCompare::Less && desc.depthCompare != DepthCompare::LessEqual)
    {
        return false;
    }
    if (desc.depthFormat == ResourceFormat::Unknown)
    {
        return !desc.depthTest && !desc.depthWrite;
    }
    return IsKnownFormat(desc.depthFormat);
}

/// Checks the attachments a pipeline draws into. A depth-only pipeline names
/// no color target: its count is 0, its color format Unknown, and it must
/// have a depth format. Any other pipeline has 1 to 8 known color targets.
[[nodiscard]] constexpr bool IsValidPipelineTargets(const PipelineDesc& desc) noexcept
{
    if (desc.colorTargetCount == 0u)
    {
        return desc.colorFormat == ResourceFormat::Unknown &&
               desc.depthFormat != ResourceFormat::Unknown;
    }
    return desc.colorTargetCount <= 8u && IsKnownFormat(desc.colorFormat);
}

[[nodiscard]] constexpr bool IsValidCullMode(CullMode mode) noexcept
{
    return mode == CullMode::None || mode == CullMode::Back ||
           mode == CullMode::Front;
}

[[nodiscard]] constexpr bool IsValidSamplerCompare(SamplerCompare compare) noexcept
{
    return compare == SamplerCompare::None || compare == SamplerCompare::LessEqual ||
           compare == SamplerCompare::GreaterEqual;
}

struct SamplerDesc
{
    std::string debugName;
    FilterMode minFilter = FilterMode::Linear;
    FilterMode magFilter = FilterMode::Linear;
    AddressMode addressU = AddressMode::ClampToEdge;
    AddressMode addressV = AddressMode::ClampToEdge;
    AddressMode addressW = AddressMode::ClampToEdge;
    float mipLodBias     = 0.0f;
    /// 1 turns anisotropic filtering off; 2 to 16 sets its sample count.
    std::uint8_t maxAnisotropy = 1;
    /// A comparison sampler returns the share of taps that pass the test
    /// against a depth reference, filtered as minFilter and magFilter say.
    /// It cannot be anisotropic.
    SamplerCompare compare = SamplerCompare::None;
};

/// The comparison and anisotropy fields of a sampler that every backend
/// accepts: a known comparison, 1 to 16 taps, and no anisotropy on a
/// comparison sampler.
[[nodiscard]] constexpr bool IsValidSamplerFiltering(const SamplerDesc& desc) noexcept
{
    return IsValidSamplerCompare(desc.compare) && desc.maxAnisotropy >= 1u &&
           desc.maxAnisotropy <= 16u &&
           (desc.compare == SamplerCompare::None || desc.maxAnisotropy == 1u);
}

} // namespace SagaEngine::Graphics
