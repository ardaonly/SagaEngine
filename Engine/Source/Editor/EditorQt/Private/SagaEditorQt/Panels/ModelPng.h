// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Kit/SagaAssets.h"

#include <QBuffer>
#include <QImageReader>

namespace SagaEditor
{
inline std::optional<SagaModelImage> DecodeModelPng(const std::vector<std::uint8_t>& png)
{
    QByteArray data = QByteArray::fromRawData(reinterpret_cast<const char*>(png.data()),
                                              static_cast<qsizetype>(png.size()));
    QBuffer buffer(&data);
    if (!buffer.open(QIODevice::ReadOnly)) return std::nullopt;
    QImageReader reader(&buffer, "png");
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
} // namespace SagaEditor
