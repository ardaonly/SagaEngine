// SPDX-License-Identifier: MPL-2.0
/// @file RGTypes.h
/// @brief Core types for the render-graph system.

#pragma once

#include "SagaEngine/Graphics/Core/GraphicsTypes.h"
#include "SagaEngine/Graphics/Handles/GraphicsHandle.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace SagaEngine::Render::RG
{

/// Opaque handle to a virtual resource inside the render graph.
enum class RGResourceId : std::uint32_t { kInvalid = 0 };

/// How a pass accesses a resource.
enum class RGAccess : std::uint8_t
{
    Read       = 0,
    Write      = 1,
    ReadWrite  = 2,
};

/// Resource lifetime hint — transient resources can alias memory.
enum class RGLifetime : std::uint8_t
{
    Transient  = 0,   ///< Lives only within the frame.
    Persistent = 1,   ///< Survives across frames (e.g. history buffer).
};

/// Where a graph texture takes its size from.
enum class RGTextureSizing : std::uint8_t
{
    Fixed          = 0,   ///< width and height are set in the desc.
    MatchSwapchain = 1,   ///< Follows the swapchain; width and height stay 0.
};

/// Describes a virtual texture inside the graph. `usage` says how passes
/// write it (RenderTarget or DepthStencil). The frame executor adds Sampled to
/// a color texture that a pass reads, so it is not needed here.
struct RGTextureDesc
{
    std::string              debugName;
    std::uint32_t            width    = 0;
    std::uint32_t            height   = 0;
    Graphics::ResourceFormat     format   = Graphics::ResourceFormat::Rgba8Unorm;
    Graphics::TextureUsageFlags  usage    = Graphics::TextureUsageFlags::RenderTarget;
    RGLifetime               lifetime = RGLifetime::Transient;
    RGTextureSizing          sizing   = RGTextureSizing::Fixed;
};

/// Describes a virtual buffer inside the graph.
struct RGBufferDesc
{
    std::string              debugName;
    std::uint64_t            sizeBytes = 0;
    Graphics::BufferUsage        usage     = Graphics::BufferUsage::Vertex;
    RGLifetime               lifetime  = RGLifetime::Transient;
};

/// Describes one resource dependency for a pass.
struct RGResourceUsage
{
    RGResourceId resource = RGResourceId::kInvalid;
    RGAccess     access   = RGAccess::Read;
};

/// The real textures behind graph resources for one frame. The frame executor
/// fills it before the passes run; a resource without an entry resolves to an
/// invalid handle.
class RGResolvedResources
{
public:
    void Clear() noexcept
    {
        m_textures.clear();
    }

    void SetTexture(RGResourceId id, Graphics::TextureHandle texture)
    {
        const auto index = static_cast<std::size_t>(id);
        if (index >= m_textures.size())
        {
            m_textures.resize(index + 1u);
        }
        m_textures[index] = texture;
    }

    [[nodiscard]] Graphics::TextureHandle Texture(RGResourceId id) const noexcept
    {
        const auto index = static_cast<std::size_t>(id);
        return index < m_textures.size() ? m_textures[index]
                                         : Graphics::TextureHandle{};
    }

private:
    std::vector<Graphics::TextureHandle> m_textures;
};

} // namespace SagaEngine::Render::RG
