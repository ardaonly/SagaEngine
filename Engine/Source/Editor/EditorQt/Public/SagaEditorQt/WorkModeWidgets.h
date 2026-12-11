// SPDX-License-Identifier: MPL-2.0
/// @file WorkModeWidgets.h
/// @brief Widgets that show the three work modes: icon, mini layout drawing
///        and the large card used on the home page.

#pragma once

#include "SagaEditor/Authoring/AuthoringMode.h"
#include "SagaEditorQt/EditorIcons.h"

#include <QWidget>

class QPushButton;

namespace SagaEditor
{

/// The Saga 16 icon of a work mode, by its icon role ("quick", "balanced",
/// "full"). Unknown roles fall back to the Quick icon.
[[nodiscard]] EditorIcon WorkModeIcon(const std::string& iconRole) noexcept;

/// The mode's layout with only the panels it shows by default.
[[nodiscard]] WorkModeLayout VisibleWorkModeLayout(const EditorWorkMode& mode);

/// A small drawing of the editor window for one layout: toolbar, scene and
/// the docked panel groups, one tick per tab.
class WorkModeLayoutPreview final : public QWidget
{
public:
    explicit WorkModeLayoutPreview(WorkModeLayout layout, QWidget* parent = nullptr);

    void SetLayout(WorkModeLayout layout);
    [[nodiscard]] const WorkModeLayout& Layout() const noexcept { return layout_; }
    [[nodiscard]] QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    WorkModeLayout layout_;
};

/// A large checkable card for one mode: icon, name, highlights and the
/// layout drawing. The tagline is its accessible description; the caller
/// shows it for the chosen card, names the card, groups it and connects it.
[[nodiscard]] QPushButton* MakeWorkModeCard(const EditorWorkMode& mode, QWidget* parent);

} // namespace SagaEditor
