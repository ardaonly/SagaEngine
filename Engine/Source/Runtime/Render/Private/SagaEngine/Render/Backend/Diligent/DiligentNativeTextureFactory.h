// SPDX-License-Identifier: MPL-2.0
/// @file DiligentNativeTextureFactory.h
/// @brief Builds native Diligent textures from Saga texture descriptors.

#pragma once

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"

#include "RefCntAutoPtr.hpp"
#include "GraphicsTypes.h"

#include <cstdint>
#include <string>
#include <vector>

namespace Diligent
{
struct IRenderDevice;
struct ITexture;
struct ITextureView;
} // namespace Diligent

namespace SagaEngine::Render::Backend
{

struct DiligentNativeTexture
{
    Diligent::RefCntAutoPtr<Diligent::ITexture> texture;
    /// Shader view, empty for a texture that is never sampled. A cube is
    /// sampled as a TextureCube with all its mips.
    Diligent::RefCntAutoPtr<Diligent::ITextureView> srv;
    /// Render target views of a color target, one per mip of each layer,
    /// layer by layer. Empty for any other texture.
    std::vector<Diligent::RefCntAutoPtr<Diligent::ITextureView>> targets;
    /// Unordered access views of a storage texture, one per mip. Empty for
    /// any other texture.
    std::vector<Diligent::RefCntAutoPtr<Diligent::ITextureView>> storage;
    std::uint64_t bytes = 0;

    /// The render target view of one mip of one layer, or null when the
    /// texture has no such target.
    [[nodiscard]] Diligent::ITextureView* TargetView(
        std::uint32_t mip, std::uint32_t layer) const noexcept;
    /// The storage view of one mip, or null when there is none.
    [[nodiscard]] Diligent::ITextureView* StorageView(std::uint32_t mip) const noexcept;
};

[[nodiscard]] Diligent::TEXTURE_FORMAT ToNativeTextureFormat(
    Graphics::ResourceFormat format) noexcept;

/// The inverse of ToNativeTextureFormat; Unknown for a format SagaGraphics
/// has no name for.
[[nodiscard]] Graphics::ResourceFormat FromNativeTextureFormat(
    Diligent::TEXTURE_FORMAT format) noexcept;

/// Creates a sampled image from data (with its mip chain), or an empty render
/// pass target or storage texture. On failure the texture is empty and `diagnostic` says why.
[[nodiscard]] DiligentNativeTexture CreateNativeTexture(
    Diligent::IRenderDevice& device,
    const Graphics::TextureDesc& desc,
    Graphics::GraphicsDataView initialData,
    std::string* diagnostic);

} // namespace SagaEngine::Render::Backend
