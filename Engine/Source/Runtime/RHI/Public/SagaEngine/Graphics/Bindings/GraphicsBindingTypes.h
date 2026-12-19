// SPDX-License-Identifier: MPL-2.0
/// @file GraphicsBindingTypes.h
/// @brief Public vendor-neutral binding vocabulary.

#pragma once

#include "SagaEngine/Graphics/Core/GraphicsTypes.h"
#include "SagaEngine/Graphics/Handles/GraphicsHandle.h"

#include <cstdint>
#include <string>
#include <vector>

namespace SagaEngine::Graphics
{

inline constexpr std::uint32_t kInvalidGraphicsBindingSlot = 0xFFFFFFFFu;
inline constexpr std::uint32_t kMaxGraphicsBindingArrayCount = 1024u;

/// Inline constants are written into the command list with SetConstants and
/// read by the shader as the constant buffer named by
/// GraphicsInlineConstantsName(slot). Their size is a multiple of 16 bytes.
/// 8 KB holds a palette of 128 bone matrices and stays well inside the
/// 16 KB uniform range every Vulkan device offers.
inline constexpr std::uint32_t kMaxGraphicsInlineConstantBytes = 8192u;
inline constexpr std::uint32_t kGraphicsInlineConstantAlignment = 16u;

using GraphicsShaderStageFlags = std::uint32_t;
using GraphicsBindingStableId = std::uint64_t;

inline constexpr GraphicsShaderStageFlags kGraphicsShaderStageVertex =
    1u << 0u;
inline constexpr GraphicsShaderStageFlags kGraphicsShaderStageFragment =
    1u << 1u;
inline constexpr GraphicsShaderStageFlags kGraphicsShaderStageCompute =
    1u << 2u;

enum class GraphicsBindingType : std::uint8_t
{
    Texture = 0,
    SampledTexture = Texture,
    Buffer,
    ConstantBuffer = Buffer,
    Sampler,
    StorageBuffer,
    InlineConstants,
    /// One mip of a texture with Storage usage, written by a compute shader.
    /// Appended so the types above keep their numbers.
    StorageTexture,
};

enum class GraphicsBindingFrequency : std::uint8_t
{
    Static = 0,
    Material,
    Frame,
    Draw,
    Pass,
};

enum class GraphicsBindingFallbackPolicy : std::uint8_t
{
    None = 0,
    OptionalSampledTexture,
    OptionalSampler,
    OptionalConstantBuffer,
    OptionalShadowTexture,
};

struct GraphicsBindingLayoutSlot
{
    std::uint32_t slot = 0;
    GraphicsBindingStableId stableId = 0;
    GraphicsBindingType type = GraphicsBindingType::Texture;
    GraphicsShaderStageFlags stages = kGraphicsShaderStageFragment;
    std::uint32_t arrayCount = 1;
    GraphicsBindingFrequency frequency = GraphicsBindingFrequency::Material;
    bool required = true;
    std::uint32_t pairedSamplerSlot = kInvalidGraphicsBindingSlot;
    GraphicsBindingFallbackPolicy fallbackPolicy =
        GraphicsBindingFallbackPolicy::None;
    /// Size of an InlineConstants slot; zero for every other type.
    std::uint32_t constantBytes = 0;
};

/// Shader constant buffer name that an InlineConstants slot binds to, for
/// example `cbuffer SagaConstants0` for slot 0.
[[nodiscard]] inline std::string GraphicsInlineConstantsName(std::uint32_t slot)
{
    return "SagaConstants" + std::to_string(slot);
}

/// Shader names the graphics adapter binds the other slot types by. A shader
/// reads texture slot N as SagaTextureN, the sampler paired with it as
/// SagaTextureN_sampler, a sampler that no texture names as SagaSamplerN and
/// a constant buffer as SagaBufferN. The name depends only on the slot.
[[nodiscard]] inline std::string GraphicsTextureName(std::uint32_t slot)
{
    return "SagaTexture" + std::to_string(slot);
}

[[nodiscard]] inline std::string GraphicsPairedSamplerName(std::uint32_t textureSlot)
{
    return GraphicsTextureName(textureSlot) + "_sampler";
}

[[nodiscard]] inline std::string GraphicsSamplerName(std::uint32_t slot)
{
    return "SagaSampler" + std::to_string(slot);
}

[[nodiscard]] inline std::string GraphicsBufferName(std::uint32_t slot)
{
    return "SagaBuffer" + std::to_string(slot);
}

/// A storage texture slot N is the shader's RWTexture2D SagaStorageN.
[[nodiscard]] inline std::string GraphicsStorageTextureName(std::uint32_t slot)
{
    return "SagaStorage" + std::to_string(slot);
}

[[nodiscard]] constexpr bool IsValidGraphicsInlineConstantSize(
    std::uint64_t byteSize) noexcept
{
    return byteSize != 0u && byteSize <= kMaxGraphicsInlineConstantBytes &&
           byteSize % kGraphicsInlineConstantAlignment == 0u;
}

struct GraphicsBindingLayoutDesc
{
    std::string debugName;
    std::vector<GraphicsBindingLayoutSlot> slots{};
};

struct GraphicsBindingResourceRef
{
    std::uint32_t slot = 0;
    GraphicsBindingStableId stableId = 0;
    GraphicsResourceKind kind = GraphicsResourceKind::Invalid;
    GraphicsHandle handle{};
    std::uint32_t arrayElement = 0;
    std::uint64_t bufferOffsetBytes = 0;
    std::uint64_t bufferRangeBytes = 0;
    /// The mip a StorageTexture slot writes; 0 for every other slot type.
    std::uint16_t mipLevel = 0;
};

struct GraphicsBindingSetDesc
{
    std::string debugName;
    BindingLayoutHandle layout{};
    std::vector<GraphicsBindingResourceRef> resources{};
};

struct GraphicsBindingLayoutQueryResult
{
    bool valid = false;
    bool live = false;
    std::uint64_t compatibilityKey = 0;
    std::uint32_t bindingCount = 0;
    std::string debugName;
    GraphicsBindingLayoutDesc canonicalLayout{};
};

struct GraphicsBindingSetQueryResult
{
    bool valid = false;
    bool live = false;
    BindingLayoutHandle layout{};
    std::uint64_t compatibilityKey = 0;
    std::uint32_t bindingCount = 0;
    std::uint32_t fallbackRequiredCount = 0;
    std::string debugName;
};

} // namespace SagaEngine::Graphics
