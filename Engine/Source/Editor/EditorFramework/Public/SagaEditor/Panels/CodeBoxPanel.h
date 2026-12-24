// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/Panels/IPanel.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace SagaEditor
{
class CommandDispatcher;
class EditorDocumentWorkspace;
class UndoRedoStack;
class ScriptAnalysisCoordinator;
class ScriptProjectionSession;
class SagaScriptLanguageServiceSession;
class CSharpSourceDocument;

/// Editor-owned seam for intentional source-buffer replacement.
class IScriptSourceMutationPort
{
public:
    virtual ~IScriptSourceMutationPort() = default;
    [[nodiscard]] virtual bool ReplaceText(CSharpSourceDocument& document,
        UndoRedoStack& journal, std::string text) = 0;
};

class CodeBoxPanel final : public IPanel
{
public:
    CodeBoxPanel();
    ~CodeBoxPanel() override;
    [[nodiscard]] PanelId GetPanelId() const override;
    [[nodiscard]] std::string GetTitle() const override;
    [[nodiscard]] QWidget* Widget() const noexcept override;
    void OnInit() override;
    void OnShutdown() override;

    void SetDocumentWorkspace(EditorDocumentWorkspace* workspace);
    void SetUndoRedoStack(UndoRedoStack* journal) noexcept;
    void SetCommandDispatcher(CommandDispatcher* dispatcher) noexcept;
    void SetAnalysisCoordinator(ScriptAnalysisCoordinator* coordinator) noexcept;
    void SetProjectionSession(ScriptProjectionSession* session) noexcept;
    void SetLanguageServiceSession(SagaScriptLanguageServiceSession* session) noexcept;
    void SetScriptSourceMutationPort(IScriptSourceMutationPort* port) noexcept;
    /// Shows one of the workspace's scripts in the editor.
    void OpenScript(const CSharpSourceDocument& document);
    /// Shows a line (1-based) of the open script: its block on the Blocks
    /// tab, otherwise the line in the C# editor.
    void RevealLine(std::uint32_t line);
    void Analyze();
    void CancelAnalysis();
    void RequestDefinition();
    void RequestReferences();
    void RequestSymbols();
    /// Puts the caret on the declaration of `symbol` in the open script and
    /// asks the code help where it is used. False, with a word on the strip,
    /// while the code help is not ready.
    bool FindReferences(const std::string& symbol);
    /// Presentation of the active work mode. view is "blocks", "split" or
    /// "code"; blockDepth is "high", "mixed" or "low"; technicalDetails shows
    /// the advanced C# tool buttons. None of these change the script.
    void SetWorkModePresentation(const std::string& view,
                                 const std::string& blockDepth,
                                 bool technicalDetails);
    /// Called with true when the Code Box comes into view and false when it
    /// goes, as its dock opens and closes.
    void SetOnShownChanged(std::function<void(bool shown)> changed);
    /// Shows the open script as "blocks" or "code" (its C#), as when the
    /// creator presses that view on the strip.
    void ChooseView(const std::string& view);
    /// Called with "high", "mixed" or "low" when the creator picks a block
    /// level on the Code Box; the shell keeps it as this mode's choice.
    void SetOnBlockDepthChosen(std::function<void(const std::string&)> chosen);
    /// How blocks are drawn: "" follows the editor theme, or "swiss",
    /// "code" or "puzzle".
    void SetBlockLook(const std::string& look);
    /// Quick's Blocks page: a header names the object, with Back to scene,
    /// Settings, Blocks and View related code; the palette lists its
    /// categories beside the blocks. Back to scene and Settings call
    /// `backToScene`.
    void PresentAsPage(const std::string& objectName, std::function<void()> backToScene);
    /// Back to the Code Box's own strip, as a panel under the scene.
    void PresentInDock();
    [[nodiscard]] bool PresentedAsPage() const noexcept;
    /// Where the creator is in the code while the Code Box has the keyboard:
    /// "Door.cs / OnUpdate / Line 7" for a chosen block, "Door.cs / Line 12"
    /// in the C#. Empty otherwise.
    [[nodiscard]] std::string CodePlace() const;
    /// Opens the packages from "Add package" under the page's palette.
    void SetOpenPackages(std::function<void()> open);
    /// What the blocks' "+ New script" does: gives the selected object
    /// another script and opens it. Returns why it could not, or empty.
    void SetOnNewScript(std::function<std::string()> newScript);
    /// The scripts the selected object runs, listed above its blocks so
    /// a click opens another one. Empty hides the list.
    void SetObjectScripts(std::vector<CSharpSourceDocument*> scripts);
    /// Whether a chosen turn, distance or time in Quick's blocks opens its panel.
    void SetBlockValuePanel(bool shown);
    /// The open scene is 2D: a turn is drawn as on the screen, not from above.
    void SetSceneTwoDimensional(bool twoDimensional);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
