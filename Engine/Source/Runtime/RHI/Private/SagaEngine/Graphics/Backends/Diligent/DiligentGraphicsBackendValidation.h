// SPDX-License-Identifier: MPL-2.0
/// @file DiligentGraphicsBackendValidation.h
/// @brief Private validation and byte-estimation helpers for DiligentGraphicsBackend.

#pragma once

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentNativeResourceOwner.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace SagaEngine::Graphics::Backends::Diligent
{

/// Native textures are either sampled images with data (RGBA8, or one mip of
/// a single-channel format), render pass targets (color, optionally sampled,
/// or depth) or storage textures that a compute shader writes; the last two
/// start without data.
/// IsValidTextureUsage sets the shapes a target or storage texture may have.
[[nodiscard]] constexpr bool IsValidTextureDesc(
    const TextureDesc& desc) noexcept
{
    if (desc.width == 0u || desc.height == 0u)
    {
        return false;
    }
    if (HasFlag(desc.usage, TextureUsageFlags::Storage))
    {
        constexpr auto kAllowed = TextureUsageFlags::Storage | TextureUsageFlags::Sampled;
        return IsValidTextureUsage(desc) &&
               (static_cast<std::uint16_t>(desc.usage) &
                ~static_cast<std::uint16_t>(kAllowed)) == 0u;
    }
    if (IsAttachmentUsage(desc.usage))
    {
        constexpr auto kAllowed = TextureUsageFlags::RenderTarget |
                                  TextureUsageFlags::DepthStencil |
                                  TextureUsageFlags::Sampled;
        return IsValidTextureUsage(desc) &&
               (static_cast<std::uint16_t>(desc.usage) &
                ~static_cast<std::uint16_t>(kAllowed)) == 0u;
    }
    // An RGBA8 sampled texture may ask for a mip chain; the levels below 0
    // are built from the uploaded pixels. A single-channel one holds only
    // the level it is given.
    const bool rgba8 = desc.format == ResourceFormat::Rgba8Unorm ||
                       desc.format == ResourceFormat::Rgba8UnormSrgb;
    return desc.depth == 1u && desc.mipLevels >= 1u &&
           desc.mipLevels <= FullMipChainLength(desc.width, desc.height) &&
           desc.arrayLayers == 1u &&
           desc.dimension == TextureDimension::Texture2D &&
           (rgba8 || (IsSingleChannelFormat(desc.format) && desc.mipLevels == 1u)) &&
           desc.usage == TextureUsageFlags::Sampled;
}

[[nodiscard]] inline bool IsValidBufferDesc(const BufferDesc& desc) noexcept
{
    return ::SagaEngine::Render::Backend::DiligentNativeResourceOwner::IsBufferSizeSupported(
               desc.sizeBytes) &&
           ::SagaEngine::Render::Backend::DiligentNativeResourceOwner::IsBufferUsageSupported(
               desc.usage);
}

[[nodiscard]] constexpr bool IsValidShaderStage(ShaderStage stage) noexcept
{
    return stage == ShaderStage::Vertex || stage == ShaderStage::Fragment ||
           stage == ShaderStage::Compute;
}

[[nodiscard]] constexpr bool IsValidShaderDesc(const ShaderDesc& desc) noexcept
{
    return (desc.byteSize != 0u || !desc.source.empty()) &&
           IsValidShaderStage(desc.stage) &&
           (desc.source.empty() || !desc.entryPoint.empty());
}

[[nodiscard]] constexpr bool IsValidTopology(
    PrimitiveTopology topology) noexcept
{
    return topology == PrimitiveTopology::TriangleList ||
           topology == PrimitiveTopology::TriangleStrip ||
           topology == PrimitiveTopology::LineList;
}

[[nodiscard]] constexpr bool IsValidPipelineDesc(
    const PipelineDesc& desc) noexcept
{
    if (IsComputePipeline(desc))
    {
        return IsValidComputePipelineDesc(desc);
    }
    // A depth-only pipeline may run its vertex shader alone; any pipeline
    // that writes color needs both stages.
    const bool depthOnly = desc.colorTargetCount == 0u;
    if (!desc.fragmentShader.IsValid() && desc.vertexShader.IsValid() &&
        !depthOnly)
    {
        return false;
    }

    if (desc.fragmentShader.IsValid() && !desc.vertexShader.IsValid())
    {
        return false;
    }

    return IsValidPipelineTargets(desc) && IsValidTopology(desc.topology) &&
           IsValidCullMode(desc.cullMode) && desc.slopeScaledDepthBias >= 0.0f &&
           IsValidPipelineDepth(desc);
}

[[nodiscard]] constexpr bool IsValidFilterMode(FilterMode mode) noexcept
{
    return mode == FilterMode::Nearest || mode == FilterMode::Linear;
}

[[nodiscard]] constexpr bool IsValidAddressMode(AddressMode mode) noexcept
{
    return mode == AddressMode::ClampToEdge || mode == AddressMode::Repeat ||
           mode == AddressMode::MirrorRepeat;
}

[[nodiscard]] constexpr bool IsValidSamplerDesc(
    const SamplerDesc& desc) noexcept
{
    return IsValidFilterMode(desc.minFilter) &&
           IsValidFilterMode(desc.magFilter) &&
           IsValidAddressMode(desc.addressU) &&
           IsValidAddressMode(desc.addressV) &&
           IsValidAddressMode(desc.addressW) &&
           IsValidSamplerFiltering(desc);
}

[[nodiscard]] constexpr std::uint64_t EstimateTextureBytes(
    const TextureDesc& desc) noexcept
{
    std::uint64_t totalPixels = 0;
    std::uint64_t width = desc.width;
    std::uint64_t height = desc.height;
    std::uint64_t depth = desc.depth;

    for (std::uint16_t mip = 0; mip < desc.mipLevels; ++mip)
    {
        totalPixels += width * height * depth * desc.arrayLayers;
        width = width > 1u ? width / 2u : 1u;
        height = height > 1u ? height / 2u : 1u;
        depth = depth > 1u ? depth / 2u : 1u;
    }

    return totalPixels * BytesPerPixel(desc.format);
}

[[nodiscard]] constexpr bool IsValidTextureInitialData(
    const TextureDesc& desc,
    GraphicsDataView initialData) noexcept
{
    if (initialData.sizeBytes == 0u)
    {
        return true;
    }

    if (!initialData.data || IsAttachmentUsage(desc.usage) ||
        HasFlag(desc.usage, TextureUsageFlags::Storage))
    {
        return false;
    }

    const auto bytesPerPixel = BytesPerPixel(desc.format);
    if (bytesPerPixel == 0u)
    {
        return false;
    }

    if (desc.width >
        std::numeric_limits<std::uint64_t>::max() / bytesPerPixel)
    {
        return false;
    }
    const auto rowBytes =
        static_cast<std::uint64_t>(desc.width) * bytesPerPixel;
    if (initialData.rowPitchBytes != 0u &&
        initialData.rowPitchBytes < rowBytes)
    {
        return false;
    }

    const auto effectiveRowPitch =
        initialData.rowPitchBytes == 0u
            ? rowBytes
            : static_cast<std::uint64_t>(initialData.rowPitchBytes);
    if (desc.height != 0u &&
        effectiveRowPitch >
            std::numeric_limits<std::uint64_t>::max() /
                static_cast<std::uint64_t>(desc.height))
    {
        return false;
    }
    const auto sliceBytes =
        effectiveRowPitch * static_cast<std::uint64_t>(desc.height);
    if (initialData.slicePitchBytes != 0u &&
        initialData.slicePitchBytes < sliceBytes)
    {
        return false;
    }

    const auto effectiveSlicePitch =
        initialData.slicePitchBytes == 0u
            ? sliceBytes
            : static_cast<std::uint64_t>(initialData.slicePitchBytes);
    if (desc.depth != 0u &&
        effectiveSlicePitch >
            std::numeric_limits<std::uint64_t>::max() /
                static_cast<std::uint64_t>(desc.depth))
    {
        return false;
    }
    const auto requiredBytes =
        effectiveSlicePitch * static_cast<std::uint64_t>(desc.depth);

    return initialData.sizeBytes >= requiredBytes;
}

[[nodiscard]] constexpr std::uint64_t EstimateBufferBytes(
    const BufferDesc& desc) noexcept
{
    return desc.sizeBytes;
}

[[nodiscard]] constexpr bool IsValidBufferInitialData(
    const BufferDesc& desc,
    GraphicsDataView initialData) noexcept
{
    if (initialData.sizeBytes == 0u)
    {
        return true;
    }

    return initialData.data && initialData.sizeBytes <= desc.sizeBytes;
}

[[nodiscard]] inline std::vector<std::uint8_t> CopyShadowPayload(
    GraphicsDataView initialData)
{
    std::vector<std::uint8_t> payload;
    if (!initialData.data || initialData.sizeBytes == 0u)
    {
        return payload;
    }

    const auto* bytes = static_cast<const std::uint8_t*>(initialData.data);
    payload.assign(
        bytes,
        bytes + static_cast<std::size_t>(initialData.sizeBytes));
    return payload;
}

template <typename HandleT>
[[nodiscard]] constexpr HandleT ToTypedHandle(GraphicsHandle handle) noexcept
{
    HandleT typed{};
    typed.index = handle.index;
    typed.generation = handle.generation;
    return typed;
}

[[nodiscard]] constexpr std::uint64_t EstimateShaderBytes(
    const ShaderDesc& desc) noexcept
{
    return desc.source.empty()
               ? desc.byteSize
               : static_cast<std::uint64_t>(desc.source.size());
}

[[nodiscard]] constexpr std::uint64_t EstimatePipelineBytes(
    const PipelineDesc&) noexcept
{
    return 0u;
}

[[nodiscard]] constexpr std::uint64_t EstimateSamplerBytes(
    const SamplerDesc&) noexcept
{
    return 0u;
}

} // namespace SagaEngine::Graphics::Backends::Diligent
