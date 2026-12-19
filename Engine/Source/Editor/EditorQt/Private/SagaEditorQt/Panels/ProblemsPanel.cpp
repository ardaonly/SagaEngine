// SPDX-License-Identifier: MPL-2.0
/// @file ProblemsPanel.cpp
/// @brief Qt backend implementation for the editor Problems panel.

#include "SagaEditor/Panels/ProblemsPanel.h"
#include "SagaEditor/Diagnostics/IEditorDiagnosticsService.h"

#include <QBrush>
#include <QColor>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QString>
#include <QThread>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWidget>

#include <cctype>
#include <filesystem>
#include <memory>
#include <string_view>
#include <utility>

namespace SagaEditor
{

namespace
{

[[nodiscard]] QString SeverityText(EditorDiagnosticSeverity severity)
{
    switch (severity)
    {
        case EditorDiagnosticSeverity::Error: return QStringLiteral("Error");
        case EditorDiagnosticSeverity::Warning: return QStringLiteral("Warning");
        case EditorDiagnosticSeverity::Info: return QStringLiteral("Note");
    }

    return QStringLiteral("Info");
}

[[nodiscard]] QColor SeverityColor(EditorDiagnosticSeverity severity)
{
    switch (severity)
    {
        case EditorDiagnosticSeverity::Error: return QColor(198, 72, 77);
        case EditorDiagnosticSeverity::Warning: return QColor(196, 143, 50);
        case EditorDiagnosticSeverity::Info: return QColor(83, 139, 214);
    }

    return QColor(83, 139, 214);
}

[[nodiscard]] std::string Trim(std::string_view text)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
        text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
        text.remove_suffix(1);
    return std::string(text);
}

/// "Package.Lock.GraphMismatch" or "CS0246": a code a producer put in front
/// of its message. Plain words such as "Note" are not codes.
[[nodiscard]] bool LooksLikeCode(std::string_view token)
{
    if (token.empty()) return false;
    bool dot = false;
    for (const char c : token)
    {
        if (c == '.') dot = true;
        else if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-')
            return false;
    }
    if (dot) return std::isalpha(static_cast<unsigned char>(token.front())) != 0;
    std::size_t letters = 0;
    while (letters < token.size() && std::isupper(static_cast<unsigned char>(token[letters])))
        ++letters;
    if (letters < 2 || letters == token.size()) return false;
    for (std::size_t i = letters; i < token.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(token[i]))) return false;
    return true;
}

/// The first line of the message without the codes, severities and file
/// paths tools put around it.
[[nodiscard]] std::string CleanMessage(const std::string& raw)
{
    std::string_view rest(raw);
    std::string line;
    while (line.empty() && !rest.empty())
    {
        const auto end = rest.find('\n');
        line = Trim(rest.substr(0, end));
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
    }
    for (bool stripped = true; stripped;)
    {
        stripped = false;
        for (const std::string_view word : {"Error ", "Warning ", "Info "})
            if (line.rfind(word, 0) == 0)
            {
                const auto colon = line.find(": ", word.size());
                if (colon != std::string::npos &&
                    LooksLikeCode(std::string_view(line).substr(word.size(), colon - word.size())))
                {
                    line = Trim(std::string_view(line).substr(colon + 2));
                    stripped = true;
                }
            }
        const auto colon = line.find(": ");
        if (colon != std::string::npos && LooksLikeCode(std::string_view(line).substr(0, colon)))
        {
            line = Trim(std::string_view(line).substr(colon + 2));
            stripped = true;
        }
    }
    if (!line.empty() && line.back() == ']')
    {
        const auto open = line.rfind(" [");
        if (open != std::string::npos)
        {
            const auto inside = std::string_view(line).substr(open + 2, line.size() - open - 3);
            if (inside.find('/') != std::string_view::npos || inside.find('\\') != std::string_view::npos)
                line = Trim(std::string_view(line).substr(0, open));
        }
    }
    return line.empty() ? Trim(raw) : line;
}

/// "script:Scripts/Door.cs" or "res://Scripts/Door.cs" without the scheme;
/// a Windows drive such as "C:" is a path, not a scheme.
[[nodiscard]] std::string ResourcePath(const std::string& resource)
{
    if (const auto at = resource.find("://"); at != std::string::npos)
        return resource.substr(at + 3);
    const auto colon = resource.find(':');
    if (colon == std::string::npos || colon < 2) return resource;
    for (std::size_t i = 0; i < colon; ++i)
        if (!std::isalpha(static_cast<unsigned char>(resource[i]))) return resource;
    return resource.substr(colon + 1);
}

[[nodiscard]] std::string PartName(const std::string& source)
{
    if (source == "editor.language-service") return "Code";
    if (source == "play") return "Play";
    if (source == "export") return "Export";
    if (source.rfind("editor.packages", 0) == 0) return "Packages";
    if (source == "editor.customization.workspace") return "Layout";
    if (source == "editor.customization.shortcuts") return "Shortcuts";
    if (source.rfind("editor.composition", 0) == 0) return "Editor setup";
    if (source.rfind("editor.extension", 0) == 0) return "Extensions";
    if (source == "asset-import") return "Assets";
    std::string part = source.substr(source.rfind('.') == std::string::npos ? 0 : source.rfind('.') + 1);
    for (char& c : part)
        if (c == '-' || c == '_') c = ' ';
    if (!part.empty()) part[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(part[0])));
    return part.empty() ? "Saga" : part;
}

} // namespace

ProblemRowText DescribeProblemRow(const EditorDiagnostic& diagnostic)
{
    ProblemRowText row;
    row.part = PartName(diagnostic.source);
    row.message = diagnostic.code == "Customization.NoCompositionSnapshot"
        ? "Layout and shortcut changes are off because Saga's editor setup did not load."
        : CleanMessage(diagnostic.message);
    const auto& location = diagnostic.location;
    if (!location.resource.empty())
    {
        const auto name = std::filesystem::path(ResourcePath(location.resource)).filename().string();
        row.place = name.empty() ? location.resource : name;
        if (location.line > 0) row.place += " line " + std::to_string(location.line);
    }
    row.details = Trim(diagnostic.message);
    if (!diagnostic.code.empty()) row.details += "\n\nCode: " + diagnostic.code;
    if (!location.resource.empty())
    {
        row.details += (diagnostic.code.empty() ? "\n\n" : "\n") + std::string("File: ") +
            location.resource;
        if (location.line > 0)
            row.details += ":" + std::to_string(location.line) +
                (location.column > 0 ? ":" + std::to_string(location.column) : std::string{});
    }
    if (diagnostic.publishBlocking) row.details += "\nThis stops Play and Export until it is fixed.";
    return row;
}

// ─── Qt Widget Implementation ────────────────────────────────────────────────

struct ProblemsPanel::Impl
{
    QWidget* widget = nullptr;
    QLabel* summaryLabel = nullptr;
    QTreeWidget* tree = nullptr;
    QPushButton* clearButton = nullptr;
    IEditorDiagnosticsService* service = nullptr;
    EditorDiagnosticsSubscription subscription =
        kInvalidEditorDiagnosticsSubscription;
    std::vector<EditorDiagnostic> diagnostics;
    std::function<void(const EditorDiagnosticLocation&)> locationActivated;
    bool technicalDetails = false;
    // Cleared when the panel goes away, so a change still on its way to
    // the screen does not reach a panel that no longer exists.
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);

    Impl()
    {
        widget = new QWidget();
        auto* layout = new QVBoxLayout(widget);
        layout->setContentsMargins(4, 4, 4, 4);
        layout->setSpacing(4);

        auto* header = new QHBoxLayout();
        summaryLabel = new QLabel("0 problems", widget);
        clearButton = new QPushButton("Clear", widget);
        header->addWidget(summaryLabel);
        header->addStretch();
        header->addWidget(clearButton);
        layout->addLayout(header);

        tree = new QTreeWidget(widget);
        tree->setColumnCount(5);
        tree->setObjectName(QStringLiteral("SagaProblemsList"));
        tree->setHeaderLabels({
            QStringLiteral("Type"),
            QStringLiteral("Problem"),
            QStringLiteral("Part"),
            QStringLiteral("Place"),
            QStringLiteral("Code"),
        });
        tree->setRootIsDecorated(false);
        tree->setUniformRowHeights(true);
        tree->setAlternatingRowColors(true);
        // The problem gets the room; the code column waits for Full Control.
        tree->header()->setStretchLastSection(false);
        tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        tree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
        tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
        tree->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
        tree->header()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
        tree->setColumnHidden(4, true);
        layout->addWidget(tree);

        tree->setToolTip(QStringLiteral("Double-click a problem to go to its line"));
        QObject::connect(tree, &QTreeWidget::itemActivated,
            [this](QTreeWidgetItem* item, int)
            {
                const auto index = tree->indexOfTopLevelItem(item);
                if (index < 0 || static_cast<std::size_t>(index) >= diagnostics.size() || !locationActivated)
                    return;
                const auto& location = diagnostics[static_cast<std::size_t>(index)].location;
                if (!location.resource.empty()) locationActivated(location);
            });
        QObject::connect(clearButton, &QPushButton::clicked,
            [this]()
            {
                if (service)
                    (void)service->Clear();
                else
                    SetDiagnostics({});
            });
    }

    ~Impl()
    {
        *alive = false;
        Disconnect();
    }

    void Connect(IEditorDiagnosticsService* nextService)
    {
        Disconnect();
        service = nextService;
        if (!service)
        {
            SetDiagnostics({});
            return;
        }

        // The C# language service reports from its own thread. Qt widgets
        // may only change on the thread that owns them: rows rebuilt from
        // another thread corrupt the list and crash Saga a moment later.
        QPointer<QWidget> target = widget;
        subscription = service->Subscribe(
            [this, target, flag = alive](const std::vector<EditorDiagnostic>& snapshot)
            {
                if (!target || !*flag) return;
                if (QThread::currentThread() == target->thread())
                {
                    SetDiagnostics(snapshot);
                    return;
                }
                QMetaObject::invokeMethod(target, [this, target, flag, snapshot]
                {
                    if (target && *flag) SetDiagnostics(snapshot);
                }, Qt::QueuedConnection);
            });
    }

    void Disconnect()
    {
        if (service && subscription != kInvalidEditorDiagnosticsSubscription)
        {
            (void)service->Unsubscribe(subscription);
        }

        subscription = kInvalidEditorDiagnosticsSubscription;
        service = nullptr;
    }

    void SetDiagnostics(std::vector<EditorDiagnostic> nextDiagnostics)
    {
        diagnostics = std::move(nextDiagnostics);
        RebuildRows();
    }

    static QString Count(std::size_t count, const char* one, const char* many)
    {
        return QString::number(static_cast<qulonglong>(count)) + QLatin1Char(' ') +
            QString::fromLatin1(count == 1 ? one : many);
    }

    static QString SummaryText(std::size_t total, std::size_t errors, std::size_t warnings)
    {
        if (total == 0) return QStringLiteral("No problems");
        if (errors == 0 && warnings == 0) return Count(total, "note", "notes");
        QString text = Count(errors, "error", "errors");
        if (warnings > 0) text += QStringLiteral(", ") + Count(warnings, "warning", "warnings");
        const std::size_t notes = total - errors - warnings;
        if (notes > 0) text += QStringLiteral(", ") + Count(notes, "note", "notes");
        return text;
    }

    void RebuildRows()
    {
        tree->clear();

        std::size_t errors = 0;
        std::size_t warnings = 0;
        for (const EditorDiagnostic& diagnostic : diagnostics)
        {
            if (diagnostic.severity == EditorDiagnosticSeverity::Error)
                ++errors;
            else if (diagnostic.severity == EditorDiagnosticSeverity::Warning)
                ++warnings;

            const ProblemRowText row = DescribeProblemRow(diagnostic);
            const QString details = QString::fromStdString(row.details);
            auto* item = new QTreeWidgetItem(tree);
            item->setText(0, SeverityText(diagnostic.severity));
            item->setText(1, QString::fromStdString(row.message));
            item->setText(2, QString::fromStdString(row.part));
            item->setText(3, QString::fromStdString(row.place));
            item->setText(4, QString::fromStdString(diagnostic.code));
            item->setForeground(0, QBrush(SeverityColor(diagnostic.severity)));
            for (int column = 0; column < 5; ++column)
                item->setToolTip(column, details);
        }

        summaryLabel->setText(SummaryText(diagnostics.size(), errors, warnings));
        clearButton->setEnabled(!diagnostics.empty());
    }
};

// ─── ProblemsPanel ───────────────────────────────────────────────────────────

ProblemsPanel::ProblemsPanel()
    : m_impl(std::make_unique<Impl>())
{}

ProblemsPanel::~ProblemsPanel() = default;

PanelId ProblemsPanel::GetPanelId() const
{
    return "saga.panel.problems";
}

std::string ProblemsPanel::GetTitle() const
{
    return "Problems";
}

QWidget* ProblemsPanel::Widget() const noexcept
{
    return m_impl->widget;
}

void ProblemsPanel::OnInit()
{
    if (m_impl->service)
        m_impl->SetDiagnostics(m_impl->service->GetAll());
}

void ProblemsPanel::OnShutdown()
{
    m_impl->Disconnect();
}

void ProblemsPanel::SetDiagnosticsService(IEditorDiagnosticsService* service)
{
    m_impl->Connect(service);
}

void ProblemsPanel::SetLocationActivated(
    std::function<void(const EditorDiagnosticLocation&)> handler)
{
    m_impl->locationActivated = std::move(handler);
}

void ProblemsPanel::SetDiagnostics(std::vector<EditorDiagnostic> diagnostics)
{
    m_impl->SetDiagnostics(std::move(diagnostics));
}

std::size_t ProblemsPanel::GetDiagnosticCount() const noexcept
{
    return m_impl->diagnostics.size();
}

void ProblemsPanel::SetTechnicalDetails(bool technicalDetails)
{
    m_impl->technicalDetails = technicalDetails;
    m_impl->tree->setColumnHidden(4, !technicalDetails);
}

bool ProblemsPanel::TechnicalDetails() const noexcept
{
    return m_impl->technicalDetails;
}

void ProblemsPanel::Clear()
{
    if (m_impl->service)
        (void)m_impl->service->Clear();
    else
        m_impl->SetDiagnostics({});
}

} // namespace SagaEditor
