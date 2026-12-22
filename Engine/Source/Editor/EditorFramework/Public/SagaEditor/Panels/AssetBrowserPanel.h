// SPDX-License-Identifier: MPL-2.0
/// @file AssetBrowserPanel.h
/// @brief Asset browser panel — directory tree + asset grid.
///
/// Qt-free header. All widget internals live in the Impl (AssetBrowserPanel.cpp).

#pragma once

#include "SagaEditor/Panels/IPanel.h"
#include <functional>
#include <memory>
#include <string>

namespace SagaEditor
{
class CSharpSourceDocument;
class EditorDocumentWorkspace;

// ─── Asset Browser Panel ──────────────────────────────────────────────────────

/// The project's files as the creator knows them: Scenes, Scripts,
/// Controls, Assets and Packages, and the project file, with Find files.
/// Opening a scene shows it, a script opens in the Code Box, Packages opens
/// the Packages panel.
class AssetBrowserPanel : public IPanel
{
public:
    AssetBrowserPanel();
    ~AssetBrowserPanel() override;

    // ─── IPanel ───────────────────────────────────────────────────────────────
    [[nodiscard]] PanelId     GetPanelId()      const override;
    [[nodiscard]] std::string GetTitle()        const override;
    [[nodiscard]] QWidget*    Widget() const noexcept override;

    void OnInit()     override;
    void OnShutdown() override;

    // ─── Configuration ────────────────────────────────────────────────────────
    /// Point the browser at the project workspace root.
    void SetWorkspaceRoot(const std::string& path);
    void SetDocumentWorkspace(EditorDocumentWorkspace* workspace);
    void SetOpenSceneHandler(std::function<void(const std::string&)> handler);
    void SetOpenScriptHandler(std::function<void(CSharpSourceDocument&)> handler);
    void SetOpenPackagesHandler(std::function<void()> handler);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace SagaEditor
