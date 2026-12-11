// SPDX-License-Identifier: MPL-2.0
/// @file ConsolePanel.cpp
/// @brief Qt backend implementation. The public header lives outside
///        UI/Qt/ (Panels/ConsolePanel.h);
///        Qt headers are permitted only inside this folder. If you
///        need to use Qt for something new, add a sibling here.

#include "SagaEditor/Panels/ConsolePanel.h"
#include "SagaEditorQt/EditorIcons.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QPushButton>
#include <QScrollBar>
#include <QTextEdit>
#include <QVBoxLayout>
#include <QWidget>

namespace SagaEditor
{

// ─── Qt widget implementation ─────────────────────────────────────────────────

struct ConsolePanel::Impl
{
    QWidget*     widget      = nullptr;
    QTextEdit*   output      = nullptr;
    QPushButton* clearButton = nullptr;

    Impl()
    {
        widget = new QWidget();
        auto* layout = new QVBoxLayout(widget);
        layout->setContentsMargins(4, 4, 4, 4);
        layout->setSpacing(4);

        widget->setObjectName(QStringLiteral("SagaConsolePanel"));
        output = new QTextEdit(widget);
        output->setObjectName(QStringLiteral("SagaConsoleOutput"));
        output->setReadOnly(true);
        output->setLineWrapMode(QTextEdit::NoWrap);
        layout->addWidget(output);

        auto* bar = new QHBoxLayout();
        clearButton = new QPushButton("Clear", widget);
        clearButton->setObjectName(QStringLiteral("SagaConsoleClear"));
        bar->addStretch();
        bar->addWidget(clearButton);
        layout->addLayout(bar);

        QObject::connect(clearButton, &QPushButton::clicked,
            [this]() { output->clear(); });
    }

    void Log(LogSeverity severity, const std::string& message)
    {
        // Saga's status colors, light or dark; plain messages keep the
        // theme's text color so they stay readable in both themes.
        const bool dark = IsDarkTheme();
        QString color;
        switch (severity)
        {
            case LogSeverity::Warning: color = dark ? "#E8C27A" : "#C98400"; break;
            case LogSeverity::Error:   color = dark ? "#F07575" : "#D93636"; break;
            default: break;
        }

        const bool atBottom =
            output->verticalScrollBar()->value() >=
            output->verticalScrollBar()->maximum() - 4;

        const QString time = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"));
        const QString text = QString::fromStdString(message).toHtmlEscaped();
        output->append(color.isEmpty()
            ? QStringLiteral("<span>%1&nbsp;&nbsp;%2</span>").arg(time, text)
            : QStringLiteral("<span style=\"color:%1;\">%2&nbsp;&nbsp;%3</span>")
                  .arg(color, time, text));

        if (atBottom)
            output->verticalScrollBar()->setValue(
                output->verticalScrollBar()->maximum());
    }
};

// ─── ConsolePanel ─────────────────────────────────────────────────────────────

ConsolePanel::ConsolePanel()
    : m_impl(std::make_unique<Impl>())
{}

ConsolePanel::~ConsolePanel() = default;

PanelId     ConsolePanel::GetPanelId()      const { return "saga.panel.console"; }
std::string ConsolePanel::GetTitle()        const { return "Console"; }
QWidget*    ConsolePanel::Widget() const noexcept { return m_impl->widget; }

void ConsolePanel::OnInit()     {}
void ConsolePanel::OnShutdown() {}

void ConsolePanel::Log(LogSeverity severity, const std::string& message)
{
    m_impl->Log(severity, message);
}

void ConsolePanel::Clear()
{
    m_impl->output->clear();
}

} // namespace SagaEditor
