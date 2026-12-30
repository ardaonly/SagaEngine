// SPDX-License-Identifier: MPL-2.0
/// @file ProjectSettingsDialog.h
/// @brief The Project Settings window: the game's name and icon, the screen
///        it is made for, and the scene it starts in.
///
/// Every choice here belongs to the project and travels with it: Play and
/// exported games use them. How the editor looks is Customize Editor's.

#pragma once

#include <QDialog>

#include <memory>
#include <string>

namespace SagaEditor
{
class EditorHost;

class ProjectSettingsDialog final : public QDialog
{
public:
    /// Page ids for ShowPage.
    static constexpr const char* kGamePage = "game";
    static constexpr const char* kScreenPage = "screen";
    static constexpr const char* kStartPage = "start";

    explicit ProjectSettingsDialog(EditorHost& host, QWidget* parent = nullptr);
    ~ProjectSettingsDialog() override;

    /// Open one page; unknown ids are ignored.
    void ShowPage(const QString& pageId);
    /// Writes every page into the project. Empty when done, otherwise why not.
    [[nodiscard]] std::string Save();

    void accept() override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace SagaEditor
