// SPDX-License-Identifier: MPL-2.0
/// @file DiligentNativeTextureFactory.cpp
/// @brief Builds native Diligent textures from Saga texture descriptors.

#include "SagaEngine/Render/Backend/Diligent/DiligentNativeTextureFactory.h"

#include "SagaEngine/Render/Backend/Diligent/DiligentNativeResourceOwner.h"

#include "RenderDevice.h"
#include "Texture.h"
#include "TextureView.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace SagaEngine::Render::Backend
{

namespace Gfx = ::SagaEngine::Graphics;

namespace
{

void SetDiagnostic(std::string* out, const char* message)
{
    if (out)
    {
        *out = message;
    }
}

constexpr std::uint64_t kMaxM4NativeTextureBytes =
    256ull * 1024ull * 1024ull;

struct Rgba8MipLevel
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;
};

[[nodiscard]] float SrgbToLinear(std::uint8_t value) noexcept
{
    const float c = static_cast<float>(value) / 255.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

[[nodiscard]] std::uint8_t LinearToSrgb(float value) noexcept
{
    const float c = std::clamp(value, 0.0f, 1.0f);
    const float s = c <= 0.0031308f ? c * 12.92f
                                    : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return static_cast<std::uint8_t>(std::lround(s * 255.0f));
}

/// Box-filters level 0 down to `levelCount` levels. sRGB data is averaged in
/// linear space so mips do not darken; alpha is always linear.
[[nodiscard]] std::vector<Rgba8MipLevel> BuildRgba8MipChain(
    std::vector<std::uint8_t> level0,
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t levelCount,
    bool srgb)
{
    std::vector<Rgba8MipLevel> levels;
    levels.reserve(levelCount);
    levels.push_back({width, height, std::move(level0)});

    std::array<float, 256> toLinear{};
    for (std::size_t i = 0; i < toLinear.size(); ++i)
    {
        toLinear[i] = srgb ? SrgbToLinear(static_cast<std::uint8_t>(i))
                           : static_cast<float>(i) / 255.0f;
    }

    while (levels.size() < levelCount)
    {
        const auto& src = levels.back();
        Rgba8MipLevel dst{};
        dst.width = std::max(src.width / 2u, 1u);
        dst.height = std::max(src.height / 2u, 1u);
        dst.pixels.resize(static_cast<std::size_t>(dst.width) * dst.height * 4u);

        for (std::uint32_t y = 0; y < dst.height; ++y)
        {
            for (std::uint32_t x = 0; x < dst.width; ++x)
            {
                float sum[4]{};
                int samples = 0;
                for (std::uint32_t dy = 0; dy < 2u; ++dy)
                {
                    for (std::uint32_t dx = 0; dx < 2u; ++dx)
                    {
                        const std::uint32_t sx = std::min(x * 2u + dx, src.width - 1u);
                        const std::uint32_t sy = std::min(y * 2u + dy, src.height - 1u);
                        const auto* p = &src.pixels[(static_cast<std::size_t>(sy) * src.width + sx) * 4u];
                        sum[0] += toLinear[p[0]];
                        sum[1] += toLinear[p[1]];
                        sum[2] += toLinear[p[2]];
                        sum[3] += static_cast<float>(p[3]) / 255.0f;
                        ++samples;
                    }
                }
                auto* out = &dst.pixels[(static_cast<std::size_t>(y) * dst.width + x) * 4u];
                for (int c = 0; c < 3; ++c)
                {
                    const float avg = sum[c] / static_cast<float>(samples);
                    out[c] = srgb ? LinearToSrgb(avg)
                                  : static_cast<std::uint8_t>(std::lround(std::clamp(avg, 0.0f, 1.0f) * 255.0f));
                }
                out[3] = static_cast<std::uint8_t>(
                    std::lround(std::clamp(sum[3] / static_cast<float>(samples), 0.0f, 1.0f) * 255.0f));
            }
        }
        levels.push_back(std::move(dst));
    }
    return levels;
}

[[nodiscard]] std::vector<std::uint8_t> CopyTexturePayload(
    const Gfx::TextureDesc& desc,
    Gfx::GraphicsDataView initialData)
{
    const auto bpp = BytesPerPixel(desc.format);
    const auto rowBytes = static_cast<std::uint64_t>(desc.width) * bpp;
    std::vector<std::uint8_t> payload(
        static_cast<std::size_t>(rowBytes * desc.height),
        0u);

    if (!initialData.data || initialData.sizeBytes == 0u)
    {
        return payload;
    }

    const auto srcRowPitch = initialData.rowPitchBytes == 0u
                                 ? rowBytes
                                 : initialData.rowPitchBytes;
    const auto* src = static_cast<const std::uint8_t*>(initialData.data);
    for (std::uint32_t y = 0; y < desc.height; ++y)
    {
        std::memcpy(
            payload.data() + static_cast<std::size_t>(y * rowBytes),
            src + static_cast<std::size_t>(y * srcRowPitch),
            static_cast<std::size_t>(rowBytes));
    }
    return payload;
}

[[nodiscard]] constexpr bool IsRgba8(Gfx::ResourceFormat format) noexcept
{
    return format == Gfx::ResourceFormat::Rgba8Unorm ||
           format == Gfx::ResourceFormat::Rgba8UnormSrgb;
}

[[nodiscard]] bool IsSupportedNativeTextureDesc(
    const Gfx::TextureDesc& desc) noexcept
{
    if (desc.dimension != Gfx::TextureDimension::Texture2D ||
        desc.width == 0u || desc.height == 0u || desc.depth != 1u ||
        desc.mipLevels == 0u ||
        desc.mipLevels > FullMipChainLength(desc.width, desc.height) ||
        desc.arrayLayers != 1u ||
        desc.usage != Gfx::TextureUsageFlags::Sampled)
    {
        return false;
    }

    // RGBA8 gets its mips built here. A single-channel texture holds only
    // the level it is given.
    if (!IsRgba8(desc.format) && !(Gfx::IsSingleChannelFormat(desc.format) && desc.mipLevels == 1u))
    {
        return false;
    }

    const auto bpp = BytesPerPixel(desc.format);
    if (bpp == 0u ||
        desc.width > std::numeric_limits<std::uint64_t>::max() / bpp)
    {
        return false;
    }

    const auto rowBytes = static_cast<std::uint64_t>(desc.width) * bpp;
    if (desc.height >
        std::numeric_limits<std::uint64_t>::max() / rowBytes)
    {
        return false;
    }

    return rowBytes * static_cast<std::uint64_t>(desc.height) <=
           kMaxM4NativeTextureBytes;
}

[[nodiscard]] bool IsSupportedNativeTextureData(
    const Gfx::TextureDesc& desc,
    Gfx::GraphicsDataView initialData) noexcept
{
    if (!initialData.data || initialData.sizeBytes == 0u)
    {
        return false;
    }

    const auto bpp = BytesPerPixel(desc.format);
    const auto rowBytes = static_cast<std::uint64_t>(desc.width) * bpp;
    if (initialData.rowPitchBytes != 0u &&
        static_cast<std::uint64_t>(initialData.rowPitchBytes) < rowBytes)
    {
        return false;
    }

    const auto srcRowPitch =
        initialData.rowPitchBytes == 0u
            ? rowBytes
            : static_cast<std::uint64_t>(initialData.rowPitchBytes);
    if (desc.height >
        std::numeric_limits<std::uint64_t>::max() / srcRowPitch)
    {
        return false;
    }

    const auto requiredBytes =
        srcRowPitch * static_cast<std::uint64_t>(desc.height);
    return initialData.sizeBytes >= requiredBytes;
}

[[nodiscard]] std::uint64_t AttachmentBytes(const Gfx::TextureDesc& desc) noexcept
{
    std::uint64_t bytes = 0;
    for (std::uint32_t mip = 0; mip < desc.mipLevels; ++mip)
    {
        const std::uint64_t width = std::max(desc.width >> mip, 1u);
        const std::uint64_t height = std::max(desc.height >> mip, 1u);
        bytes += width * height * desc.arrayLayers * desc.depth * BytesPerPixel(desc.format);
    }
    return bytes;
}

[[nodiscard]] bool IsSupportedAttachmentDesc(const Gfx::TextureDesc& desc) noexcept
{
    if (!Gfx::IsAttachmentUsage(desc.usage) || !Gfx::IsValidTextureUsage(desc) ||
        desc.width == 0u || desc.height == 0u)
    {
        return false;
    }
    const auto bytes = AttachmentBytes(desc);
    return bytes != 0u && bytes <= kMaxM4NativeTextureBytes;
}

/// One target view per mip of each layer, so a pass can draw into a single
/// cube face, array layer or mip. Depth targets get depth views.
[[nodiscard]] bool CreateTargetViews(
    DiligentNativeTexture& result,
    const Gfx::TextureDesc& desc,
    bool depth)
{
    const bool layered = desc.dimension == Gfx::TextureDimension::Cube ||
                         desc.dimension == Gfx::TextureDimension::Texture2DArray;
    for (std::uint32_t layer = 0; layer < desc.arrayLayers; ++layer)
    {
        for (std::uint32_t mip = 0; mip < desc.mipLevels; ++mip)
        {
            Diligent::TextureViewDesc view;
            view.ViewType = depth ? Diligent::TEXTURE_VIEW_DEPTH_STENCIL
                                  : Diligent::TEXTURE_VIEW_RENDER_TARGET;
            view.TextureDim = layered ? Diligent::RESOURCE_DIM_TEX_2D_ARRAY
                                      : Diligent::RESOURCE_DIM_TEX_2D;
            view.MostDetailedMip = mip;
            view.NumMipLevels = 1u;
            view.FirstArraySlice = layer;
            view.NumArraySlices = 1u;
            Diligent::RefCntAutoPtr<Diligent::ITextureView> target;
            result.texture->CreateView(view, &target);
            if (!target)
            {
                return false;
            }
            result.targets.push_back(std::move(target));
        }
    }
    return true;
}

[[nodiscard]] DiligentNativeTexture CreateAttachment(
    Diligent::IRenderDevice& device,
    const Gfx::TextureDesc& desc,
    std::string* diagnostic)
{
    const bool depth = Gfx::HasFlag(desc.usage, Gfx::TextureUsageFlags::DepthStencil);
    const bool sampled = Gfx::HasFlag(desc.usage, Gfx::TextureUsageFlags::Sampled);
    const bool cube = desc.dimension == Gfx::TextureDimension::Cube;
    const bool array = desc.dimension == Gfx::TextureDimension::Texture2DArray;

    Diligent::TextureDesc nativeDesc;
    nativeDesc.Name = desc.debugName.empty() ? nullptr : desc.debugName.c_str();
    nativeDesc.Type = cube    ? Diligent::RESOURCE_DIM_TEX_CUBE
                      : array ? Diligent::RESOURCE_DIM_TEX_2D_ARRAY
                              : Diligent::RESOURCE_DIM_TEX_2D;
    nativeDesc.Width = desc.width;
    nativeDesc.Height = desc.height;
    nativeDesc.ArraySize = desc.arrayLayers;
    nativeDesc.Format = ToNativeTextureFormat(desc.format);
    nativeDesc.Usage = Diligent::USAGE_DEFAULT;
    nativeDesc.MipLevels = desc.mipLevels;
    nativeDesc.BindFlags = depth ? Diligent::BIND_DEPTH_STENCIL
                                 : Diligent::BIND_RENDER_TARGET;
    if (sampled)
    {
        nativeDesc.BindFlags |= Diligent::BIND_SHADER_RESOURCE;
        if (desc.mipLevels > 1u)
        {
            nativeDesc.MiscFlags = Diligent::MISC_TEXTURE_FLAG_GENERATE_MIPS;
        }
    }

    DiligentNativeTexture result;
    device.CreateTexture(nativeDesc, nullptr, &result.texture);
    if (!result.texture)
    {
        SetDiagnostic(diagnostic, "Diligent render target creation failed");
        return {};
    }
    if (sampled)
    {
        result.srv =
            result.texture->GetDefaultView(Diligent::TEXTURE_VIEW_SHADER_RESOURCE);
        if (!result.srv)
        {
            SetDiagnostic(diagnostic, "Diligent render target SRV creation failed");
            return {};
        }
    }
    // A plain depth texture is drawn into through its default view.
    if ((!depth || array) && !CreateTargetViews(result, desc, depth))
    {
        SetDiagnostic(diagnostic, "Diligent render target view creation failed");
        return {};
    }
    result.bytes = AttachmentBytes(desc);
    return result;
}

/// A storage texture: written by compute shaders through one view per mip,
/// and sampled with all its mips when it is also Sampled. A 3D one has one
/// mip whose view covers every slice.
[[nodiscard]] DiligentNativeTexture CreateStorageTexture(
    Diligent::IRenderDevice& device,
    const Gfx::TextureDesc& desc,
    std::string* diagnostic)
{
    const bool sampled = Gfx::HasFlag(desc.usage, Gfx::TextureUsageFlags::Sampled);
    const bool volume = desc.dimension == Gfx::TextureDimension::Texture3D;
    const auto dimension = volume ? Diligent::RESOURCE_DIM_TEX_3D : Diligent::RESOURCE_DIM_TEX_2D;

    Diligent::TextureDesc nativeDesc;
    nativeDesc.Name = desc.debugName.empty() ? nullptr : desc.debugName.c_str();
    nativeDesc.Type = dimension;
    nativeDesc.Width = desc.width;
    nativeDesc.Height = desc.height;
    if (volume)
    {
        nativeDesc.Depth = desc.depth;
    }
    nativeDesc.Format = ToNativeTextureFormat(desc.format);
    nativeDesc.Usage = Diligent::USAGE_DEFAULT;
    nativeDesc.MipLevels = desc.mipLevels;
    nativeDesc.BindFlags = Diligent::BIND_UNORDERED_ACCESS;
    if (sampled)
    {
        nativeDesc.BindFlags |= Diligent::BIND_SHADER_RESOURCE;
    }

    DiligentNativeTexture result;
    device.CreateTexture(nativeDesc, nullptr, &result.texture);
    if (!result.texture)
    {
        SetDiagnostic(diagnostic, "Diligent storage texture creation failed");
        return {};
    }
    if (sampled)
    {
        result.srv =
            result.texture->GetDefaultView(Diligent::TEXTURE_VIEW_SHADER_RESOURCE);
        if (!result.srv)
        {
            SetDiagnostic(diagnostic, "Diligent storage texture SRV creation failed");
            return {};
        }
    }
    for (std::uint32_t mip = 0; mip < desc.mipLevels; ++mip)
    {
        Diligent::TextureViewDesc view;
        view.ViewType = Diligent::TEXTURE_VIEW_UNORDERED_ACCESS;
        view.TextureDim = dimension;
        view.MostDetailedMip = mip;
        view.NumMipLevels = 1u;
        if (volume)
        {
            view.FirstDepthSlice = 0u;
            view.NumDepthSlices = desc.depth;
        }
        view.AccessFlags = Diligent::UAV_ACCESS_FLAG_READ_WRITE;
        Diligent::RefCntAutoPtr<Diligent::ITextureView> uav;
        result.texture->CreateView(view, &uav);
        if (!uav)
        {
            SetDiagnostic(diagnostic, "Diligent storage texture view creation failed");
            return {};
        }
        result.storage.push_back(std::move(uav));
    }
    result.bytes = AttachmentBytes(desc);
    return result;
}

} // namespace

Diligent::ITextureView* DiligentNativeTexture::StorageView(std::uint32_t mip) const noexcept
{
    return mip < storage.size() ? storage[mip].RawPtr() : nullptr;
}

Diligent::ITextureView* DiligentNativeTexture::TargetView(
    std::uint32_t mip, std::uint32_t layer) const noexcept
{
    if (!texture || targets.empty())
    {
        return nullptr;
    }
    const auto& native = texture->GetDesc();
    if (mip >= native.MipLevels || layer >= native.ArraySize)
    {
        return nullptr;
    }
    return targets[static_cast<std::size_t>(layer) * native.MipLevels + mip].RawPtr();
}

Diligent::TEXTURE_FORMAT ToNativeTextureFormat(
    Gfx::ResourceFormat format) noexcept
{
    using namespace Diligent;
    switch (format)
    {
    case Gfx::ResourceFormat::Rgba8Unorm:
        return TEX_FORMAT_RGBA8_UNORM;
    case Gfx::ResourceFormat::Rgba8UnormSrgb:
        return TEX_FORMAT_RGBA8_UNORM_SRGB;
    case Gfx::ResourceFormat::Bgra8Unorm:
        return TEX_FORMAT_BGRA8_UNORM;
    case Gfx::ResourceFormat::Bgra8UnormSrgb:
        return TEX_FORMAT_BGRA8_UNORM_SRGB;
    case Gfx::ResourceFormat::Depth24Stencil8:
        return TEX_FORMAT_D24_UNORM_S8_UINT;
    case Gfx::ResourceFormat::Depth32Float:
        return TEX_FORMAT_D32_FLOAT;
    case Gfx::ResourceFormat::Rgba16Float:
        return TEX_FORMAT_RGBA16_FLOAT;
    case Gfx::ResourceFormat::Rgba32Float:
        return TEX_FORMAT_RGBA32_FLOAT;
    case Gfx::ResourceFormat::R8Unorm:
        return TEX_FORMAT_R8_UNORM;
    case Gfx::ResourceFormat::R8Uint:
        return TEX_FORMAT_R8_UINT;
    case Gfx::ResourceFormat::R32Float:
        return TEX_FORMAT_R32_FLOAT;
    case Gfx::ResourceFormat::R32Uint:
        return TEX_FORMAT_R32_UINT;
    case Gfx::ResourceFormat::Unknown:
    default:
        return TEX_FORMAT_UNKNOWN;
    }
}

Gfx::ResourceFormat FromNativeTextureFormat(
    Diligent::TEXTURE_FORMAT format) noexcept
{
    using namespace Diligent;
    switch (format)
    {
    case TEX_FORMAT_RGBA8_UNORM:
        return Gfx::ResourceFormat::Rgba8Unorm;
    case TEX_FORMAT_RGBA8_UNORM_SRGB:
        return Gfx::ResourceFormat::Rgba8UnormSrgb;
    case TEX_FORMAT_BGRA8_UNORM:
        return Gfx::ResourceFormat::Bgra8Unorm;
    case TEX_FORMAT_BGRA8_UNORM_SRGB:
        return Gfx::ResourceFormat::Bgra8UnormSrgb;
    case TEX_FORMAT_D24_UNORM_S8_UINT:
        return Gfx::ResourceFormat::Depth24Stencil8;
    case TEX_FORMAT_D32_FLOAT:
        return Gfx::ResourceFormat::Depth32Float;
    case TEX_FORMAT_RGBA16_FLOAT:
        return Gfx::ResourceFormat::Rgba16Float;
    case TEX_FORMAT_RGBA32_FLOAT:
        return Gfx::ResourceFormat::Rgba32Float;
    case TEX_FORMAT_R8_UNORM:
        return Gfx::ResourceFormat::R8Unorm;
    case TEX_FORMAT_R8_UINT:
        return Gfx::ResourceFormat::R8Uint;
    case TEX_FORMAT_R32_FLOAT:
        return Gfx::ResourceFormat::R32Float;
    case TEX_FORMAT_R32_UINT:
        return Gfx::ResourceFormat::R32Uint;
    default:
        return Gfx::ResourceFormat::Unknown;
    }
}

DiligentNativeTexture CreateNativeTexture(
    Diligent::IRenderDevice& device,
    const Gfx::TextureDesc& desc,
    Gfx::GraphicsDataView initialData,
    std::string* diagnostic)
{
    if (Gfx::HasFlag(desc.usage, Gfx::TextureUsageFlags::Storage))
    {
        const auto bytes = AttachmentBytes(desc);
        if (!Gfx::IsValidTextureUsage(desc) || initialData.sizeBytes != 0u || bytes == 0u ||
            bytes > kMaxM4NativeTextureBytes)
        {
            SetDiagnostic(diagnostic, "Unsupported native Saga storage texture descriptor");
            return {};
        }
        return CreateStorageTexture(device, desc, diagnostic);
    }

    if (Gfx::IsAttachmentUsage(desc.usage))
    {
        if (!IsSupportedAttachmentDesc(desc) || initialData.sizeBytes != 0u)
        {
            SetDiagnostic(diagnostic, "Unsupported native Saga render target descriptor");
            return {};
        }
        return CreateAttachment(device, desc, diagnostic);
    }

    if (!IsSupportedNativeTextureDesc(desc))
    {
        SetDiagnostic(diagnostic, "Unsupported native Saga texture descriptor");
        return {};
    }

    if (!IsSupportedNativeTextureData(desc, initialData))
    {
        SetDiagnostic(diagnostic, "Invalid native Saga texture initial data");
        return {};
    }

    auto payload = CopyTexturePayload(desc, initialData);
    const auto mips = IsRgba8(desc.format) ? BuildRgba8MipChain(std::move(payload),
                                                 desc.width,
                                                 desc.height,
                                                 desc.mipLevels,
                                                 desc.format == Gfx::ResourceFormat::Rgba8UnormSrgb)
                            : std::vector<Rgba8MipLevel>{{desc.width, desc.height, std::move(payload)}};

    Diligent::TextureDesc nativeDesc;
    nativeDesc.Name = desc.debugName.empty() ? nullptr : desc.debugName.c_str();
    nativeDesc.Type = Diligent::RESOURCE_DIM_TEX_2D;
    nativeDesc.Width = desc.width;
    nativeDesc.Height = desc.height;
    nativeDesc.Format = ToNativeTextureFormat(desc.format);
    nativeDesc.BindFlags = Diligent::BIND_SHADER_RESOURCE;
    nativeDesc.Usage = Diligent::USAGE_IMMUTABLE;
    nativeDesc.MipLevels = static_cast<Diligent::Uint32>(mips.size());

    std::vector<Diligent::TextureSubResData> subResources(mips.size());
    for (std::size_t level = 0; level < mips.size(); ++level)
    {
        subResources[level].pData = mips[level].pixels.data();
        subResources[level].Stride =
            static_cast<Diligent::Uint64>(mips[level].width) * BytesPerPixel(desc.format);
    }

    Diligent::TextureData data;
    data.pSubResources = subResources.data();
    data.NumSubresources = static_cast<Diligent::Uint32>(subResources.size());

    DiligentNativeTexture result;
    device.CreateTexture(nativeDesc, &data, &result.texture);
    if (!result.texture)
    {
        SetDiagnostic(diagnostic, "Diligent texture creation failed");
        return {};
    }

    result.srv =
        result.texture->GetDefaultView(Diligent::TEXTURE_VIEW_SHADER_RESOURCE);
    if (!result.srv)
    {
        SetDiagnostic(diagnostic, "Diligent texture SRV creation failed");
        return {};
    }
    result.bytes = static_cast<std::uint64_t>(desc.width) * desc.height *
                   BytesPerPixel(desc.format);
    return result;
}

} // namespace SagaEngine::Render::Backend
