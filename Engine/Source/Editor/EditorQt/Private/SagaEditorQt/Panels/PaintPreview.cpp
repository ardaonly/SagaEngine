// SPDX-License-Identifier: MPL-2.0
#include "PaintPreview.h"
#include "PaintDocument.h"

#include "SagaEditor/Kit/PartPicture.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <cmath>

namespace SagaEditor::Canvas
{
PaintPreview PaintPreview::Capture(const SceneEntityReadModel& target,
    const std::vector<SceneEntityReadModel>& entities, PictureMeshes& meshes)
{
    PaintPreview result;
    if (!target.transform || target.place != "World") return result;
    const auto& t = *target.transform;
    // The packager makes a centred 4 x 3 XY quad. Mirror the actual signed
    // scale and rotation, even when the editable texture is mostly empty.
    const auto m = TransformedPicture(PictureMesh{},t).world;
    const double width = 4 * std::abs(m[0]) + 3 * std::abs(m[4]);
    const double height = 4 * std::abs(m[1]) + 3 * std::abs(m[5]);
    const double extent = std::max(width,height);
    if (!(extent > 1e-6) || !std::isfinite(extent) ||
        std::abs(m[0]*m[5] - m[1]*m[4]) < 1e-10) return result;
    constexpr int side = 264;
    const double scale = .46 / extent;
    const double unit = side * scale;
    // Paper Y runs downwards while scene Y runs upwards.
    result.placement = QTransform(m[0]*unit/120, -m[1]*unit/120,
                                 -m[4]*unit/120, m[5]*unit/120, side/2, side/2);
    result.placement.translate(-Paint::Width/2, -Paint::Height/2);
    result.placed = true;

    struct Neighbor
    {
        const SceneEntityReadModel* entity;
        double distance;
        std::string mesh;
    };
    std::vector<Neighbor> nearby;
    for (const auto& item : entities)
    {
        if (item.entityId == target.entityId || item.place != "World" || !item.transform ||
            item.parentEntityId != target.parentEntityId) continue;
        const auto& pos = item.transform->position;
        const double distance = std::hypot(pos[0]-t.position[0],pos[1]-t.position[1]);
        if (!(distance <= 2.5 * extent)) continue;
        for (const auto& component : item.components)
        {
            if (component.type != "MeshRenderer") continue;
            const auto data = QJsonDocument::fromJson(QByteArray::fromStdString(component.canonicalProperties));
            const auto id = data.object()["meshAssetId"].toString();
            if (!id.isEmpty()) nearby.push_back({&item,distance,id.toStdString()});
            break;
        }
    }
    // Bound mesh lookups and raster work on dense scenes. Take a snapshot
    // once, so a brush gesture never loads assets or walks the scene.
    constexpr std::size_t limit = 16;
    if (nearby.size() > limit)
    {
        std::partial_sort(nearby.begin(),nearby.begin()+limit,nearby.end(),
            [](const auto& a,const auto& b) { return a.distance < b.distance; });
        nearby.resize(limit);
    }
    std::stable_sort(nearby.begin(),nearby.end(),[](const auto& a,const auto& b)
    {
        return a.entity->transform->position[2] > b.entity->transform->position[2];
    });
    std::vector<PictureObject> front, back;
    std::size_t remaining = 180000;
    for (const auto& item : nearby)
    {
        const auto* mesh = meshes.Find(item.mesh);
        if (!mesh || mesh->indices.size() > remaining) continue;
        remaining -= mesh->indices.size();
        const auto& transform = *item.entity->transform;
        auto& plane = transform.position[2] > t.position[2] ? front : back;
        plane.push_back(TransformedPicture(*mesh,transform));
    }
    const auto render = [&](const auto& objects) -> QImage
    {
        if (objects.empty()) return {};
        const PictureView view{side,0,0,false};
        // Keep the same XY frame for both passes, but preserve depth within
        // each mesh. Solid Kit objects can also appear in a 2D scene.
        PictureFraming framing;
        framing.axis = AxisSnap::Front;
        double nearest = t.position[2];
        for (const auto& object : objects)
            if (const auto bounds = MeasurePicture(object))
                nearest = std::max(nearest,bounds->high[2]);
        PicturePicking frame;
        frame.eye = {m[12],m[13],float(nearest + std::max(1.0,extent))};
        frame.scale = float(scale);
        frame.offsetX = frame.offsetY = .5f;
        frame.holdFrame = true;
        const auto snapshot = RenderPicture(objects,view,&frame,framing);
        if (snapshot.rgba8.empty()) return {};
        return QImage(snapshot.rgba8.data(),side,side,QImage::Format_RGBA8888).copy();
    };
    result.behind = render(back);
    result.inFront = render(front);
    return result;
}
} // namespace SagaEditor::Canvas
