// SPDX-License-Identifier: MPL-2.0
/// @file DiligentNativeTextureFactory.h
/// @brief Builds native Diligent textures from Saga texture descriptors.

#pragma once

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"

#include "RefCntAutoPtr.hpp"
#include "GraphicsTypes.h"

#include <cstdint>
#include <string>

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
    /// Shader view, empty for a texture that is never sampled.
    Diligent::RefCntAutoPtr<Diligent::ITextureView> srv;
    std::uint64_t bytes = 0;
};

[[nodiscard]] Diligent::TEXTURE_FORMAT ToNativeTextureFormat(
    Graphics::ResourceFormat format) noexcept;

/// The inverse of ToNativeTextureFormat; Unknown for a format SagaGraphics
/// has no name for.
[[nodiscard]] Graphics::ResourceFormat FromNativeTextureFormat(
    Diligent::TEXTURE_FORMAT format) noexcept;

/// Creates a sampled image from data (with its mip chain), or an empty render
/// pass target. On failure the texture is empty and `diagnostic` says why.
[[nodiscard]] DiligentNativeTexture CreateNativeTexture(
    Diligent::IRenderDevice& device,
    const Graphics::TextureDesc& desc,
    Graphics::GraphicsDataView initialData,
    std::string* diagnostic);

} // namespace SagaEngine::Render::Backend
