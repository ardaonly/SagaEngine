// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/Panels/IPanel.h"

#include <functional>
#include <memory>
#include <string>

namespace SagaEditor
{
class CommandDispatcher;
class PackageStateCatalog;
class ProjectReadinessSession;
class PackageModuleWorkflow;
class PackageWorkflowController;
struct PackageTransactionReview;

class PackagesPanel final : public IPanel
{
public:
    PackagesPanel();
    ~PackagesPanel() override;
    [[nodiscard]] PanelId GetPanelId() const override;
    [[nodiscard]] std::string GetTitle() const override;
    [[nodiscard]] QWidget* Widget() const noexcept override;
    void OnInit() override;
    void OnShutdown() override;
    void SetCatalog(PackageStateCatalog* catalog) noexcept;
    void SetReadiness(ProjectReadinessSession* readiness) noexcept;
    void SetWorkflow(PackageModuleWorkflow* workflow) noexcept;
    void SetController(PackageWorkflowController* controller) noexcept;
    void SetCommandDispatcher(CommandDispatcher* dispatcher) noexcept;
    void OpenOrRefresh();
    /// True while a package operation it started still runs.
    [[nodiscard]] bool Busy() const;
    void EnableSelected();
    void DisableSelected();
    void RetryRefresh();
    void InspectRecovery();
    void Undo();
    void Redo();
    void Refresh();
    /// Opens a project script at a one-based line, for a removal's references.
    void SetOpenSourceHandler(std::function<void(const std::string& path, int line)> open);
    /// Shows why a removal was blocked beside the package: each script that
    /// still uses it, where, and Keep package. A blocked review from the
    /// workflow lands here too.
    void ShowRemovalReview(const PackageTransactionReview& review);
    /// Technical details add the technical table and transaction history
    /// actions below the searchable catalog.
    void SetTechnicalDetails(bool technicalDetails);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
