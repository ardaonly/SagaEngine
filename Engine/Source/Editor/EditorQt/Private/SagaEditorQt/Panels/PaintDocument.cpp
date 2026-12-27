// SPDX-License-Identifier: MPL-2.0
#include "PaintDocument.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>
#include <QPainterPath>
#include <array>
#include <algorithm>
#include <utility>

namespace SagaEditor::Canvas::Paint
{
namespace
{
const std::array<QString,5> Names{"brush","erase","line","oval","rect"};
}

QRectF Mark::bounds() const
{
    const auto box = points.boundingRect();
    return QRectF(QPointF(box.topLeft()), QPointF(box.bottomRight()));
}

bool Mark::contains(QPoint at) const
{
    if (filled())
    {
        if (tool == Tool::Rect) return bounds().contains(at);
        QPainterPath ellipse;
        ellipse.addEllipse(bounds());
        return ellipse.contains(at);
    }
    const double radius = size / 2.;
    for (int i = 0; i < points.size(); ++i)
    {
        const QPointF start = points[i];
        const auto v = QPointF(points[std::max(0,i-1)]) - start;
        const auto d = QPointF(at) - start;
        const double length = QPointF::dotProduct(v,v);
        const auto delta = length == 0 ? d : d - v * std::clamp(QPointF::dotProduct(d,v)/length,0.,1.);
        if (QPointF::dotProduct(delta,delta) <= radius*radius) return true;
    }
    return false;
}

void Mark::draw(QPainter& painter) const
{
    painter.save();
    if (filled())
    {
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        if (tool == Tool::Oval) painter.drawEllipse(bounds());
        else painter.drawRect(bounds());
    }
    else
    {
        if (tool == Tool::Erase) painter.setCompositionMode(QPainter::CompositionMode_Clear);
        painter.setPen(QPen(color,size,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        if (points.size() == 1 || (points.size() == 2 && points.first() == points.last()))
            painter.drawPoint(points.first());
        else painter.drawPolyline(points);
    }
    painter.restore();
}

int PointCount(const Marks& marks)
{
    int total = 0;
    for (const auto& m : marks) total += int(m.points.size());
    return total;
}

std::optional<Marks> Read(const QJsonObject& model)
{
    Marks marks;
    if (model.isEmpty()) return marks;
    const auto geometry = model["geometry"].toObject();
    const auto paint = geometry["paint"].toObject();
    const auto shapes = paint["shapes"].toArray();
    const auto material = model["material"].toObject();
    if (model["schemaVersion"].toInt() != 2 || model["kind"].toString() != "static-model" ||
        model["provenance"].toObject()["origin"].toString().isEmpty() ||
        material["shaderDependency"].toString() != "renderer.solid" || material.contains("albedo") ||
        material["baseColor"].toArray() != QJsonArray{1,1,1,1} || material["surface"].toString() != "sprite" ||
        geometry.size() != 1 || paint.size() != 1 || shapes.empty() || shapes.size() > MaxMarks) return {};
    int budget = MaxPoints;
    for (const auto value : shapes)
    {
        const auto item = value.toObject();
        const auto kind = std::find(Names.begin(),Names.end(),item["type"].toString());
        const auto rgb = item["color"].toInt(-1);
        const auto size = item["size"].toInt();
        const auto pts = item["points"].toArray();
        if (kind == Names.end() || item.size() != 4 || rgb < 0 || rgb > 0xffffff ||
            size < 1 || size > 64 || pts.empty() || pts.size() > budget) return {};
        budget -= int(pts.size());
        Mark mark{Tool(kind - Names.begin()), QColor::fromRgb(QRgb(rgb)), size, {}};
        if (mark.tool != Tool::Brush && mark.tool != Tool::Erase && pts.size() != 2) return {};
        for (const auto point : pts)
        {
            const auto pair = point.toArray();
            const int x = pair.at(0).toInt(-1), y = pair.at(1).toInt(-1);
            if (pair.size() != 2 || x < 0 || y < 0 || x > Width || y > Height) return {};
            mark.points << QPoint(x,y);
        }
        if (mark.filled() && mark.bounds().isEmpty()) return {};
        marks.append(std::move(mark));
    }
    return marks;
}

std::string Write(const Marks& marks, QJsonObject model, const std::string& id)
{
    if (model.isEmpty())
    {
        model["schemaVersion"] = 2;
        model["kind"] = "static-model";
        model["provenance"] = QJsonObject{{"license","LicenseRef-Project"}, {"author","Project author"},
                                          {"origin","Saga Studio drawing"}};
        model["material"] = QJsonObject{{"shaderDependency","renderer.solid"}, {"surface","sprite"},
                                        {"baseColor",QJsonArray{1,1,1,1}}};
    }
    QJsonArray shapes;
    for (const auto& m : marks)
    {
        QJsonArray pts;
        for (const auto p : m.points) pts.append(QJsonArray{p.x(),p.y()});
        shapes.append(QJsonObject{{"type",Names[std::size_t(m.tool)]}, {"points",pts},
                                  {"color",int(m.color.rgb() & 0xffffff)}, {"size",m.size}});
    }
    model["geometry"] = QJsonObject{{"paint",QJsonObject{{"shapes",shapes}}}};
    model["assetId"] = QString::fromStdString(id);
    return QJsonDocument(model).toJson(QJsonDocument::Compact).toStdString();
}
} // namespace SagaEditor::Canvas::Paint
