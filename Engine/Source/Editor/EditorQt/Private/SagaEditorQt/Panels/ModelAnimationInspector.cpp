// SPDX-License-Identifier: MPL-2.0
#include "ModelAnimationInspector.h"

#include "SagaEditor/Panels/InspectorPanel.h"
#include "SagaEditor/Viewport/ViewportCamera.h"
#include "SagaEditorQt/EditorStyle.h"
#include "SagaEngine/Animation/PoseEvaluator.h"

#include <QComboBox>
#include <QElapsedTimer>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace SagaEditor
{
namespace
{
using namespace SagaEngine::Animation;

class SkeletonView final : public QWidget
{
public:
    explicit SkeletonView(QWidget* parent) : QWidget(parent)
    {
        setObjectName(QStringLiteral("SagaInspectorSkeleton"));
        setAccessibleName(tr("Skeleton preview"));
        setFixedHeight(148);
        camera_.Rotate(-0.5, -0.2);
    }

    bool Prepare(const AnimationClip& clip, const std::optional<Skeleton>& skeleton)
    {
        if (!skeleton || skeleton->joints.size() < 2 || skeleton->joints.size() > kMaxBones ||
            clip.channels.empty() || !std::isfinite(clip.duration) || clip.duration <= 0) return false;
        for (const auto& channel : clip.channels)
            if (channel.jointIndex >= skeleton->joints.size() ||
                (channel.target == ChannelTarget::Rotation ? channel.quatKeys.empty() : channel.vec3Keys.empty()))
                return false;

        // Identity inverse binds let EvaluatePose return model-space joint
        // matrices directly. Never change the shared model's skin palette.
        rig_ = *skeleton;
        bool hasBone = false;
        for (std::size_t i = 0; i < rig_.joints.size(); ++i)
        {
            auto& joint = rig_.joints[i];
            if (joint.parent != kNoParent)
            {
                if (joint.parent >= i) return false;
                hasBone = true;
            }
            joint.inverseBindMatrix = SagaEngine::Math::Mat4::Identity();
        }
        if (!hasBone) return false;

        // Frame the motion once so a crouch or a moving root stays visible.
        QPolygonF samples;
        for (int i = 0; i <= 8; ++i)
        {
            if (!Project({&clip, clip.duration * (i / 8.0f)})) return false;
            samples += points_;
        }
        bounds_ = samples.boundingRect();
        return bounds_.width() > 0 || bounds_.height() > 0;
    }

    bool Project(const AnimationState& state)
    {
        EvaluatePose(rig_, state, pose_);
        const auto right = camera_.GetRight();
        const auto up = camera_.GetUp();
        points_.clear();
        for (const auto& matrix : pose_.skinMatrices)
        {
            const auto p = matrix.TransformPoint({});
            const QPointF point(p.Dot(right), -p.Dot(up));
            if (!std::isfinite(point.x()) || !std::isfinite(point.y())) return false;
            points_ << point;
        }
        update();
        return true;
    }

private:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.fillRect(rect(), palette().base());
        const double scale = std::min((width() - 24) / std::max(bounds_.width(), 1e-6),
                                      (height() - 24) / std::max(bounds_.height(), 1e-6));
        const auto position = [&](qsizetype i)
        {
            return QPointF(rect().center()) + (points_[i] - bounds_.center()) * scale;
        };
        painter.setPen(QPen(palette().text(), 2));
        for (qsizetype i = 0; i < points_.size(); ++i)
        {
            const auto parent = rig_.joints[i].parent;
            if (parent != kNoParent) painter.drawLine(position(parent), position(i));
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(palette().link());
        for (qsizetype i = 0; i < points_.size(); ++i)
            painter.drawEllipse(position(i), 2.5, 2.5);
    }

    ViewportCamera camera_;
    Skeleton rig_;
    PoseBuffer pose_;
    QPolygonF points_;
    QRectF bounds_;
};

class ClipPreview final : public QWidget
{
public:
    explicit ClipPreview(QWidget* parent) : QWidget(parent)
    {
        auto* column = new QVBoxLayout(this);
        column->setContentsMargins(0, 0, 0, 0);
        info_->setObjectName(QStringLiteral("SagaInspectorClipInfo"));
        info_->setWordWrap(true);
        SetStyleRole(info_, "muted");
        column->addWidget(info_);
        column->addWidget(view_);
        auto* controls = new QHBoxLayout();
        play_->setObjectName(QStringLiteral("SagaInspectorClipPlay"));
        play_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        SetButtonKind(play_, "inspectorAdd");
        controls->addWidget(play_);
        time_->setObjectName(QStringLiteral("SagaInspectorClipTime"));
        time_->setAccessibleName(tr("Preview time"));
        time_->setRange(0, 1000);
        controls->addWidget(time_, 1);
        column->addLayout(controls);

        connect(play_, &QToolButton::clicked, this, [this]
        {
            if (state_.time >= state_.clip->duration) state_.time = 0;
            SetPlaying(!state_.playing);
            ShowPose();
        });
        connect(time_, &QSlider::valueChanged, this, [this](int value)
        {
            SetPlaying(false);
            state_.time = state_.clip->duration * (float(value) / time_->maximum());
            ShowPose();
        });
        connect(&timer_, &QTimer::timeout, this, [this]
        {
            state_.Tick(clock_.restart() / 1000.0f);
            if (!state_.playing) SetPlaying(false);
            ShowPose();
        });
    }

    void Select(const AnimationClip& clip, const std::optional<Skeleton>& rig)
    {
        SetPlaying(false);
        state_ = {&clip};
        if (view_->Prepare(clip, rig)) ShowPose();
        else Unavailable();
    }

private:
    void hideEvent(QHideEvent*) override { SetPlaying(false); }

    void changeEvent(QEvent* event) override
    {
        QWidget::changeEvent(event);
        if (event->type() == QEvent::PaletteChange)
            play_->setIcon(MakeEditorIcon(state_.playing ? EditorIcon::Pause : EditorIcon::Play));
    }

    void Unavailable()
    {
        SetPlaying(false);
        view_->hide();
        play_->hide();
        time_->hide();
        const auto& clip = *state_.clip;
        const auto duration = std::isfinite(clip.duration) && clip.duration > 0 ?
            tr("%1 s · ").arg(clip.duration, 0, 'f', 2) : QString{};
        info_->setText(duration + tr("Skeleton preview unavailable."));
    }

    void SetPlaying(bool playing)
    {
        state_.playing = playing;
        if (playing)
        {
            clock_.start();
            timer_.start(33);
        }
        else timer_.stop();
        play_->setText(playing ? tr("Pause") : tr("Play"));
        play_->setIcon(MakeEditorIcon(playing ? EditorIcon::Pause : EditorIcon::Play));
    }

    void ShowPose()
    {
        if (!view_->Project(state_)) return Unavailable();
        view_->show();
        play_->show();
        time_->show();
        const auto& clip = *state_.clip;
        const QSignalBlocker block(time_);
        time_->setValue(qRound((state_.time / clip.duration) * time_->maximum()));
        info_->setText(tr("Skeleton · %1 / %2 s · %3").arg(state_.time, 0, 'f', 2)
            .arg(clip.duration, 0, 'f', 2).arg(clip.looping ? tr("Loop") : tr("Once")));
    }

    QLabel* info_ = new QLabel(this);
    SkeletonView* view_ = new SkeletonView(this);
    QToolButton* play_ = new QToolButton(this);
    QSlider* time_ = new QSlider(Qt::Horizontal, this);
    AnimationState state_;
    QElapsedTimer clock_;
    QTimer timer_;
};
} // namespace

ModelAnimationInspector::ModelAnimationInspector(std::shared_ptr<const ModelAnimationClips> clips, QWidget* parent)
    : QWidget(parent), source(std::move(clips))
{
    setObjectName(QStringLiteral("SagaInspectorModelAnimations"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 4);
    auto* title = new QLabel(tr("Animation clips"), this);
    SetStyleRole(title, "inspectorSection");
    layout->addWidget(title);
    if (!source || source->clips.empty())
    {
        auto* note = new QLabel(source ? tr("This model has no animation clips.") :
            tr("Animation data is unavailable for this GLB."), this);
        note->setObjectName(QStringLiteral("SagaInspectorClipInfo"));
        note->setWordWrap(true);
        SetStyleRole(note, "muted");
        layout->addWidget(note);
        return;
    }

    title->setText(tr("Animation clips (%1)").arg(source->clips.size()));
    picker_ = new QComboBox(this);
    picker_->setObjectName(QStringLiteral("SagaInspectorClip"));
    picker_->setAccessibleName(title->text());
    picker_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    title->setBuddy(picker_);
    for (const auto& clip : source->clips)
    {
        const auto name = QString::fromStdString(clip.name).trimmed();
        picker_->addItem(tr("%1. %2").arg(picker_->count() + 1).arg(name.isEmpty() ? tr("Unnamed clip") : name));
    }
    layout->addWidget(picker_);
    auto* preview = new ClipPreview(this);
    layout->addWidget(preview);
    const auto select = [this, preview](int index)
    {
        preview->setVisible(index >= 0);
        if (index < 0) return;
        picker_->setToolTip(QStringLiteral("<qt>%1</qt>").arg(picker_->currentText().toHtmlEscaped()));
        preview->Select(source->clips[index], source->skeleton);
    };
    connect(picker_, &QComboBox::currentIndexChanged, this, select);
    select(0);
}

std::optional<std::size_t> ModelAnimationInspector::SelectedClip() const
{
    if (!picker_ || picker_->currentIndex() < 0) return {};
    return static_cast<std::size_t>(picker_->currentIndex());
}
} // namespace SagaEditor
