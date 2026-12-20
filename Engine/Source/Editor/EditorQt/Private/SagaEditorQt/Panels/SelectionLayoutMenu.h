// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Gizmos/GizmoPlacement.h"

#include "SagaEditor/SceneEditing/SceneTransformSelection.h"

#include <QAction>
#include <QMenu>
#include <QString>

#include <initializer_list>
#include <variant>

namespace SagaEditor
{
enum class PlacementCommand { Drop, CheckContact };
using LayoutOperation = std::variant<GizmoAlignment, GizmoDistribution, PlacementCommand>;

/// Settings belong to this viewport, not the scene file or undo history.
struct ViewportPlacementSettings
{
    MoveSnapMode mode = MoveSnapMode::Increment;
    TransformGizmoSnap snap;
    float dropLimit = 1000.f;
};

template<class Current, class Run>
void PopulatePlacementMenu(QMenu* menu, QWidget* owner, bool planar, bool canDrop,
                           ViewportPlacementSettings& settings, Current current, Run run)
{
    auto* modes = menu->addMenu(QMenu::tr("Move snapping (Ctrl)"));
    modes->setObjectName(QStringLiteral("saga.selection.snap"));
    const auto choice = [&](QMenu* group, const QString& title, auto* field, auto value)
    {
        auto* action = group->addAction(title);
        action->setCheckable(true);
        action->setChecked(*field == value);
        QObject::connect(action, &QAction::triggered, owner, [field, value, current]
        {
            if (current()) *field = value;
        });
    };
    const auto add = [&](MoveSnapMode mode, const QString& title)
    {
        choice(modes, title, &settings.mode, mode);
    };
    add(MoveSnapMode::Increment, QMenu::tr("Steps from start"));
    add(MoveSnapMode::Grid, QMenu::tr("Grid from scene origin"));
    modes->addSeparator();
    add(MoveSnapMode::Vertex, QMenu::tr("Vertex"));
    add(MoveSnapMode::Edge, QMenu::tr("Nearest edge"));
    add(MoveSnapMode::Midpoint, QMenu::tr("Edge midpoint"));
    if (!planar)
    {
        modes->addSeparator();
        add(MoveSnapMode::Surface, QMenu::tr("Surface under cursor (free)"));
        add(MoveSnapMode::AlignSurface, QMenu::tr("Surface and align up (free)"));
    }

    auto* steps = menu->addMenu(QMenu::tr("Snap settings"));
    steps->setObjectName(QStringLiteral("saga.selection.snap.settings"));
    const auto options = [&](const QString& name, float& field, std::initializer_list<float> presets)
    {
        auto* group = steps->addMenu(name);
        for (const float value : presets)
            choice(group, QString::number(value), &field, value);
    };
    options(QMenu::tr("Move step"), settings.snap.translateStep, {.01f, .1f, .25f, .5f, 1.f, 2.f, 5.f});
    options(QMenu::tr("Rotation (degrees)"), settings.snap.rotateDegrees, {1.f, 5.f, 15.f, 30.f, 45.f, 90.f});
    options(QMenu::tr("Scale step"), settings.snap.scaleStep, {.01f, .05f, .1f, .25f, .5f, 1.f});
    options(QMenu::tr("Vertex / edge radius (px)"), settings.snap.featureRadiusPixels, {4.f, 8.f, 12.f, 20.f, 32.f});
    if (!planar)
        options(QMenu::tr("Maximum drop distance"), settings.dropLimit, {1.f, 10.f, 100.f, 1000.f, 10000.f});
    steps->addSeparator();
    QObject::connect(steps->addAction(QMenu::tr("Reset snapping")), &QAction::triggered, owner,
        [&settings, current] { if (current()) settings = {}; });

    if (planar) return;
    menu->addSeparator();
    auto* drop = menu->addAction(QMenu::tr("Drop to Ground"));
    drop->setObjectName(QStringLiteral("saga.selection.drop"));
    drop->setEnabled(canDrop);
    QObject::connect(drop, &QAction::triggered, owner,
        [current, run] { if (current()) run(PlacementCommand::Drop); });
    auto* check = menu->addAction(QMenu::tr("Check mesh surface contact"));
    check->setObjectName(QStringLiteral("saga.selection.contact"));
    QObject::connect(check, &QAction::triggered, owner,
        [current, run] { if (current()) run(PlacementCommand::CheckContact); });
}

/// The menu only describes the request. Resolve the live scene again on activation.
template<class Apply>
QMenu* CreateSelectionLayoutMenu(QWidget* owner, const QString& reference,
                                 SceneDimension dimension, std::size_t count, Apply apply)
{
    auto* menu = new QMenu(owner);
    menu->setObjectName(QStringLiteral("saga.selection.layout"));
    QObject::connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
    menu->addSection(QMenu::tr("Align and distribute"));
    const auto addAxis = [&](GizmoLayoutAxis axis, const QString& title)
    {
        auto* group = menu->addMenu(title);
        const auto add = [&](const QString& text, LayoutOperation operation, bool enabled)
        {
            auto* action = group->addAction(text);
            action->setEnabled(enabled);
            QObject::connect(action, &QAction::triggered, owner,
                [apply, axis, operation] { apply(axis, operation); });
        };
        group->addAction(QMenu::tr("Align to %1").arg(reference))->setEnabled(false);
        add(QMenu::tr("Minimum"), GizmoAlignment::Minimum, count >= 2);
        add(QMenu::tr("Center"), GizmoAlignment::Center, count >= 2);
        add(QMenu::tr("Maximum"), GizmoAlignment::Maximum, count >= 2);
        group->addAction(count < 3 ? QMenu::tr("Distribute (select 3 or more)") :
                                      QMenu::tr("Distribute"))->setEnabled(false);
        add(QMenu::tr("Equal centers"), GizmoDistribution::EqualCenters, count >= 3);
        add(QMenu::tr("Equal gaps"), GizmoDistribution::EqualGaps, count >= 3);
    };
    addAxis(GizmoLayoutAxis::X, QMenu::tr("World X"));
    addAxis(GizmoLayoutAxis::Y, QMenu::tr("World Y"));
    if (dimension != SceneDimension::TwoD)
        addAxis(GizmoLayoutAxis::Z, QMenu::tr("World Z"));
    return menu;
}
} // namespace SagaEditor
