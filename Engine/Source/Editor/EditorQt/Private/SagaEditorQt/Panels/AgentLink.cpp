// SPDX-License-Identifier: MPL-2.0
/// @file AgentLink.cpp
/// @brief AI Connection: the local MCP endpoint and its window.

#include "SagaEditorQt/AgentLink.h"

#include "SagaEditor/AgentLink/AgentLinkHttp.h"
#include "SagaEditor/AgentLink/AgentLinkSession.h"
#include "SagaEditor/Commands/CommandDispatcher.h"
#include "SagaEditor/Commands/CommandRegistry.h"
#include "SagaEditor/Diagnostics/IEditorDiagnosticsService.h"
#include "SagaEditor/Host/EditorHost.h"
#include "SagaEditorQt/EditorStyle.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDialog>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <string>
#include <vector>

namespace SagaEditor
{
namespace
{
constexpr const char* kEnabledKey = "agentLink/enabled";
constexpr const char* kReadOnlyKey = "agentLink/readOnly";
constexpr const char* kPortKey = "agentLink/port";
constexpr const char* kTokenKey = "agentLink/token";
constexpr int kMaxConnections = 16;
constexpr int kIdleMilliseconds = 30000;

QSettings Settings() { return QSettings{"Saga", "Editor"}; }

std::string SeverityName(EditorDiagnosticSeverity severity)
{
    switch (severity)
    {
    case EditorDiagnosticSeverity::Error: return "error";
    case EditorDiagnosticSeverity::Warning: return "warning";
    default: return "info";
    }
}
} // namespace

struct AgentLinkController::Impl
{
    EditorHost& host;
    QPointer<QWidget> parent;
    std::function<void(const std::string&)> notify;
    AgentLinkSession session;
    QTcpServer* server = nullptr;
    std::string token;
    quint16 port = kAgentLinkDefaultPort;
    QString problem;

    QPointer<QDialog> window;
    QCheckBox* enabled = nullptr;
    QCheckBox* readOnly = nullptr;
    QSpinBox* portBox = nullptr;
    QLabel* status = nullptr;
    QLineEdit* claudeCommand = nullptr;
    QPlainTextEdit* codexConfig = nullptr;
    QListWidget* changes = nullptr;

    Impl(EditorHost& h, QWidget* p, std::function<void(const std::string&)> n)
        : host(h), parent(p), notify(std::move(n)),
          session(h.GetDocumentWorkspace(), h.GetUndoRedoStack(), MakeHooks(h))
    {
        auto settings = Settings();
        token = settings.value(kTokenKey).toString().toStdString();
        if (token.size() != 32)
        {
            token = MakeAgentLinkToken();
            settings.setValue(kTokenKey, QString::fromStdString(token));
        }
        const int stored = settings.value(kPortKey, int{kAgentLinkDefaultPort}).toInt();
        port = static_cast<quint16>(stored >= 1024 && stored <= 65535 ? stored : kAgentLinkDefaultPort);
        session.SetReadOnly(settings.value(kReadOnlyKey, false).toBool());
        session.SetOnChange([this](const AgentLinkChange& change)
        {
            const auto who = session.ClientName().empty() ? std::string("A coding agent") : session.ClientName();
            if (notify) notify(who + ": " + change.summary);
            if (window && changes)
            {
                changes->addItem(QString::fromStdString(who + ": " + change.summary));
                while (changes->count() > 200) delete changes->takeItem(0);
                changes->scrollToBottom();
            }
        });
    }

    ~Impl()
    {
        Stop();
        if (window) delete window.data();
    }

    static AgentLinkHooks MakeHooks(EditorHost& h)
    {
        AgentLinkHooks hooks;
        hooks.runCommand = [&h](const std::string& id) { return h.GetCommandDispatcher().Dispatch(id); };
        // Stop is on exactly while a game is starting or running.
        hooks.isPlaying = [&h]
        {
            const auto* stop = h.GetCommandRegistry().Find("saga.command.world.stop");
            return stop && stop->enabled;
        };
        hooks.problems = [&h]
        {
            std::vector<AgentLinkProblem> problems;
            for (const auto& diagnostic : h.GetEditorDiagnosticsService().GetAll())
                problems.push_back({SeverityName(diagnostic.severity), diagnostic.source, diagnostic.message,
                                    diagnostic.location.resource,
                                    static_cast<std::uint32_t>(std::max(diagnostic.location.line, 0))});
            return problems;
        };
        hooks.selection = &h.GetSelectionManager();
        return hooks;
    }

    // ── Listening ──────────────────────────────────────────────────────────

    bool Listen()
    {
        Stop();
        problem.clear();
        server = new QTcpServer(parent);
        server->setMaxPendingConnections(kMaxConnections);
        QObject::connect(server, &QTcpServer::newConnection, server, [this] { Accept(); });
        // This computer only: other machines on the network can not reach it.
        if (!server->listen(QHostAddress::LocalHost, port))
        {
            problem = QStringLiteral("Port %1 can't be used (%2). Pick another port.")
                          .arg(port).arg(server->errorString());
            delete server;
            server = nullptr;
            return false;
        }
        return true;
    }

    void Stop()
    {
        if (!server) return;
        server->close();
        for (auto* socket : server->findChildren<QTcpSocket*>()) socket->abort();
        delete server;
        server = nullptr;
    }

    void Accept()
    {
        while (server && server->hasPendingConnections())
        {
            QTcpSocket* socket = server->nextPendingConnection();
            if (!socket) break;
            if (server->findChildren<QTcpSocket*>().size() > static_cast<qsizetype>(kMaxConnections))
            {
                socket->abort();
                socket->deleteLater();
                continue;
            }
            auto* buffer = new QByteArray;
            auto* idle = new QTimer(socket);
            idle->setSingleShot(true);
            idle->start(kIdleMilliseconds);
            QObject::connect(idle, &QTimer::timeout, socket, [socket] { socket->abort(); });
            QObject::connect(socket, &QTcpSocket::disconnected, socket, [socket] { socket->deleteLater(); });
            QObject::connect(socket, &QObject::destroyed, [buffer] { delete buffer; });
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer, idle]
            {
                buffer->append(socket->readAll());
                idle->start(kIdleMilliseconds);
                const auto parse = ParseAgentLinkHttpRequest(
                    std::string_view(buffer->constData(), static_cast<std::size_t>(buffer->size())));
                std::string reply;
                switch (parse.state)
                {
                case AgentLinkHttpState::Incomplete: return;
                case AgentLinkHttpState::Bad: reply = AgentLinkHttpStatus(400, "Saga could not read that request."); break;
                case AgentLinkHttpState::TooLarge: reply = AgentLinkHttpStatus(413, "The request is too large."); break;
                case AgentLinkHttpState::Complete:
                    reply = AnswerAgentLinkHttp(parse.request, token,
                        [this](std::string_view body) { return session.HandleMessage(body); });
                    break;
                }
                buffer->clear();
                socket->write(reply.data(), static_cast<qint64>(reply.size()));
                socket->disconnectFromHost();
            });
        }
    }

    // ── The window ─────────────────────────────────────────────────────────

    void Refresh()
    {
        if (!window) return;
        {
            const QSignalBlocker a(enabled), b(readOnly), c(portBox);
            enabled->setChecked(server != nullptr);
            readOnly->setChecked(session.ReadOnly());
            portBox->setValue(port);
        }
        portBox->setEnabled(server == nullptr);
        if (server)
            status->setText(session.ReadOnly()
                ? QStringLiteral("On, look only: agents at 127.0.0.1:%1 can read this project.").arg(port)
                : QStringLiteral("On: agents at 127.0.0.1:%1 can work in this project.").arg(port));
        else
            status->setText(problem.isEmpty() ? QStringLiteral("Off: no agent can connect.") : problem);
        claudeCommand->setText(QString::fromStdString(ClaudeCodeAgentLinkCommand(port, token)));
        codexConfig->setPlainText(QString::fromStdString(CodexAgentLinkConfig(port, token)));
    }

    QPushButton* CopyButton(QWidget* owner, std::function<QString()> text)
    {
        auto* button = new QPushButton(QStringLiteral("Copy"), owner);
        QObject::connect(button, &QPushButton::clicked, button, [button, text = std::move(text)]
        {
            QApplication::clipboard()->setText(text());
            button->setText(QStringLiteral("Copied"));
            QTimer::singleShot(1500, button, [button] { button->setText(QStringLiteral("Copy")); });
        });
        return button;
    }

    void Build()
    {
        window = new QDialog(parent);
        window->setObjectName(QStringLiteral("SagaAgentLinkWindow"));
        window->setWindowTitle(QStringLiteral("AI Connection"));
        window->setMinimumWidth(560);
        auto* layout = new QVBoxLayout(window);

        auto* intro = new QLabel(QStringLiteral(
            "Let a coding agent on this computer, such as Claude Code or Codex, work in this project. "
            "It can read the scenes, add objects, parts, components and scripts, and start Play. "
            "It can't reach Saga's own files or anything outside this project, and Undo takes back "
            "each change it makes."), window);
        intro->setWordWrap(true);
        layout->addWidget(intro);

        enabled = new QCheckBox(QStringLiteral("Let coding agents connect"), window);
        readOnly = new QCheckBox(QStringLiteral("Look only: agents can read the project but not change it"), window);
        layout->addWidget(enabled);
        layout->addWidget(readOnly);

        auto* portRow = new QHBoxLayout;
        portRow->addWidget(new QLabel(QStringLiteral("Port"), window));
        portBox = new QSpinBox(window);
        portBox->setRange(1024, 65535);
        portRow->addWidget(portBox);
        portRow->addStretch(1);
        layout->addLayout(portRow);

        status = new QLabel(window);
        status->setWordWrap(true);
        SetStyleRole(status, "muted");
        layout->addWidget(status);

        layout->addWidget(MakeKickerLabel(QStringLiteral("Claude Code"), window));
        auto* claudeHint = new QLabel(QStringLiteral("Run this once in a terminal:"), window);
        SetStyleRole(claudeHint, "muted");
        layout->addWidget(claudeHint);
        auto* claudeRow = new QHBoxLayout;
        claudeCommand = new QLineEdit(window);
        claudeCommand->setReadOnly(true);
        claudeRow->addWidget(claudeCommand, 1);
        claudeRow->addWidget(CopyButton(window, [this] { return claudeCommand->text(); }));
        layout->addLayout(claudeRow);

        layout->addWidget(MakeKickerLabel(QStringLiteral("Codex"), window));
        auto* codexHint = new QLabel(QStringLiteral(
            "Add this to .codex/config.toml in your home folder:"), window);
        SetStyleRole(codexHint, "muted");
        layout->addWidget(codexHint);
        auto* codexRow = new QHBoxLayout;
        codexConfig = new QPlainTextEdit(window);
        codexConfig->setReadOnly(true);
        codexConfig->setFixedHeight(72);
        codexRow->addWidget(codexConfig, 1);
        codexRow->addWidget(CopyButton(window, [this] { return codexConfig->toPlainText(); }), 0, Qt::AlignTop);
        layout->addLayout(codexRow);

        auto* secret = new QLabel(QStringLiteral(
            "The token in these lines works like a password: anyone on this computer who has it can change "
            "the open project while Saga runs. A new token stops every earlier setup."), window);
        secret->setWordWrap(true);
        SetStyleRole(secret, "muted");
        layout->addWidget(secret);
        auto* newToken = new QPushButton(QStringLiteral("New token"), window);
        layout->addWidget(newToken, 0, Qt::AlignLeft);

        layout->addWidget(MakeKickerLabel(QStringLiteral("What agents changed"), window));
        changes = new QListWidget(window);
        changes->setMinimumHeight(120);
        for (const auto& change : session.Changes())
            changes->addItem(QString::fromStdString(change.summary));
        layout->addWidget(changes, 1);

        QObject::connect(enabled, &QCheckBox::toggled, window.data(), [this](bool on)
        {
            if (on) (void)Listen();
            else { Stop(); problem.clear(); }
            Settings().setValue(kEnabledKey, server != nullptr);
            Refresh();
        });
        QObject::connect(readOnly, &QCheckBox::toggled, window.data(), [this](bool on)
        {
            session.SetReadOnly(on);
            Settings().setValue(kReadOnlyKey, on);
            Refresh();
        });
        QObject::connect(portBox, qOverload<int>(&QSpinBox::valueChanged), window.data(), [this](int value)
        {
            port = static_cast<quint16>(value);
            problem.clear();
            Settings().setValue(kPortKey, value);
            Refresh();
        });
        QObject::connect(newToken, &QPushButton::clicked, window.data(), [this]
        {
            token = MakeAgentLinkToken();
            Settings().setValue(kTokenKey, QString::fromStdString(token));
            Refresh();
        });
    }
};

AgentLinkController::AgentLinkController(EditorHost& host, QWidget* parent,
                                         std::function<void(const std::string&)> notify)
    : impl_(std::make_unique<Impl>(host, parent, std::move(notify)))
{
}

AgentLinkController::~AgentLinkController() = default;

void AgentLinkController::Start()
{
    if (Settings().value(kEnabledKey, false).toBool() && !impl_->Listen() && impl_->notify)
        impl_->notify(impl_->problem.toStdString() + " Open View > AI Connection.");
}

void AgentLinkController::ShowWindow()
{
    if (!impl_->window) impl_->Build();
    impl_->Refresh();
    impl_->window->show();
    impl_->window->raise();
    impl_->window->activateWindow();
}

bool AgentLinkController::Listening() const { return impl_->server != nullptr; }

} // namespace SagaEditor
