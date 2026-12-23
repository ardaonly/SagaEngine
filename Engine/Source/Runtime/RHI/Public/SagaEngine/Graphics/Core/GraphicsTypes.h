// SPDX-License-Identifier: MPL-2.0
/// @file GraphicsTypes.h
/// @brief Saga-owned graphics vocabulary shared by public graphics headers.

#pragma once

#include <cstdint>
#include <string>

namespace SagaEngine::Graphics
{

enum class BackendPreference : std::uint8_t
{
    Auto           = 0,
    NativePrimary  = 1,
    NativePortable = 2,
    NativeLegacy   = 3,
    Compatibility  = 4,
};

enum class ResourceFormat : std::uint8_t
{
    Unknown = 0,
    Rgba8Unorm,
    Rgba8UnormSrgb,
    Bgra8Unorm,
    Rgba16Float,
    Rgba32Float,
    Depth24Stencil8,
    Depth32Float,
    // Appended so the values above keep their numbers. Swapchains that
    // present in BGRA order with sRGB encoding report this format.
    Bgra8UnormSrgb,
    // Single-channel formats, appended for compute work such as ambient
    // occlusion: a normalized byte, an unsigned byte read as an integer, a
    // float and an unsigned 32-bit integer.
    R8Unorm,
    R8Uint,
    R32Float,
    R32Uint,
};

enum class TextureDimension : std::uint8_t
{
    Texture2D = 0,
    Texture3D,
    Cube,
    /// 2D layers of one size, sampled as Texture2DArray. Appended so the
    /// values above keep their numbers.
    Texture2DArray,
};

enum class ShaderStage : std::uint8_t
{
    Vertex = 0,
    Fragment,
    Compute,
};

enum class PrimitiveTopology : std::uint8_t
{
    TriangleList = 0,
    TriangleStrip,
    LineList,
};

enum class FilterMode : std::uint8_t
{
    Nearest = 0,
    Linear,
};

enum class AddressMode : std::uint8_t
{
    ClampToEdge = 0,
    Repeat,
    MirrorRepeat,
};

/// When a fragment passes the depth test against the depth already in the
/// target. LessEqual lets something drawn at the far plane pass a target
/// cleared to it, as the sky is.
enum class DepthCompare : std::uint8_t
{
    Less = 0,
    LessEqual,
};

/// How a comparison sampler tests each tap against the reference depth.
/// None makes an ordinary sampler.
enum class SamplerCompare : std::uint8_t
{
    None = 0,
    LessEqual,
    GreaterEqual,
};

/// Which triangle faces a pipeline discards. The front face is set apart by
/// PipelineDesc::frontCounterClockwise.
enum class CullMode : std::uint8_t
{
    None = 0,
    Back,
    Front,
};

/// How a blended pipeline mixes its colour into the target. Alpha takes the
/// colour by its alpha over what the alpha leaves; Premultiplied takes a
/// colour already multiplied by its alpha; Additive adds the colour, already
/// multiplied, to the target. Each lays its alpha over the target's alpha,
/// so the target keeps how much of it is covered.
enum class BlendMode : std::uint8_t
{
    Alpha = 0,
    Premultiplied,
    Additive,
};

enum class BufferUsage : std::uint8_t
{
    Vertex = 0,
    Index,
    Uniform,
    Storage,
};

enum class VertexElementFormat : std::uint8_t
{
    Float32x2 = 0,
    Float32x3,
    Float32x4,
    Uint8x4,
    Uint8x4Norm,
    /// One float. Appended so the formats above keep their numbers.
    Float32,
};

enum class TextureUsageFlags : std::uint16_t
{
    None         = 0,
    Sampled      = 1u << 0u,
    RenderTarget = 1u << 1u,
    DepthStencil = 1u << 2u,
    TransferSrc  = 1u << 3u,
    TransferDst  = 1u << 4u,
    /// A compute shader may write the texture, one mip at a time.
    Storage      = 1u << 5u,
};

enum class GraphicsResourceBacking : std::uint8_t
{
    Invalid = 0,
    RegisteredOnly,
    NativeGpuFuture,
    NativeGpu,
};

enum class GraphicsResourceLifecycle : std::uint8_t
{
    Invalid = 0,
    RegisteredOnly,
    Ready,
    PendingDestroy,
    Retired,
    Failed,
};

enum class GraphicsResourceKind : std::uint8_t
{
    Invalid = 0,
    Texture,
    Buffer,
    Shader,
    Pipeline,
    Sampler,
};

struct GraphicsResourceQueryResult
{
    bool valid = false;
    bool live = false;
    GraphicsResourceKind kind = GraphicsResourceKind::Invalid;
    GraphicsResourceLifecycle lifecycle =
        GraphicsResourceLifecycle::Invalid;
    GraphicsResourceBacking backing = GraphicsResourceBacking::Invalid;
    bool nativeBacked = false;
    std::uint64_t logicalBytes = 0;
    std::uint64_t approximateBytes = 0;
    bool resident = false;
    bool pendingDestroy = false;
    std::uint64_t creationSerial = 0;
    std::uint64_t lastUseSerial = 0;
    std::string debugName;
    /// Texture shape, for checking pass targets and mip generation; zero and
    /// empty for other kinds.
    std::uint16_t textureMipLevels = 0;
    std::uint16_t textureArrayLayers = 0;
    TextureUsageFlags textureUsage{};
    /// True for a pipeline that runs in compute passes.
    bool computePipeline = false;
};

[[nodiscard]] constexpr TextureUsageFlags operator|(
    TextureUsageFlags lhs,
    TextureUsageFlags rhs) noexcept
{
    return static_cast<TextureUsageFlags>(
        static_cast<std::uint16_t>(lhs) | static_cast<std::uint16_t>(rhs));
}

[[nodiscard]] constexpr bool HasFlag(
    TextureUsageFlags value,
    TextureUsageFlags flag) noexcept
{
    return (static_cast<std::uint16_t>(value) &
            static_cast<std::uint16_t>(flag)) != 0u;
}

[[nodiscard]] constexpr bool IsDepthFormat(ResourceFormat format) noexcept
{
    return format == ResourceFormat::Depth24Stencil8 ||
           format == ResourceFormat::Depth32Float;
}

[[nodiscard]] constexpr bool IsColorFormat(ResourceFormat format) noexcept
{
    return format != ResourceFormat::Unknown && !IsDepthFormat(format);
}

/// True for every format SagaGraphics names; false for Unknown and for values
/// outside the enum.
[[nodiscard]] constexpr bool IsKnownFormat(ResourceFormat format) noexcept
{
    switch (format)
    {
    case ResourceFormat::Rgba8Unorm:
    case ResourceFormat::Rgba8UnormSrgb:
    case ResourceFormat::Bgra8Unorm:
    case ResourceFormat::Bgra8UnormSrgb:
    case ResourceFormat::Rgba16Float:
    case ResourceFormat::Rgba32Float:
    case ResourceFormat::Depth24Stencil8:
    case ResourceFormat::Depth32Float:
    case ResourceFormat::R8Unorm:
    case ResourceFormat::R8Uint:
    case ResourceFormat::R32Float:
    case ResourceFormat::R32Uint:
        return true;
    case ResourceFormat::Unknown:
    default:
        return false;
    }
}

/// Bytes one texel takes; 0 for Unknown and for values outside the enum.
[[nodiscard]] constexpr std::uint64_t BytesPerPixel(ResourceFormat format) noexcept
{
    switch (format)
    {
    case ResourceFormat::Rgba8Unorm:
    case ResourceFormat::Rgba8UnormSrgb:
    case ResourceFormat::Bgra8Unorm:
    case ResourceFormat::Bgra8UnormSrgb:
    case ResourceFormat::Depth24Stencil8:
    case ResourceFormat::Depth32Float:
    case ResourceFormat::R32Float:
    case ResourceFormat::R32Uint:
        return 4u;
    case ResourceFormat::R8Unorm:
    case ResourceFormat::R8Uint:
        return 1u;
    case ResourceFormat::Rgba16Float:
        return 8u;
    case ResourceFormat::Rgba32Float:
        return 16u;
    case ResourceFormat::Unknown:
    default:
        return 0u;
    }
}

/// True for the formats a compute shader may write: the single-channel ones,
/// Rgba8Unorm and the float colour formats. sRGB, BGRA and depth formats
/// cannot be written that way.
[[nodiscard]] constexpr bool IsStorageFormat(ResourceFormat format) noexcept
{
    switch (format)
    {
    case ResourceFormat::Rgba8Unorm:
    case ResourceFormat::Rgba16Float:
    case ResourceFormat::Rgba32Float:
    case ResourceFormat::R8Unorm:
    case ResourceFormat::R8Uint:
    case ResourceFormat::R32Float:
    case ResourceFormat::R32Uint:
        return true;
    default:
        return false;
    }
}

/// True for the formats with one channel.
[[nodiscard]] constexpr bool IsSingleChannelFormat(ResourceFormat format) noexcept
{
    return format == ResourceFormat::R8Unorm || format == ResourceFormat::R8Uint ||
           format == ResourceFormat::R32Float || format == ResourceFormat::R32Uint;
}

/// True for the formats a shader reads as unsigned integers with Load; they
/// cannot be filtered.
[[nodiscard]] constexpr bool IsIntegerFormat(ResourceFormat format) noexcept
{
    return format == ResourceFormat::R8Uint || format == ResourceFormat::R32Uint;
}

/// True when the texture can be a render pass target.
[[nodiscard]] constexpr bool IsAttachmentUsage(TextureUsageFlags usage) noexcept
{
    return HasFlag(usage, TextureUsageFlags::RenderTarget) ||
           HasFlag(usage, TextureUsageFlags::DepthStencil);
}

} // namespace SagaEngine::Graphics
