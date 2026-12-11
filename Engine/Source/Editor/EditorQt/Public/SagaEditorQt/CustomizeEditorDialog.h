// SPDX-License-Identifier: MPL-2.0
/// @file CustomizeEditorDialog.h
/// @brief The Customize Editor window: theme, text size, spacing, what each
///        work mode shows, panels, shortcuts and personal layouts.
///
/// Every choice here changes how the editor looks or what it shows. None of
/// them changes the project, the behaviour of blocks or code, or the three
/// official modes themselves.

#pragma once

#include <QDialog>

#include <memory>

namespace SagaEditor
{
class EditorHost;

class CustomizeEditorDialog final : public QDialog
{
public:
    /// Page ids for ShowPage.
    static constexpr const char* kAppearancePage = "appearance";
    static constexpr const char* kWorkModesPage = "modes";
    static constexpr const char* kPanelsPage = "panels";
    static constexpr const char* kShortcutsPage = "shortcuts";
    static constexpr const char* kLayoutsPage = "layouts";

    explicit CustomizeEditorDialog(EditorHost& host, QWidget* parent = nullptr);
    ~CustomizeEditorDialog() override;

    /// Open one page; unknown ids are ignored.
    void ShowPage(const QString& pageId);
    /// Read every value again from the host, for example after a mode switch.
    void Refresh();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace SagaEditor
