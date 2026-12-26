// SPDX-License-Identifier: MPL-2.0
/// @file PanelStage.h
/// @brief Gives a docked panel more room for a while: over the whole editor
///        window, or full screen, and back to its zone with Esc.
///        Presentation only; nothing here changes a project.

#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <functional>

class QDockWidget;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QVBoxLayout;

namespace SagaEditor
{

/// Moves a panel's content between its dock, the editor window and the
/// screen. The content stays one widget, so what is typed, selected or
/// scrolled stays as it was.
class PanelStage final : public QObject
{
public:
    enum class Mode
    {
        Docked,     ///< In its zone, as the layout placed it.
        Expanded,   ///< Over the editor window, under its header and above its status line.
        FullScreen, ///< In a window of its own that fills the screen.
    };

    /// `holder` is what the dock shows and keeps `content` in its layout
    /// while docked; while the content is away the holder shows a line
    /// that brings it back. `name` names the panel in that line.
    PanelStage(QWidget* holder, QVBoxLayout* holderLayout, QWidget* content, const QString& name);
    ~PanelStage() override;

    [[nodiscard]] Mode CurrentMode() const noexcept { return mode_; }
    /// Shows the content in `mode`. Expanded needs an editor window to
    /// cover; without one (a panel shown on its own) it does nothing.
    void Show(Mode mode);
    /// `mode`, or back to the dock when the content is already there.
    void Toggle(Mode mode);

    /// Called after every change of mode.
    std::function<void(Mode)> onChanged;
    /// Adds the panel's own buttons to the bar over it while it is away,
    /// between the file's name and the way out. Called each time the bar
    /// is made, with the bar and its row.
    std::function<void(QWidget* bar, QHBoxLayout* row)> addBarTools;
    /// Esc goes to the content first when this says the focused widget has
    /// a use for it (clearing a filter, dropping a selection).
    std::function<bool(QWidget* focus)> keepsEscape;

    /// What the panel shows, such as the open file, named in the bar over
    /// the content while it is away.
    void SetDetail(const QString& detail);

    /// The window or overlay the content is in while it is away, for tests.
    [[nodiscard]] QWidget* Stage() const noexcept { return stage_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void ReturnToDock();
    void PlaceOverlay();
    [[nodiscard]] QWidget* MakeHeader(QWidget* stage, Mode mode);
    void ShowDetail();
    [[nodiscard]] QWidget* EditorWindow() const;
    [[nodiscard]] bool EscapeIsOurs() const;

    QWidget* holder_ = nullptr;
    QVBoxLayout* holderLayout_ = nullptr;
    QWidget* content_ = nullptr;
    int contentIndex_ = 0;
    QWidget* placeholder_ = nullptr;
    QLabel* placeholderText_ = nullptr;
    QString name_;
    QString detail_;
    QPointer<QLabel> stageDetail_;
    Mode mode_ = Mode::Docked;
    QPointer<QWidget> stage_;
    QPointer<QWidget> coveredWindow_;
    QPointer<QWidget> focusBefore_;
    bool swallowEscape_ = false;
};

/// A thin strip on the edge of a panel that sits under the scene: dragging
/// it makes the panel's zone taller or shorter, double-clicking it calls
/// `onDoubleClick`. It hides itself when the panel floats or sits at a
/// side, where the zone's own edge does the job.
class PanelResizeGrip final : public QWidget
{
public:
    explicit PanelResizeGrip(QWidget* parent);

    std::function<void()> onDoubleClick;
    /// The zone height the last drag asked for, for tests.
    [[nodiscard]] int RequestedHeight() const noexcept { return requested_; }
    /// Resizes the zone as a drag of `deltaUp` pixels would.
    void DragBy(int deltaUp);

    [[nodiscard]] QSize sizeHint() const override;

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    [[nodiscard]] QDockWidget* Dock() const;
    void Follow();
    void Refresh();

    QPointer<QDockWidget> followed_;
    int pressY_ = 0;
    int startHeight_ = 0;
    bool dragging_ = false;
    int requested_ = 0;
};

} // namespace SagaEditor
