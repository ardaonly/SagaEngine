// SPDX-License-Identifier: MPL-2.0
/// @file GraphicsHandle.h
/// @brief Opaque public handles for Saga graphics resources.

#pragma once

#include <cstdint>

namespace SagaEngine::Graphics
{

struct GraphicsHandle
{
    std::uint32_t index      = 0;
    std::uint32_t generation = 0;

    [[nodiscard]] constexpr bool IsValid() const noexcept
    {
        return index != 0u;
    }
};

struct TextureHandle final : GraphicsHandle {};
struct BufferHandle final : GraphicsHandle {};
struct ShaderHandle final : GraphicsHandle {};
struct PipelineHandle final : GraphicsHandle {};
struct SamplerHandle final : GraphicsHandle {};
struct BindingLayoutHandle final : GraphicsHandle {};
struct BindingSetHandle final : GraphicsHandle {};

/// Slot index reserved for the swapchain image. Registries never hand it out.
inline constexpr std::uint32_t kSwapchainTextureIndex = 0xFFFFFFFFu;

/// Stable handle that names the current swapchain image. Backends resolve it
/// to the image that is current when a command list is submitted, so the same
/// value stays correct across frames and resizes.
[[nodiscard]] constexpr TextureHandle SwapchainTextureHandle() noexcept
{
    TextureHandle handle{};
    handle.index = kSwapchainTextureIndex;
    handle.generation = 1u;
    return handle;
}

[[nodiscard]] constexpr bool IsSwapchainTexture(TextureHandle handle) noexcept
{
    return handle.index == kSwapchainTextureIndex;
}

} // namespace SagaEngine::Graphics
