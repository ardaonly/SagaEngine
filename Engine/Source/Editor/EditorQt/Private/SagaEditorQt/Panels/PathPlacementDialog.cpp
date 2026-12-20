// SPDX-License-Identifier: MPL-2.0
#include "PathPlacementDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace SagaEditor
{
namespace
{
class PathMap final : public QWidget
{
public:
    explicit PathMap(const PathSettings& settings, bool flat, QWidget* parent)
        : QWidget(parent), settings_(settings), flat_(flat)
    {
        setMinimumSize(400, 200);
        setObjectName("SagaPathMap");
        setCursor(Qt::CrossCursor);
    }

    std::function<void(int, double, double)> movePoint;
    int selected = 0;
    PathLayout layout;

private:
    const PathSettings& settings_;
    const bool flat_;
    double Vertical(const PathSettings::Point& point) const { return flat_ ? -point[1] : point[2]; }
    QPointF origin_;
    double pixels_ = 1;
    int drag_ = -1;

    QPointF Project(const PathSettings::Point& point) const
    {
        return origin_ + QPointF(point[0], Vertical(point)) * pixels_;
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.fillRect(rect(), palette().base());
        if (drag_ < 0)
        {
            // Freeze the mapping while dragging so the handle follows the pointer.
            double minX = 0, maxX = 0, minZ = 0, maxZ = 0;
            auto include = [&](const auto& point)
            {
                minX = std::min(minX, point[0]);
                maxX = std::max(maxX, point[0]);
                minZ = std::min(minZ, Vertical(point));
                maxZ = std::max(maxZ, Vertical(point));
            };
            for (const auto& point : settings_.offsets) include(point);
            for (const auto& point : layout.guide) include(point);
            pixels_ = std::min((width() - 64) / std::max(1.0, maxX - minX),
                               (height() - 64) / std::max(1.0, maxZ - minZ));
            origin_ = QPointF(width() * 0.5, height() * 0.5) -
                QPointF(minX + maxX, minZ + maxZ) * (pixels_ * 0.5);
        }
        painter.setPen(palette().mid().color());
        painter.drawLine(QPointF(0, origin_.y()), QPointF(width(), origin_.y()));
        painter.drawLine(QPointF(origin_.x(), 0), QPointF(origin_.x(), height()));
        painter.setPen(QPen(palette().highlight(), 2));
        for (std::size_t i = 1; i < layout.guide.size(); ++i)
            painter.drawLine(Project(layout.guide[i - 1]), Project(layout.guide[i]));
        painter.setBrush(palette().text());
        painter.setPen(Qt::NoPen);
        for (const auto& copy : layout.copies) painter.drawEllipse(Project(copy.position), 3.5, 3.5);
        painter.drawRect(QRectF(origin_ - QPointF(5, 5), QSizeF(10, 10)));
        painter.setPen(palette().text().color());
        painter.drawText(origin_ + QPointF(7, -9), tr("Start"));
        for (int i = 0; i < static_cast<int>(settings_.offsets.size()); ++i)
        {
            const auto pos = Project(settings_.offsets[i]);
            painter.setBrush(i == selected ? palette().highlight() : palette().base());
            painter.drawEllipse(pos, 6, 6);
            painter.drawText(pos + QPointF(7, -7), QString::number(i + 1));
        }
        painter.drawText(10, height() - 9, flat_ ? tr("Front view   +X right   +Y up") : tr("Top view   +X right   +Z down"));
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton) return;
        for (int i = static_cast<int>(settings_.offsets.size()) - 1; i >= 0; --i)
        {
            const auto delta = event->position() - Project(settings_.offsets[i]);
            if (QPointF::dotProduct(delta, delta) > 100) continue;
            drag_ = i;
            movePoint(i, settings_.offsets[i][0], Vertical(settings_.offsets[i]));
            return;
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (drag_ < 0 || !(event->buttons() & Qt::LeftButton)) return;
        const auto delta = (event->position() - origin_) / pixels_;
        movePoint(drag_, delta.x(), delta.y());
    }

    void mouseReleaseEvent(QMouseEvent*) override { drag_ = -1; update(); }
    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton || drag_ >= 0) return;
        const auto delta = (event->position() - origin_) / pixels_;
        movePoint(-1, delta.x(), delta.y());
    }
};
}

std::optional<PathSettings> AskPathPlacement(QWidget* parent, const PathPlacement& placement,
    const SceneDocument& scene, std::string_view sourceId)
{
    const auto* source = scene.FindEntity(sourceId);
    if (!source || !source->transform) return {};
    PathSettings settings;
    QDialog dialog(parent);
    dialog.setObjectName("SagaPathDialog");
    dialog.setWindowTitle(QStringLiteral("Repeat Along Path"));
    auto* panel = new QVBoxLayout(&dialog);
    auto* title = new QLabel(QStringLiteral("Start: %1   |   Drag points or double-click to append.")
        .arg(QString::fromStdString(source->name)));
    title->setTextFormat(Qt::PlainText);
    panel->addWidget(title);
    const bool flat = placement.Is2D();
    auto* map = new PathMap(settings, flat, &dialog);
    panel->addWidget(map, 1);
    auto* points = new QHBoxLayout;
    panel->addLayout(points);
    auto* point = new QComboBox;
    point->setObjectName("SagaPathPoint");
    points->addWidget(point);
    auto* add = new QPushButton(QStringLiteral("Add point"));
    auto* remove = new QPushButton(QStringLiteral("Remove"));
    points->addWidget(add);
    points->addWidget(remove);
    auto* markers = new QComboBox;
    markers->setObjectName("SagaPathMarkers");
    markers->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    markers->setMinimumContentsLength(12);
    markers->addItem(QStringLiteral("Use sibling position..."));
    std::vector<PathSettings::Point> coordinates;
    for (const auto& other : scene.Entities())
    {
        if (!other.transform || other.entityId == sourceId ||
            other.parentEntityId != source->parentEntityId) continue;
        auto offset = other.transform->position;
        for (std::size_t i = 0; i < 3; ++i) offset[i] -= source->transform->position[i];
        if (flat) offset[2] = 0;
        coordinates.push_back(offset);
        markers->addItem(QString::fromStdString(other.name + " [" + other.entityId + "]"));
    }
    markers->setEnabled(!coordinates.empty());
    points->addWidget(markers, 1);

    auto* axes = new QHBoxLayout;
    panel->addLayout(axes);
    std::array<QDoubleSpinBox*, 3> fields{};
    const char* names[] = {"X", "Y", "Z"};
    for (int i = 0; i < 3; ++i)
    {
        auto* field = fields[i] = new QDoubleSpinBox;
        field->setDecimals(4);
        field->setRange(-1000000, 1000000);
        field->setPrefix(QString::fromLatin1(names[i]) + QStringLiteral("  "));
        field->setObjectName(QStringLiteral("SagaPath") + QString::fromLatin1(names[i]));
        axes->addWidget(field);
        if (flat && i == 2) field->hide();
    }
    panel->addWidget(new QLabel(QStringLiteral("Offsets and spacing use the source parent's local units.")));
    auto* options = new QHBoxLayout;
    panel->addLayout(options);
    auto* spacing = new QDoubleSpinBox;
    spacing->setObjectName("SagaPathSpacing");
    spacing->setDecimals(3);
    spacing->setRange(0.001, 1000000);
    spacing->setValue(settings.spacing);
    spacing->setPrefix(QStringLiteral("Spacing  "));
    options->addWidget(spacing);
    auto* closed = new QCheckBox(QStringLiteral("Loop"));
    auto* fit = new QCheckBox(QStringLiteral("Fit"));
    fit->setToolTip(QStringLiteral("Adjust spacing to divide the full path into equal intervals."));
    auto* follow = new QCheckBox(QStringLiteral("Face along path"));
    follow->setToolTip(flat ? QStringLiteral("Align local +X with the path in XY.") :
                       QStringLiteral("Align each new object's forward axis (-Z) with the path."));
    options->addWidget(closed);
    options->addWidget(fit);
    options->addWidget(follow);
    auto* summary = new QLabel;
    summary->setTextFormat(Qt::PlainText);
    summary->setObjectName("SagaPathSummary");
    panel->addWidget(summary);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto* apply = buttons->button(QDialogButtonBox::Ok);
    apply->setObjectName("SagaPathApply");
    apply->setText(QStringLiteral("Place copies"));
    for (auto* button : {add, remove}) button->setAutoDefault(false);
    apply->setDefault(true);
    panel->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    auto refresh = [&]
    {
        settings.spacing = spacing->value();
        settings.closed = closed->isChecked();
        settings.fit = fit->isChecked();
        settings.follow = follow->isChecked();
        map->selected = point->currentIndex();
        map->layout = placement.Preview(settings);
        const auto& result = map->layout;
        apply->setEnabled(result.error.empty());
        remove->setEnabled(settings.offsets.size() > 1);
        add->setEnabled(settings.offsets.size() < PathPlacement::MaxOffsets);
        summary->setText(result.error.empty()
            ? QStringLiteral("%1 copies  |  %2 objects + group  |  Length %3  |  Step %4")
                .arg(static_cast<int>(result.copies.size()))
                .arg(static_cast<int>(result.copies.size() * placement.ObjectsPerCopy()))
                .arg(result.length, 0, 'f', 3).arg(result.step, 0, 'f', 3)
            : QString::fromStdString(result.error));
        map->update();
    };
    auto select = [&](int index)
    {
        const QSignalBlocker guard(point);
        while (point->count() > static_cast<int>(settings.offsets.size()))
            point->removeItem(point->count() - 1);
        while (point->count() < static_cast<int>(settings.offsets.size()))
            point->addItem(QStringLiteral("Point %1").arg(point->count() + 1));
        point->setCurrentIndex(index);
        for (int i = 0; i < 3; ++i)
        {
            const QSignalBlocker blocker(fields[i]);
            fields[i]->setValue(settings.offsets[index][i]);
        }
        refresh();
    };
    map->movePoint = [&](int index, double x, double z)
    {
        if (index < 0)
        {
            if (!add->isEnabled()) return;
            index = static_cast<int>(settings.offsets.size());
            settings.offsets.push_back({x, settings.offsets.back()[1], 0});
        }
        settings.offsets[index][0] = std::clamp(x, -1000000.0, 1000000.0);
        settings.offsets[index][flat ? 1 : 2] = std::clamp(flat ? -z : z, -1000000.0, 1000000.0);
        select(index);
    };
    QObject::connect(add, &QPushButton::clicked, &dialog, [&]
    {
        const auto end = settings.offsets.back();
        map->movePoint(-1, end[0] + settings.spacing, flat ? -end[1] : end[2]);
    });
    QObject::connect(remove, &QPushButton::clicked, &dialog, [&]
    {
        const auto index = point->currentIndex();
        settings.offsets.erase(settings.offsets.begin() + index);
        select(std::min(index, static_cast<int>(settings.offsets.size()) - 1));
    });
    QObject::connect(markers, &QComboBox::activated, &dialog, [&](int index)
    {
        if (index == 0) return;
        settings.offsets[point->currentIndex()] = coordinates[index - 1];
        markers->setCurrentIndex(0);
        select(point->currentIndex());
    });
    QObject::connect(point, &QComboBox::activated, &dialog, select);
    for (int i = 0; i < 3; ++i)
        QObject::connect(fields[i], &QDoubleSpinBox::valueChanged, &dialog, [&, i](double value)
        {
            settings.offsets[point->currentIndex()][i] = value;
            refresh();
        });
    QObject::connect(spacing, &QDoubleSpinBox::valueChanged, &dialog, refresh);
    for (auto* box : {closed, fit, follow}) QObject::connect(box, &QCheckBox::toggled, &dialog, refresh);
    select(0);
    dialog.resize(610, 510);
    if (dialog.exec() != QDialog::Accepted) return {};
    return settings;
}
}
