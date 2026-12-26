// SPDX-License-Identifier: MPL-2.0
#include "AssemblyDialog.h"

#include "DrawingPreview.h"
#include "SagaEditor/Kit/PartPicture.h"

#include <QtConcurrent/QtConcurrentRun>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace SagaEditor
{
namespace
{
QString Text(const std::string& text) { return QString::fromStdString(text); }

std::string Title(const std::string& id) { return id.starts_with("drawing.") ? id.substr(8) : id; }

class AssemblyPreview final : public QWidget
{
public:
    explicit AssemblyPreview(QWidget* parent) : QWidget(parent)
    {
        setObjectName("AssemblyPreview");
        setAccessibleName("Assembly preview");
        setMinimumSize(300, 300);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    std::function<void(int)> picked;
    std::function<void(double, double, bool, bool)> movePart;
    QString hint;

    void Show(std::vector<PictureObject> objects, int current)
    {
        objects_ = std::move(objects);
        current_ = current;
        if (!pressed_) setCursor(objects_.empty() ? Qt::ArrowCursor : Qt::OpenHandCursor);
        Invalidate();
    }

    void Camera(float yaw, float pitch)
    {
        front_ = yaw == 0 && pitch == 0;
        view_.yawDegrees = yaw;
        view_.pitchDegrees = pitch;
        view_.shadow = !front_;
        Invalidate();
    }

private:
    PictureView view_{360, 28, 16, true};
    std::vector<PictureObject> objects_;
    PicturePicking picking_;
    PicturePicking::Hit hit_;
    int current_ = -1;
    QImage image_;
    QPoint press_, last_;
    bool pressed_ = false, orbit_ = false, front_ = false;

    void Invalidate()
    {
        image_ = {};
        picking_.hits.clear();
        update();
    }

    QRect Frame() const
    {
        const int side = std::min(width(), height());
        return {(width() - side) / 2, (height() - side) / 2, side, side};
    }

    void Render()
    {
        view_.size = orbit_ || picking_.holdFrame ? 168 : std::min(448, Frame().width());
        const auto picture = RenderPicture(objects_, view_, &picking_);
        if (picture.rgba8.empty()) return;
        const int n = view_.size;
        image_ = QImage(picture.rgba8.data(), n, n, QImage::Format_RGBA8888).copy();
        if (current_ < 0) return;
        // Outline the visible silhouette. Leave the material and texture intact.
        const auto color = palette().base().color().lightness() < 128 ? QColor("#79C8FF") : QColor("#155CBE");
        const auto selected = [this](int i) { return picking_.hits[i].object == current_; };
        for (int y = 1; y < n - 1; ++y)
            for (int x = 1; x < n - 1; ++x)
            {
                const int i = y * n + x;
                if (!selected(i) && (selected(i - 1) || selected(i + 1) || selected(i - n) || selected(i + n)))
                    image_.setPixelColor(x, y, color);
            }
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), palette().base());
        auto dot = palette().text().color();
        dot.setAlpha(32);
        painter.setPen(dot);
        for (int y = height() / 2 % 20; y < height(); y += 20)
            for (int x = width() / 2 % 20; x < width(); x += 20)
                painter.drawPoint(x, y);
        if (objects_.empty())
        {
            painter.setPen(palette().text().color());
            painter.drawText(rect().adjusted(24, 12, -24, -12), Qt::AlignCenter | Qt::TextWordWrap, hint);
            return;
        }
        if (image_.isNull()) Render();
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(Frame(), image_);
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        if (objects_.empty() || e->button() != Qt::LeftButton) return;
        press_ = last_ = e->pos();
        pressed_ = true;
        hit_ = {};
        const auto frame = Frame();
        if (frame.contains(press_) && !picking_.hits.empty())
        {
            const auto p = press_ - frame.topLeft();
            hit_ = picking_.hits[(p.y() * view_.size / frame.height()) * view_.size +
                                 p.x() * view_.size / frame.width()];
            if (front_ && hit_.object >= 0 && picked) picked(hit_.object);
        }
        setCursor(Qt::ClosedHandCursor);
    }

    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!pressed_ || (!orbit_ && !picking_.holdFrame && (e->pos() - press_).manhattanLength() < 4)) return;
        if (front_)
        {
            if (hit_.object < 0 || !movePart) return;
            const bool first = !picking_.holdFrame;
            picking_.holdFrame = true;
            const auto delta = e->pos() - press_;
            const double units = hit_.unitsPerFrame / Frame().width();
            movePart(delta.x() * units, -delta.y() * units, first, e->modifiers().testFlag(Qt::ShiftModifier));
            return;
        }
        orbit_ = true;
        const auto d = e->pos() - last_;
        last_ = e->pos();
        Camera(view_.yawDegrees - d.x() * 0.6f, std::clamp(view_.pitchDegrees + d.y() * 0.6f, -85.f, 85.f));
    }

    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (!pressed_ || e->button() != Qt::LeftButton) return;
        pressed_ = false;
        setCursor(Qt::OpenHandCursor);
        if (orbit_ || picking_.holdFrame)
        {
            orbit_ = picking_.holdFrame = false;
            Invalidate();
        }
        else if (!front_ && hit_.object >= 0 && picked) picked(hit_.object);
    }
};

double Midpoint(const PictureBounds& b, int axis)
{
    return (b.low[axis] + b.high[axis]) * 0.5;
}

enum class Dock { Above, Below, Left, Right, Front, Back, Center };

void Align(AssemblyPart& part, const PictureBounds& from, const PictureBounds& to, Dock dock)
{
    for (int axis = 0; axis < 3; ++axis)
    {
        double offset = Midpoint(to, axis) - Midpoint(from, axis);
        if ((axis == 0 && dock == Dock::Right) || (axis == 1 && dock == Dock::Above) ||
            (axis == 2 && dock == Dock::Front)) offset = to.high[axis] - from.low[axis];
        if ((axis == 0 && dock == Dock::Left) || (axis == 1 && dock == Dock::Below) ||
            (axis == 2 && dock == Dock::Back)) offset = to.low[axis] - from.high[axis];
        part.transform.position[axis] += offset;
    }
}
} // namespace

struct AssemblyDialog::State
{
    DrawingAssembly draft;
    Read read;
    Apply apply;
    int current = -1;
    struct Step { std::vector<AssemblyPart> parts; int current; };
    std::vector<Step> undo, redo;
    std::map<std::string, std::shared_ptr<PictureMesh>> meshes;
    QFutureWatcher<DrawingMeshes> job;
    std::shared_ptr<std::atomic_bool> cancel;
    std::string adding;

    AssemblyPreview* preview = nullptr;
    QLineEdit* name = nullptr;
    QComboBox *models = nullptr, *reference = nullptr;
    QListWidget* list = nullptr;
    QLabel *status = nullptr, *count = nullptr, *size = nullptr;
    QPushButton *back = nullptr, *forward = nullptr, *add = nullptr, *copy = nullptr, *remove = nullptr, *save = nullptr;
    QWidget *fields = nullptr, *alignment = nullptr;
    QDoubleSpinBox* values[3][3]{};

    bool Existing() const { return !draft.rootId.empty(); }

    PictureObject Object(const AssemblyPart& part) const
    {
        return TransformedPicture(*meshes.at(part.modelId), part.transform);
    }

    PictureBounds Bounds(const AssemblyPart& part) const
    {
        return MeasurePicture(Object(part)).value();
    }

    void Remember()
    {
        if (undo.size() == 100) undo.erase(undo.begin());
        undo.push_back({draft.parts, current});
        redo.clear();
    }

    void Restore(std::vector<Step>& from, std::vector<Step>& to)
    {
        if (cancel || from.empty()) return;
        to.push_back({std::move(draft.parts), current});
        draft.parts = std::move(from.back().parts);
        current = from.back().current;
        from.pop_back();
        Refresh();
    }

    bool Ready() const
    {
        return !cancel && std::all_of(draft.parts.begin(), draft.parts.end(),
            [this](const auto& p) { return meshes.contains(p.modelId); });
    }

    void UpdateSave()
    {
        save->setEnabled(Ready() && draft.parts.size() >= 2 && !name->text().trimmed().isEmpty());
    }

    void Refresh(int relativeTo = -1)
    {
        const bool ready = Ready();
        const bool active = ready && current >= 0;
        const bool space = ready && draft.parts.size() < DrawingAssembly::MaxParts;
        back->setEnabled(ready && !undo.empty());
        forward->setEnabled(ready && !redo.empty());
        list->setEnabled(ready);
        add->setEnabled(space && models->count() > 0);
        models->setEnabled(space);
        copy->setEnabled(!Existing() && active && space);
        remove->setEnabled(!Existing() && active);
        fields->setEnabled(active);
        alignment->setEnabled(active && draft.parts.size() >= 2);
        UpdateSave();
        count->setText(QString("Parts  ·  %1").arg(draft.parts.size()));
        const QSignalBlocker block(list);
        while (list->count() > int(draft.parts.size())) delete list->takeItem(list->count() - 1);
        if (relativeTo < 0 && reference->currentIndex() >= 0) relativeTo = reference->currentData().toInt();
        reference->clear();
        std::vector<PictureObject> objects;
        for (int i = 0; i < int(draft.parts.size()); ++i)
        {
            const auto& part = draft.parts[i];
            auto* row = list->item(i);
            if (!row) row = new QListWidgetItem(list);
            row->setText(Text(part.name));
            row->setToolTip(Text(part.modelId));
            if (i != current) reference->addItem(Text(part.name), i);
            if (const auto mesh = meshes.find(part.modelId); mesh != meshes.end())
            {
                if (row->data(Qt::UserRole).toString() != Text(part.modelId))
                {
                    const auto& c = mesh->second->color;
                    QPixmap swatch(12, 12);
                    swatch.fill(QColor::fromRgbF(c[0], c[1], c[2]));
                    row->setIcon(QIcon(swatch));
                    row->setData(Qt::UserRole, Text(part.modelId));
                }
                objects.push_back(Object(part));
            }
        }
        list->setCurrentRow(current);
        reference->setCurrentIndex(std::max(0, reference->findData(relativeTo)));
        preview->hint = cancel ? "Preparing models..." : Existing() ? "Could not load the group." :
            "Choose a project model and click Add part.\nNew parts stack on the selected part.";
        preview->Show(std::move(objects), current);
        size->clear();
        if (active)
        {
            const auto& part = draft.parts[current];
            const auto& t = part.transform;
            const auto angles = RotationToEulerDegrees(t.rotation);
            for (int axis = 0; axis < 3; ++axis)
                for (int row = 0; row < 3; ++row)
                {
                    const QSignalBlocker stop(values[row][axis]);
                    values[row][axis]->setValue(row == 0 ? t.position[axis] :
                                                row == 1 ? angles[axis] : t.scale[axis]);
                }
            const auto box = Bounds(part);
            size->setText(QString("%1 × %2 × %3").arg(box.high[0] - box.low[0], 0, 'f', 2)
                .arg(box.high[1] - box.low[1], 0, 'f', 2).arg(box.high[2] - box.low[2], 0, 'f', 2));
        }
        status->setText(cancel ? "Preparing models..." : Existing() ?
            "Only local transforms will change. The group keeps its parts." :
            draft.parts.size() < 2 ? "Add at least two parts to create a group." :
            "The group will be added to the active scene. Each part stays editable.");
    }

    void Add(AssemblyPart part)
    {
        Remember();
        const auto base = Title(part.modelId);
        part.name = base;
        for (int n = 2; std::any_of(draft.parts.begin(), draft.parts.end(),
             [&](const auto& p) { return p.name == part.name; }); ++n) part.name = base + " " + std::to_string(n);
        const auto referenceRow = current;
        const auto box = Bounds(part);
        if (current >= 0) Align(part, box, Bounds(draft.parts[current]), Dock::Above);
        else Align(part, box, PictureBounds{}, Dock::Above);
        draft.parts.push_back(std::move(part));
        current = int(draft.parts.size()) - 1;
        Refresh(referenceRow);
    }

    void Build(std::map<std::string, std::string> sources)
    {
        cancel = std::make_shared<std::atomic_bool>(false);
        Refresh();
        job.setFuture(QtConcurrent::run(CompileDrawingMeshes, std::move(sources), cancel));
    }

    void Request()
    {
        const auto id = models->currentData().toString().toStdString();
        if (meshes.contains(id)) { Add({{}, id, {}, {}}); return; }
        const auto source = read(id);
        if (source.empty()) { status->setText("This model is unavailable. Choose a Canvas drawing or solid."); return; }
        adding = id;
        draft.sources[id] = source;
        Build({{id, source}});
    }

    void Finished()
    {
        cancel.reset();
        auto result = job.result();
        const auto id = std::exchange(adding, {});
        if (!result.error.isEmpty() || result.meshes.empty())
        {
            if (!id.empty()) draft.sources.erase(id);
            Refresh();
            status->setText(result.error.isEmpty() ? "Could not build the preview." : result.error);
            return;
        }
        meshes.merge(result.meshes);
        if (!id.empty()) Add({{}, id, {}, {}});
        else Refresh();
    }

    void Change(int row, int axis, double value)
    {
        if (current < 0 || !fields->isEnabled()) return;
        Remember();
        auto& part = draft.parts[current];
        auto& t = part.transform;
        const auto old = Bounds(part);
        if (row == 0) t.position[axis] = value;
        else
        {
            if (row == 1)
            {
                auto angles = RotationToEulerDegrees(t.rotation);
                angles[axis] = value;
                t.rotation = EulerDegreesToRotation(angles);
            }
            else t.scale[axis] = value;
            // Profiles may have an off-centre pivot. Keep the visible centre fixed.
            Align(part, Bounds(part), old, Dock::Center);
        }
        Refresh();
    }
};

AssemblyDialog::AssemblyDialog(QWidget* parent, DrawingAssembly draft, const std::vector<std::string>& models,
                               Read read, Apply apply)
    : QDialog(parent), state_(std::make_unique<State>())
{
    auto& s = *state_;
    s.draft = std::move(draft);
    s.read = std::move(read);
    s.apply = std::move(apply);
    if (s.Existing()) s.current = 0;
    setObjectName("SagaAssemblyDialog");
    setWindowTitle("Assemble parts  |  Saga Canvas");
    resize(964, 630);

    const auto button = [this](const QString& text, const QString& id)
    {
        auto* b = new QPushButton(text, this);
        b->setObjectName("Assembly" + id);
        b->setAutoDefault(false);
        return b;
    };
    const auto section = [this](const QString& text)
    {
        auto* label = new QLabel(text, this);
        auto font = label->font();
        font.setBold(true);
        label->setFont(font);
        label->setProperty("role", "sectionTitle");
        return label;
    };
    auto* body = new QVBoxLayout(this);
    body->setContentsMargins(16, 16, 16, 16);
    body->setSpacing(12);
    auto* top = new QHBoxLayout;
    top->addWidget(section("Saga Canvas"));
    top->addSpacing(12);
    s.name = new QLineEdit(Text(s.draft.name), this);
    s.name->setObjectName("AssemblyName");
    s.name->setAccessibleName("Group name");
    s.name->setReadOnly(s.Existing());
    if (!s.Existing()) s.name->setMaxLength(64);
    top->addWidget(s.name, 1);
    top->addSpacing(12);
    top->addWidget(s.back = button("Undo", "Undo"));
    top->addWidget(s.forward = button("Redo", "Redo"));
    s.back->setShortcut(QKeySequence::Undo);
    s.forward->setShortcut(QKeySequence::Redo);
    connect(s.back, &QPushButton::clicked, this, [&s] { s.Restore(s.undo, s.redo); });
    connect(s.forward, &QPushButton::clicked, this, [&s] { s.Restore(s.redo, s.undo); });
    body->addLayout(top);

    auto* content = new QHBoxLayout;
    content->setSpacing(16);
    body->addLayout(content, 1);
    auto* left = new QVBoxLayout;
    content->addLayout(left, 1);
    s.preview = new AssemblyPreview(this);
    left->addWidget(s.preview, 1);
    auto* views = new QHBoxLayout;
    auto* guide = new QLabel("Click to select. Drag to orbit.", this);
    guide->setWordWrap(true);
    views->addWidget(guide, 1);
    auto* front = button("Front", "Front");
    auto* iso = button("3D", "ThreeD");
    views->addWidget(front);
    views->addWidget(iso);
    left->addLayout(views);
    connect(front, &QPushButton::clicked, this, [&s, guide]
    {
        s.preview->Camera(0, 0);
        guide->setText("Drag to move. Hold Shift to snap to 0.1 units.");
    });
    connect(iso, &QPushButton::clicked, this, [&s, guide]
    {
        s.preview->Camera(28, 16);
        guide->setText("Click to select. Drag to orbit.");
    });

    auto* panel = new QWidget(this);
    panel->setFixedWidth(340);
    auto* side = new QVBoxLayout(panel);
    side->setContentsMargins(0, 0, 0, 0);
    side->setSpacing(8);
    content->addWidget(panel);
    auto* choose = new QHBoxLayout;
    s.models = new QComboBox(this);
    s.models->setObjectName("AssemblyModels");
    s.models->setAccessibleName("Project models");
    s.models->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    for (const auto& id : models)
    {
        const auto title = Title(id);
        const bool ambiguous = title != id && std::find(models.begin(), models.end(), title) != models.end();
        s.models->addItem(Text(ambiguous ? id : title), Text(id));
    }
    choose->addWidget(s.models, 1);
    choose->addWidget(s.add = button("Add part", "Add"));
    side->addLayout(choose);
    s.add->setVisible(!s.Existing());
    s.models->setVisible(!s.Existing());
    auto* actions = new QHBoxLayout;
    actions->addWidget(s.count = section("Parts"), 1);
    actions->addWidget(s.copy = button("Duplicate", "Duplicate"));
    actions->addWidget(s.remove = button("Remove", "Remove"));
    s.copy->setVisible(!s.Existing());
    s.remove->setVisible(!s.Existing());
    side->addLayout(actions);
    s.list = new QListWidget(this);
    s.list->setObjectName("AssemblyParts");
    s.list->setAccessibleName("Parts");
    s.list->setMinimumHeight(84);
    s.list->setSpacing(2);
    side->addWidget(s.list, 1);
    connect(s.add, &QPushButton::clicked, this, [&s] { s.Request(); });
    connect(s.copy, &QPushButton::clicked, this, [&s] { s.Add(s.draft.parts[s.current]); });
    connect(s.remove, &QPushButton::clicked, this, [&s]
    {
        s.Remember();
        s.draft.parts.erase(s.draft.parts.begin() + s.current);
        s.current = std::min(s.current, int(s.draft.parts.size()) - 1);
        s.Refresh();
    });
    s.preview->picked = [&s](int index) { if (s.list->isEnabled()) s.list->setCurrentRow(index); };
    s.preview->movePart = [&s](double dx, double dy, bool first, bool snap)
    {
        if (s.current < 0 || !s.fields->isEnabled()) return;
        if (first) s.Remember();
        if (s.undo.empty() || s.undo.back().current != s.current) return;
        const auto& start = s.undo.back().parts[s.current].transform.position;
        auto& p = s.draft.parts[s.current].transform.position;
        const auto move = [snap](double v) { return std::clamp(snap ? std::round(v * 10) / 10 : v, -1e5, 1e5); };
        p[0] = move(start[0] + dx);
        p[1] = move(start[1] + dy);
        s.Refresh();
    };
    connect(s.list, &QListWidget::currentRowChanged, this, [&s](int index)
    {
        if (index < 0 || s.current == index) return;
        const auto previous = std::exchange(s.current, index);
        s.Refresh(previous);
    });

    auto* metrics = new QHBoxLayout;
    metrics->addWidget(section("Transform"));
    metrics->addStretch();
    metrics->addWidget(s.size = new QLabel(this));
    s.size->setObjectName("AssemblySize");
    s.size->setToolTip("Width × height × depth in group coordinates");
    side->addLayout(metrics);
    s.fields = new QWidget(this);
    auto* grid = new QGridLayout(s.fields);
    grid->setContentsMargins(0, 0, 0, 0);
    const QStringList labels{"Position", "Rotation", "Scale"};
    for (int row = 0; row < 3; ++row)
    {
        grid->addWidget(new QLabel(labels[row], s.fields), row + 1, 0);
        for (int axis = 0; axis < 3; ++axis)
        {
            const auto letter = QString("XYZ").mid(axis, 1);
            if (!row) grid->addWidget(new QLabel(letter, s.fields), 0, axis + 1, Qt::AlignCenter);
            auto* input = s.values[row][axis] = new QDoubleSpinBox(s.fields);
            input->setObjectName("Assembly" + labels[row] + letter);
            input->setAccessibleName(labels[row] + " " + letter);
            input->setButtonSymbols(QAbstractSpinBox::NoButtons);
            input->setDecimals(row == 1 ? 1 : 3);
            input->setRange(row == 2 ? 0.001 : row == 1 ? -360 : -100000,
                            row == 2 ? 1000 : row == 1 ? 360 : 100000);
            if (row == 1) input->setSuffix("°");
            input->setSingleStep(row == 1 ? 15 : 0.1);
            input->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            input->setKeyboardTracking(false);
            grid->addWidget(input, row + 1, axis + 1);
            grid->setColumnStretch(axis + 1, 1);
            connect(input, &QDoubleSpinBox::valueChanged, this, [&s, row, axis](double v) { s.Change(row, axis, v); });
        }
    }
    side->addWidget(s.fields);
    s.alignment = new QWidget(this);
    auto* snap = new QGridLayout(s.alignment);
    snap->setContentsMargins(0, 4, 0, 0);
    snap->addWidget(section("Align to"), 0, 0);
    s.reference = new QComboBox(s.alignment);
    s.reference->setAccessibleName("Reference part");
    s.reference->setObjectName("AssemblyReference");
    s.reference->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    snap->addWidget(s.reference, 0, 1, 1, 3);
    const QStringList directions{"Above", "Below", "Left", "Right", "Front", "Back", "Center"};
    for (int i = 0; i < directions.size(); ++i)
    {
        auto* b = button(directions[i], "Align" + directions[i]);
        snap->addWidget(b, 1 + i / 4, i % 4, 1, i == 6 ? 2 : 1);
        connect(b, &QPushButton::clicked, this, [&s, i]
        {
            const int at = s.reference->currentData().toInt();
            auto& part = s.draft.parts[s.current];
            s.Remember();
            Align(part, s.Bounds(part), s.Bounds(s.draft.parts[at]), Dock(i));
            s.Refresh(at);
        });
    }
    side->addWidget(s.alignment);

    auto* bottom = new QHBoxLayout;
    s.status = new QLabel(this);
    s.status->setObjectName("AssemblyStatus");
    s.status->setTextFormat(Qt::PlainText);
    s.status->setWordWrap(true);
    bottom->addWidget(s.status, 1);
    auto* close = button("Cancel", "Cancel");
    bottom->addWidget(close);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    s.save = button(s.Existing() ? "Apply changes" : "Add group to scene", "Save");
    s.save->setProperty("kind", "primary");
    bottom->addWidget(s.save);
    body->addLayout(bottom);
    connect(s.name, &QLineEdit::textChanged, this, [&s] { s.UpdateSave(); });
    connect(s.save, &QPushButton::clicked, this, [this, &s]
    {
        if (!s.Existing()) s.draft.name = s.name->text().trimmed().toStdString();
        const auto error = s.apply(s.draft);
        if (error.empty()) accept();
        else s.status->setText(Text(error));
    });
    connect(&s.job, &QFutureWatcher<DrawingMeshes>::finished, this, [&s] { s.Finished(); });
    if (s.Existing()) s.Build(s.draft.sources);
    else s.Refresh();
}

AssemblyDialog::~AssemblyDialog()
{
    if (state_->cancel) state_->cancel->store(true);
}
} // namespace SagaEditor
