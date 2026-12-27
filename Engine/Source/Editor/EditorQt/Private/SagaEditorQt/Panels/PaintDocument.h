// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QColor>
#include <QJsonObject>
#include <QPolygon>
#include <optional>
#include <string>

class QPainter;

namespace SagaEditor::Canvas::Paint
{
inline constexpr int Width = 480, Height = 360;
inline constexpr int MaxMarks = 512, MaxPoints = 16384;

enum class Tool { Brush, Erase, Line, Oval, Rect, Select, Fill };

struct Mark
{
    Tool tool;
    QColor color;
    int size;
    QPolygon points;

    bool operator==(const Mark&) const = default;
    bool filled() const { return tool == Tool::Oval || tool == Tool::Rect; }
    QRectF bounds() const;
    bool contains(QPoint at) const;
    void draw(QPainter& painter) const;
};

using Marks = QList<Mark>;
std::optional<Marks> Read(const QJsonObject& model);
std::string Write(const Marks& marks, QJsonObject model, const std::string& id);
int PointCount(const Marks& marks);
} // namespace SagaEditor::Canvas::Paint
