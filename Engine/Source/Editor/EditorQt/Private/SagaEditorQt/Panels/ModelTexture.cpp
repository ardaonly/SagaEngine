// SPDX-License-Identifier: MPL-2.0
#include "ModelPng.h"

#include "SagaEngine/Resources/Formats/StaticModel.h"

#ifdef Q_OS_WIN
#include <QScopeGuard>
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#endif

namespace SagaEditor
{
std::optional<SagaModelImage> DecodeModelTexture(const std::vector<std::uint8_t>& bytes)
{
    if (bytes.size() < 3 || bytes.size() > 8U * 1024U * 1024U) return {};
    if (bytes[0] != 0xff || bytes[1] != 0xd8 || bytes[2] != 0xff) return DecodeModelPng(bytes);
#ifdef Q_OS_WIN
    // The minimal Qt package on Windows has no JPEG plugin. Use the system
    // JPEG decoder on the worker and check dimensions before copying pixels.
    using Microsoft::WRL::ComPtr;
    const auto init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(init) && init != RPC_E_CHANGED_MODE) return {};
    const auto release = qScopeGuard([init] { if (SUCCEEDED(init)) CoUninitialize(); });
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    UINT width = 0, height = 0;
    constexpr auto limit = SagaEngine::Resources::StaticModel::kMaxAlbedoSide;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()))) ||
        FAILED(factory->CreateDecoder(GUID_ContainerFormatJpeg, &GUID_VendorMicrosoft, &decoder)) ||
        FAILED(decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnDemand)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) ||
        !width || !height || width > limit || height > limit ||
        FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                     nullptr, 0, WICBitmapPaletteTypeCustom))) return {};
    SagaModelImage image{width, height, {}};
    image.rgba8.resize(width * height * 4U);
    if (FAILED(converter->CopyPixels(nullptr, width * 4U, static_cast<UINT>(image.rgba8.size()), image.rgba8.data())))
        return {};
    return image;
#else
    return ReadModelImage(bytes, "jpeg");
#endif
}
} // namespace SagaEditor
