// SPDX-License-Identifier: MPL-2.0
/// @file CustomizeEditorDialog.h
/// @brief The Customize Editor window: theme, text size, spacing, how the
///        Code Box starts, technical details, panels and shortcuts.
///
/// Every choice here changes how the editor looks or what it shows. None of
/// them changes the project or the behaviour of blocks or code.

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
    static constexpr const char* kCodePage = "code";
    static constexpr const char* kPanelsPage = "panels";
    static constexpr const char* kShortcutsPage = "shortcuts";

    explicit CustomizeEditorDialog(EditorHost& host, QWidget* parent = nullptr);
    ~CustomizeEditorDialog() override;

    /// Open one page; unknown ids are ignored.
    void ShowPage(const QString& pageId);
    /// Read every value again from the host, for example after a reset.
    void Refresh();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace SagaEditor
