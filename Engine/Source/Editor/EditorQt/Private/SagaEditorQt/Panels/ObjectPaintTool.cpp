// SPDX-License-Identifier: MPL-2.0
#include "ObjectPaintTool.h"
#include "SagaEngine/Math/MathConstants.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace SagaEditor
{
bool ObjectPaintTool::Configure(QWidget* parent, const SceneDocument& scene,
                                const std::vector<const SceneEntityReadModel*>& roots)
{
    message_.clear();
    std::vector<std::string_view> ids;
    for (const auto* root : roots) ids.push_back(root->entityId);
    const ObjectBrush check(scene, ids, {});
    if (!check.Error().empty())
    {
        message_ = QString::fromStdString(check.Error());
        return false;
    }
    flat_ = check.Is2D();
    sources_.clear();
    QDialog dialog(parent);
    dialog.setObjectName("SagaObjectBrush");
    dialog.setWindowTitle(QObject::tr("Paint Objects"));
    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(QObject::tr("Drag to paint. Release to apply one stroke. Esc cancels.\n"
                                             "Palette weights are relative. Zero skips a prop.")));
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFixedHeight(std::min(210, 32 + 38 * static_cast<int>(roots.size())));
    auto* list = new QWidget;
    scroll->setWidget(list);
    auto* palette = new QFormLayout(list);
    layout->addWidget(scroll);
    std::vector<QSpinBox*> weights;
    for (const auto* root : roots)
    {
        sources_.push_back(root->entityId);
        auto* weight = new QSpinBox;
        weight->setObjectName("SagaBrushWeight");
        weight->setRange(0, 1000);
        weight->setValue(1);
        auto* name = new QLabel(QString::fromStdString(root->name).left(44));
        name->setTextFormat(Qt::PlainText);
        palette->addRow(name, weight);
        weights.push_back(weight);
    }
    auto* form = new QFormLayout;
    layout->addLayout(form);
    const auto integer = [&](const char* id, const QString& label, int low, int high, int value)
    {
        auto* field = new QSpinBox;
        field->setObjectName(QString::fromLatin1(id));
        field->setRange(low, high);
        field->setValue(value);
        form->addRow(label, field);
        return field;
    };
    auto* radius = integer("SagaBrushRadius", QObject::tr("Radius (px)"), 1, 256, 28);
    auto* samples = integer("SagaBrushSamples", QObject::tr("Samples per dab"), 1, 16, 4);
    auto* seed = integer("SagaBrushSeed", QObject::tr("Seed"), 0, 2147483647, 42);
    auto* gap = new QDoubleSpinBox;
    gap->setObjectName("SagaBrushSpacing");
    gap->setRange(0.01, 100000);
    gap->setValue(1);
    form->addRow(flat_ ? QObject::tr("Stroke spacing (XY)") : QObject::tr("Stroke spacing (XZ)"), gap);
    auto* space = new QCheckBox(QObject::tr("Keep spacing from earlier strokes in this session"));
    space->setObjectName("SagaBrushSpaceAcrossStrokes");
    space->setChecked(true);
    form->addRow(space);
    auto* surface = new QCheckBox(QObject::tr("Paint on visible mesh surfaces"));
    surface->setObjectName("SagaBrushSurface");
    auto* align = new QCheckBox(QObject::tr("Align up to face normal"));
    align->setChecked(true);
    auto* offset = new QDoubleSpinBox;
    offset->setRange(-10000, 10000);
    offset->setSingleStep(0.05);
    form->addRow(surface);
    form->addRow(align);
    auto* slope = integer("SagaBrushSlope", QObject::tr("Maximum slope (degrees)"), 0, 90, 60);
    form->addRow(QObject::tr("Pivot offset along normal"), offset);
    if (flat_)
    {
        for (QWidget* field : std::array<QWidget*, 4>{surface, align, slope, offset})
            form->setRowVisible(field, false);
    }
    else
    {
        const auto enable = [=](bool active)
        {
            align->setEnabled(active);
            slope->setEnabled(active);
            offset->setEnabled(active);
        };
        QObject::connect(surface, &QCheckBox::toggled, &dialog, enable);
        enable(false);
    }
    layout->addWidget(new QLabel(flat_ ? QObject::tr("Paint on the first prop's XY plane.") :
        QObject::tr("With surfaces off, paint on the first prop's XZ plane.")));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto* start = buttons->button(QDialogButtonBox::Ok);
    start->setText(QObject::tr("Start painting"));
    for (auto* field : weights)
        QObject::connect(field, &QSpinBox::valueChanged, &dialog, [start, weights]
        {
            start->setEnabled(std::any_of(weights.begin(), weights.end(),
                [](const QSpinBox* item) { return item->value() > 0; }));
        });
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return false;
    paintedGroups_.clear();
    spaceAcrossStrokes_ = space->isChecked();
    settings_.weights.clear();
    for (const auto* weight : weights) settings_.weights.push_back(static_cast<unsigned>(weight->value()));
    settings_.seed = static_cast<std::uint32_t>(seed->value());
    settings_.radius = static_cast<float>(radius->value());
    settings_.samples = static_cast<unsigned>(samples->value());
    settings_.spacing = gap->value();
    settings_.surface = !flat_ && surface->isChecked();
    settings_.alignUp = align->isChecked();
    settings_.maxSlope = static_cast<float>(slope->value());
    settings_.offset = static_cast<float>(offset->value());
    return true;
}

bool ObjectPaintTool::Begin(const SceneDocument& scene)
{
    CancelStroke();
    message_.clear();
    if ((scene.Dimension() == SceneDimension::TwoD) != flat_) return false;
    std::vector<std::string_view> ids(sources_.begin(), sources_.end());
    auto brush = std::make_unique<ObjectBrush>(scene, ids, settings_, paintedGroups_);
    if (!brush->Error().empty())
    {
        message_ = QString::fromStdString(brush->Error());
        return false;
    }
    if (Surface())
    {
        auto view = BuildEditorRenderSceneSnapshot(scene);
        if (!view.Succeeded())
        {
            message_ = QObject::tr("Check the scene meshes before painting.");
            return false;
        }
        meshes_ = std::move(view.snapshot.entities);
    }
    stroke_ = std::move(brush);
    return true;
}

const EditorRenderEntitySnapshot* ObjectPaintTool::Mesh(std::string_view id) const
{
    const auto it = std::lower_bound(meshes_.begin(), meshes_.end(), id,
        [](const auto& mesh, std::string_view key) { return mesh.sceneEntityId < key; });
    return it != meshes_.end() && it->sceneEntityId == id ? &*it : nullptr;
}

std::optional<GizmoSurface> ObjectPaintTool::OnPlane(const ViewportRay& ray) const
{
    return stroke_ ? stroke_->OnPlane(ray) : std::nullopt;
}

void ObjectPaintTool::Move(QPointF position, const ObjectBrush::Picker& pick)
{
    cursor_ = position;
    if (stroke_) stroke_->Trace(static_cast<float>(position.x()), static_cast<float>(position.y()), pick);
}

bool ObjectPaintTool::Finish(SceneDocument& scene, UndoRedoStack& journal)
{
    if (!stroke_) return false;
    auto stroke = std::move(stroke_);
    meshes_.clear();
    std::string error;
    const auto group = stroke->Commit(scene, journal, error);
    if (!group)
    {
        message_ = QString::fromStdString(error);
        return false;
    }
    if (spaceAcrossStrokes_ && std::find(paintedGroups_.begin(), paintedGroups_.end(), *group) == paintedGroups_.end())
        paintedGroups_.push_back(*group);
    ++settings_.seed;
    message_ = (stroke->Full() ? QObject::tr("Stroke limit reached. Painted %1 props.") :
                                 QObject::tr("Painted %1 props. Drag again or press Esc to exit."))
        .arg(static_cast<int>(stroke->Points().size()));
    return true;
}

void ObjectPaintTool::CancelStroke()
{
    stroke_.reset();
    meshes_.clear();
    cursor_.reset();
}

std::vector<TransformGizmoLine> ObjectPaintTool::Overlay(
    const ViewportCamera& camera, float width, float height, float ratio) const
{
    std::vector<TransformGizmoLine> lines;
    if (!cursor_) return lines;
    const auto color = stroke_ && stroke_->Full() ? 0xff508effu : 0xff99ee64u;
    const auto circle = [&](int i)
    {
        const float angle = SagaEngine::Math::kPi * static_cast<float>(i) / 24;
        return std::array<float, 2>{
            ratio * (static_cast<float>(cursor_->x()) + settings_.radius * std::cos(angle)),
            ratio * (static_cast<float>(cursor_->y()) + settings_.radius * std::sin(angle))};
    };
    for (int i = 0; i < 48; ++i) lines.push_back({circle(i), circle(i + 1), color, ratio * 1.5f});
    if (!stroke_) return lines;
    for (const auto& point : stroke_->Points())
    {
        const auto pixel = WorldToScreen(camera, point, width, height);
        if (!pixel) continue;
        const auto [x, y] = *pixel;
        const float d = 4 * ratio;
        lines.push_back({{x - d, y}, {x + d, y}, color, 2 * ratio});
        lines.push_back({{x, y - d}, {x, y + d}, color, 2 * ratio});
    }
    return lines;
}
}
