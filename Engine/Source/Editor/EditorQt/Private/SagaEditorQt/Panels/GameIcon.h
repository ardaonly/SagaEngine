// SPDX-License-Identifier: MPL-2.0
/// @file GameIcon.h
/// @brief The game icon kept in a project: read from a PNG or ICO the
///        creator picks, and shown again from the project.

#pragma once

#include <QBuffer>
#include <QByteArray>
#include <QImage>
#include <QImageReader>
#include <QPainter>
#include <QString>

#include <string>

namespace SagaEditor
{
/// A square PNG or ICO, 16 to 4096 pixels wide, as the 256 px PNG a project
/// keeps, base64. Empty when the file can't be used.
[[nodiscard]] inline QByteArray ImportGameIcon(const QString& path)
{
    QImageReader reader(path);
    const auto format = reader.format().toLower();
    if (format != "ico" && format != "png") return {};
    if (format == "ico")
    {
        int best = 0;
        int width = 0;
        const int count = reader.imageCount();
        if (count > 256) return {};
        for (int frame = 0; frame < count; ++frame)
        {
            if (!reader.jumpToImage(frame)) break;
            if (reader.size().width() > width)
            {
                width = reader.size().width();
                best = frame;
            }
        }
        reader.jumpToImage(best);
    }
    const auto size = reader.size();
    if (size.width() < 16 || size.width() > 4096 || size.width() != size.height()) return {};
    const auto original = reader.read();
    if (original.isNull() || original.size() != size) return {};
    // Draw onto a new surface to drop source metadata and guarantee an alpha channel.
    QImage image(256, 256, QImage::Format_RGBA8888);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(image.rect(), original);
    painter.end();
    QBuffer buffer;
    if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) return {};
    return buffer.data().toBase64();
}

/// The project's icon as a picture; null when there is none or it is not
/// the 256 px PNG that ImportGameIcon makes.
[[nodiscard]] inline QImage DecodeGameIcon(const std::string& encoded)
{
    if (encoded.empty() || encoded.size() > 512 * 1024) return {};
    QBuffer source;
    source.setData(QByteArray::fromBase64(QByteArray::fromStdString(encoded)));
    source.open(QIODevice::ReadOnly);
    QImageReader reader(&source, "png");
    reader.setAutoDetectImageFormat(false);
    if (reader.size() != QSize(256, 256)) return {};
    return reader.read();
}
} // namespace SagaEditor
