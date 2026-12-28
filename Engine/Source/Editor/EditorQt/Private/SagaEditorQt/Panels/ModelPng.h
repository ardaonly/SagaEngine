// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Kit/SagaAssets.h"

#include <QBuffer>
#include <QImageReader>

namespace SagaEditor
{
/// The model worker accepts embedded JPEG too. Sprites and catalog images
/// continue to use the PNG-only entry point.
std::optional<SagaModelImage> DecodeModelTexture(const std::vector<std::uint8_t>& bytes);

inline std::optional<SagaModelImage> ReadModelImage(const std::vector<std::uint8_t>& bytes, const char* format)
{
    QByteArray data = QByteArray::fromRawData(reinterpret_cast<const char*>(bytes.data()),
                                              static_cast<qsizetype>(bytes.size()));
    QBuffer buffer(&data);
    if (!buffer.open(QIODevice::ReadOnly)) return std::nullopt;
    QImageReader reader(&buffer, format);
    reader.setAutoDetectImageFormat(false);
    const auto size = reader.size();
    if (size.isEmpty() || size.width() > 2048 || size.height() > 2048) return std::nullopt;
    const auto image = reader.read().convertToFormat(QImage::Format_RGBA8888);
    if (image.isNull() || image.size() != size) return std::nullopt;
    SagaModelImage result;
    result.width = static_cast<std::uint32_t>(image.width());
    result.height = static_cast<std::uint32_t>(image.height());
    result.rgba8.reserve(result.width * result.height * 4U);
    for (int y = 0; y < image.height(); ++y)
    {
        const auto* row = image.constScanLine(y);
        result.rgba8.insert(result.rgba8.end(), row, row + image.width() * 4);
    }
    return result;
}

inline std::optional<SagaModelImage> DecodeModelPng(const std::vector<std::uint8_t>& png)
{
    return ReadModelImage(png, "png");
}
} // namespace SagaEditor
