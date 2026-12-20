// SPDX-License-Identifier: MPL-2.0
#include "ScatterDialog.h"
#include "SagaEngine/Math/Quat.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace SagaEditor
{
namespace
{
class ScatterMap final : public QWidget
{
public:
    explicit ScatterMap(bool flat, QWidget* parent) : QWidget(parent), sign_(flat ? -1 : 1)
    {
        setMinimumSize(360, 300);
        setObjectName("SagaScatterMap");
        setCursor(Qt::SizeAllCursor);
    }

    ScatterSettings area;
    ScatterLayout preview;
    std::function<void(double, double)> moveArea;

private:
    const double sign_;
    double zoom_ = 1;
    QPointF anchor_;
    QPointF start_, previousOffset_;
    bool dragging_ = false;

    QPointF Project(double x, double z) const { return anchor_ + QPointF(x, sign_ * z) * zoom_; }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton) return;
        dragging_ = true;
        start_ = event->position();
        previousOffset_ = {area.offsetX, area.offsetZ};
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (!dragging_ || !(event->buttons() & Qt::LeftButton)) return;
        const auto delta = (event->position() - start_) / zoom_;
        moveArea(previousOffset_.x() + delta.x(), previousOffset_.y() + sign_ * delta.y());
    }

    void mouseReleaseEvent(QMouseEvent*) override
    {
        dragging_ = false;
        update();
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), palette().base());
        if (!dragging_)
        {
            zoom_ = std::min((width() - 48) / area.width, (height() - 48) / area.depth);
            anchor_ = QPointF(width() / 2.0, height() / 2.0) -
                QPointF(area.offsetX, sign_ * area.offsetZ) * zoom_;
        }
        const QRectF region(Project(area.offsetX - area.width / 2, area.offsetZ - sign_ * area.depth / 2),
                            QSizeF(area.width * zoom_, area.depth * zoom_));
        auto tint = palette().highlight().color();
        tint.setAlpha(24);
        p.setBrush(tint);
        p.setPen(QPen(palette().highlight(), 1.5));
        if (area.ellipse) p.drawEllipse(region);
        else p.drawRect(region);

        p.setPen(Qt::NoPen);
        p.setBrush(palette().mid());
        for (const auto& other : preview.nearby)
        {
            const auto pos = Project(other.x, other.z);
            p.drawRect(QRectF(pos - QPointF(3, 3), QSizeF(6, 6)));
        }
        p.setPen(QPen(palette().text(), 2));
        p.drawLine(anchor_ - QPointF(6, 0), anchor_ + QPointF(6, 0));
        p.drawLine(anchor_ - QPointF(0, 6), anchor_ + QPointF(0, 6));

        const auto radius = area.minDistance * zoom_ * 0.5;
        for (const auto& pose : preview.copies)
        {
            const auto pos = Project(pose.position[0], pose.position[sign_ < 0 ? 1 : 2]);
            if (radius > 5)
            {
                p.setBrush(Qt::NoBrush);
                p.setPen(palette().mid().color());
                p.drawEllipse(pos, radius, radius);
            }
            const auto& r = pose.rotation;
            const SagaEngine::Math::Quat rotation{static_cast<float>(r[0]), static_cast<float>(r[1]),
                static_cast<float>(r[2]), static_cast<float>(r[3])};
            const auto front = rotation.Rotate(sign_ < 0 ? SagaEngine::Math::Vec3::Right() : SagaEngine::Math::Vec3::Forward());
            p.setPen(QPen(palette().highlight(), 1.5));
            p.drawLine(pos, pos + QPointF(front.x, sign_ < 0 ? -front.y : front.z) * 7);
            p.setBrush(palette().highlight());
            const double size = std::clamp(2.5 * std::abs(pose.scale[0]), 1.5, 5.0);
            p.drawEllipse(pos, size, size);
        }
        p.setPen(palette().text().color());
        p.drawText(10, height() - 7, tr("+ Source    Squares: existing meshes"));
    }
};
}

std::optional<ScatterSettings> AskScatterPlacement(QWidget* parent, const ScatterPlacement& placement,
    const SceneDocument& scene, std::string_view sourceId)
{
    const auto* source = scene.FindEntity(sourceId);
    if (!source || !placement.Error().empty() || placement.ObjectsPerCopy() == 0) return {};
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Scatter Objects"));
    dialog.setObjectName("SagaScatterDialog");
    auto* outer = new QVBoxLayout(&dialog);
    auto* title = new QLabel(QStringLiteral("%1   |   Drag the preview to move the area.")
        .arg(QString::fromStdString(source->name).left(60)));
    title->setTextFormat(Qt::PlainText);
    outer->addWidget(title);
    auto* row = new QHBoxLayout;
    outer->addLayout(row, 1);
    const bool flat = placement.Is2D();
    auto* map = new ScatterMap(flat, &dialog);
    row->addWidget(map, 1);
    auto* form = new QFormLayout;
    row->addLayout(form);
    auto* shape = new QComboBox;
    shape->setObjectName("SagaScatterShape");
    shape->addItems({QStringLiteral("Ellipse"), QStringLiteral("Rectangle")});
    form->addRow(QStringLiteral("Area"), shape);
    auto* count = new QSpinBox;
    count->setObjectName("SagaScatterCount");
    const int limit = static_cast<int>(PropPlacement::MaxEntities / placement.ObjectsPerCopy());
    count->setRange(1, limit);
    count->setValue(std::min(40, limit));
    form->addRow(QStringLiteral("Copies"), count);
    const auto number = [&](const char* name, const char* label, double min, double max, double value)
    {
        auto* box = new QDoubleSpinBox;
        box->setObjectName(QStringLiteral("SagaScatter") + QString::fromLatin1(name));
        box->setDecimals(2);
        box->setRange(min, max);
        box->setValue(value);
        box->setSingleStep(max <= 100 ? 0.05 : 1);
        form->addRow(QString::fromLatin1(label), box);
        return box;
    };
    auto* width = number("Width", "Width (X)", 0.01, 100000, 30);
    auto* depth = number("Depth", flat ? "Height (Y)" : "Depth (Z)", 0.01, 100000, 30);
    auto* x = number("OffsetX", "Center X", -100000, 100000, 0);
    auto* z = number(flat ? "OffsetY" : "OffsetZ", flat ? "Center Y" : "Center Z", -100000, 100000, 0);
    auto* gap = number("Gap", "Min. spacing", 0.01, 100000, 2);
    auto* low = number("MinScale", "Min. scale", 0.01, 100, 0.8);
    auto* high = number("MaxScale", "Max. scale", 0.01, 100, 1.2);
    auto* yaw = number("Yaw", flat ? "Turn +/- (deg)" : "Yaw +/- (deg)", 0, 180, 180);
    auto* seedRow = new QHBoxLayout;
    auto* seed = new QSpinBox;
    seed->setObjectName("SagaScatterSeed");
    seed->setRange(0, 2147483647);
    seed->setValue(42);
    auto* reroll = new QPushButton(QStringLiteral("Next"));
    reroll->setAutoDefault(false);
    reroll->setObjectName("SagaScatterNext");
    seedRow->addWidget(seed);
    seedRow->addWidget(reroll);
    form->addRow(QStringLiteral("Seed"), seedRow);
    auto* groves = new QCheckBox(QStringLiteral("Cluster into groves"));
    auto* avoid = new QCheckBox(QStringLiteral("Avoid existing mesh pivots"));
    auto* partial = new QCheckBox(QStringLiteral("Allow fewer copies"));
    groves->setObjectName("SagaScatterGroves");
    avoid->setObjectName("SagaScatterAvoid");
    partial->setObjectName("SagaScatterPartial");
    avoid->setChecked(true);
    form->addRow(groves);
    form->addRow(avoid);
    form->addRow(partial);
    outer->addWidget(new QLabel(flat ? QStringLiteral("Local XY plane. Copies keep their depth.") : QStringLiteral(
        "Spacing uses parent-local XZ pivots. Copies stay at the source height.")));
    auto* summary = new QLabel;
    summary->setObjectName("SagaScatterSummary");
    summary->setTextFormat(Qt::PlainText);
    summary->setWordWrap(true);
    outer->addWidget(summary);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto* place = buttons->button(QDialogButtonBox::Ok);
    place->setObjectName("SagaScatterApply");
    place->setDefault(true);
    outer->addWidget(buttons);

    // Coalesce typing and dragging. Never accept a preview for older values.
    QTimer timer;
    timer.setInterval(35);
    timer.setSingleShot(true);
    auto refresh = [&]
    {
        auto& s = map->area;
        s.width = width->value();
        s.depth = depth->value();
        s.offsetX = x->value();
        s.offsetZ = z->value();
        s.minDistance = gap->value();
        s.minScale = low->value();
        s.maxScale = high->value();
        s.yawDegrees = yaw->value();
        s.count = static_cast<std::size_t>(count->value());
        s.seed = static_cast<std::uint32_t>(seed->value());
        s.ellipse = shape->currentIndex() == 0;
        s.groves = groves->isChecked();
        s.avoidMeshes = avoid->isChecked();
        s.allowFewer = partial->isChecked();
        map->preview = placement.Preview(s);
        const int actual = static_cast<int>(map->preview.copies.size());
        auto text = QStringLiteral("%1 / %2 copies   |   %3 objects + group")
            .arg(actual).arg(count->value()).arg(actual * static_cast<int>(placement.ObjectsPerCopy()));
        if (!map->preview.error.empty()) text += QStringLiteral("\n") + QString::fromStdString(map->preview.error);
        summary->setText(text);
        place->setText(QStringLiteral("Place %1 copies").arg(actual));
        place->setEnabled(map->preview.error.empty() && actual > 0);
        map->update();
    };
    auto schedule = [&]
    {
        place->setEnabled(false);
        if (!timer.isActive()) timer.start();
    };
    QObject::connect(&timer, &QTimer::timeout, &dialog, refresh);
    for (auto* field : {width, depth, x, z, gap, low, high, yaw})
        QObject::connect(field, &QDoubleSpinBox::valueChanged, &dialog, schedule);
    for (auto* field : {count, seed})
        QObject::connect(field, &QSpinBox::valueChanged, &dialog, schedule);
    for (auto* field : {groves, avoid, partial})
        QObject::connect(field, &QCheckBox::toggled, &dialog, schedule);
    QObject::connect(shape, &QComboBox::currentIndexChanged, &dialog, schedule);
    QObject::connect(reroll, &QPushButton::clicked, &dialog, [seed]
    {
        seed->setValue(seed->value() == seed->maximum() ? 0 : seed->value() + 1);
    });
    map->moveArea = [x, z](double xValue, double zValue)
    {
        x->setValue(xValue);
        z->setValue(zValue);
    };
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&]
    {
        if (!timer.isActive() && place->isEnabled()) dialog.accept();
    });
    refresh();
    dialog.resize(770, 600);
    if (dialog.exec() != QDialog::Accepted) return {};
    return map->area;
}
}
