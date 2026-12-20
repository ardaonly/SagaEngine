// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Gizmos/GizmoPlacement.h"

#include <QAction>
#include <QMenu>
#include <QString>

#include <variant>

namespace SagaEditor
{
using LayoutOperation = std::variant<GizmoAlignment, GizmoDistribution>;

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
