// SPDX-License-Identifier: MPL-2.0
/// @file ProblemsPanel.h
/// @brief Problems panel that displays editor diagnostics from a shared service.
///
/// Qt-free header. All widget internals live in the Impl (ProblemsPanel.cpp).

#pragma once

#include "SagaEditor/Diagnostics/EditorDiagnostic.h"
#include "SagaEditor/Panels/IPanel.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace SagaEditor
{

class IEditorDiagnosticsService;

// ─── Problem Row Words ───────────────────────────────────────────────────────

/// One Problems row said for a game maker: which part of Saga it came from,
/// the problem in one line, and the file and line it points to. `details`
/// keeps everything the producer wrote (code, full message, full path) for
/// the tooltip, so nothing is lost.
struct ProblemRowText
{
    std::string part;
    std::string message;
    std::string place;
    std::string details;
};

[[nodiscard]] ProblemRowText DescribeProblemRow(const EditorDiagnostic& diagnostic);

// ─── Problems Panel ──────────────────────────────────────────────────────────

/// Shows the current editor diagnostics snapshot and lets users clear it.
class ProblemsPanel : public IPanel
{
public:
    ProblemsPanel();
    ~ProblemsPanel() override;

    [[nodiscard]] PanelId GetPanelId() const override;
    [[nodiscard]] std::string GetTitle() const override;
    [[nodiscard]] QWidget* Widget() const noexcept override;

    void OnInit() override;
    void OnShutdown() override;

    /// Attach a diagnostics service; the panel subscribes until shutdown.
    void SetDiagnosticsService(IEditorDiagnosticsService* service);

    /// Called when a problem with a place is opened (double-click or Enter).
    void SetLocationActivated(std::function<void(const EditorDiagnosticLocation&)> handler);

    /// Replace the displayed diagnostics snapshot without mutating the service.
    void SetDiagnostics(std::vector<EditorDiagnostic> diagnostics);

    /// Return the number of diagnostics currently displayed.
    [[nodiscard]] std::size_t GetDiagnosticCount() const noexcept;

    /// Clear diagnostics through the service when attached, or clear local rows.
    void Clear();

    /// Full Control shows each problem's code in its own column; the other
    /// modes keep it in the tooltip.
    void SetTechnicalDetails(bool technicalDetails);
    [[nodiscard]] bool TechnicalDetails() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace SagaEditor
