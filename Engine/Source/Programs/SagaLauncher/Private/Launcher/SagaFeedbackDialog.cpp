// SPDX-License-Identifier: MPL-2.0
#include "Launcher/SagaFeedbackDialog.h"

#include "SagaEditorQt/EditorStyle.h"
#include "SagaEngine/BuildVersion.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSysInfo>
#include <QUrlQuery>
#include <QVBoxLayout>

namespace SagaProduct
{
namespace
{
// Set this to Saga's permanent discord.gg invite code when the server opens.
constexpr char kDiscordInviteCode[] = "";

QString Diagnostics()
{
    QString version = QStringLiteral(SAGA_VERSION_BASE);
    const auto preview = QStringLiteral(SAGA_EDITOR_PREVIEW_LABEL);
    if (!preview.isEmpty())
        version += QStringLiteral(" / ") + preview;
    return QStringLiteral("Saga %1 (%2, %3)\n%4 / %5 / Qt %6")
        .arg(version, QStringLiteral(SAGA_VERSION_KIND), QStringLiteral(SAGA_GIT_COMMIT),
             QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture(),
             QString::fromLatin1(qVersion()));
}

// Only static prompts go into the URL. Even a draft URL can enter browser history.
QUrl Draft(const QString& title, const QString& body)
{
    QUrl url(SagaFeedbackDialog::KnownIssues().toString() + QStringLiteral("/new"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("title"), title);
    query.addQueryItem(QStringLiteral("body"), body);
    url.setQuery(query);
    // Canonicalize newlines and Markdown headings for the browser and copy fallback.
    return QUrl::fromEncoded(url.toEncoded(), QUrl::StrictMode);
}
} // namespace

QUrl SagaFeedbackDialog::KnownIssues()
{
    return QUrl(QStringLiteral("https://github.com/ardaonly/SagaEngine/issues"));
}

SagaFeedbackDialog::SagaFeedbackDialog(QWidget* parent, OpenLink openLink)
    : QDialog(parent)
{
    if (!openLink)
        openLink = &QDesktopServices::openUrl;

    setObjectName(QStringLiteral("SagaFeedbackDialog"));
    setWindowTitle(QStringLiteral("Saga feedback"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setMinimumWidth(480);
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(24, 22, 24, 20);
    column->setSpacing(10);
    auto* heading = new QLabel(QStringLiteral("Feedback"), this);
    SagaEditor::SetStyleRole(heading, "pageTitle");
    column->addWidget(heading);
    auto* intro = new QLabel(QStringLiteral(
        "Reports and suggestions open as drafts on GitHub. Review your draft before "
        "posting it publicly. Saga never attaches diagnostics or project files."), this);
    intro->setWordWrap(true);
    column->addWidget(intro);

    auto* links = new QHBoxLayout();
    column->addLayout(links);
    auto* failure = new QLabel(QStringLiteral("Could not open the browser. Copy this link instead."), this);
    auto* fallback = new QLineEdit(this);
    fallback->setObjectName(QStringLiteral("SagaFeedbackLink"));
    fallback->setReadOnly(true);
    failure->hide();
    fallback->hide();
    column->addWidget(failure);
    column->addWidget(fallback);
    const auto addLink = [&](const char* id, const QString& title, const QUrl& url)
    {
        auto* button = new QPushButton(title, this);
        button->setObjectName(QString::fromLatin1(id));
        button->setAutoDefault(false);
        connect(button, &QPushButton::clicked, this, [openLink, url, fallback, failure]
        {
            const bool opened = openLink(url);
            failure->setVisible(!opened);
            fallback->setVisible(!opened);
            if (!opened)
            {
                fallback->setText(url.toString(QUrl::FullyEncoded));
                fallback->setFocus();
                fallback->selectAll();
            }
        });
        links->addWidget(button);
        return button;
    };
    auto* report = addLink("SagaReportBug", QStringLiteral("Report a bug"),
        Draft(QStringLiteral("[Bug] "), QStringLiteral(
            "## Steps to reproduce\n1. \n\n## Expected result\n\n## Actual result\n\n"
            "## Diagnostics (optional)\nPaste the details from Feedback > Copy diagnostics here.")));
    SagaEditor::SetButtonKind(report, "accent");
    addLink("SagaSuggestFeature", QStringLiteral("Suggest a feature"),
        Draft(QStringLiteral("[Feature] "), QStringLiteral(
            "## What are you trying to do?\n\n## Suggested change\n\n## Example use case\n")));
    addLink("SagaKnownIssues", QStringLiteral("Known issues"), KnownIssues());
    const auto code = QString::fromLatin1(kDiscordInviteCode);
    if (!code.isEmpty())
        addLink("SagaJoinDiscord", QStringLiteral("Join Discord"),
                QUrl(QStringLiteral("https://discord.gg/") + code));

    column->addSpacing(6);
    auto* card = new QFrame(this);
    SagaEditor::SetStyleRole(card, "card");
    auto* details = new QVBoxLayout(card);
    details->setContentsMargins(14, 12, 14, 14);
    details->addWidget(SagaEditor::MakeKickerLabel(QStringLiteral("Diagnostics"), card));
    auto* summary = new QLabel(Diagnostics(), card);
    summary->setObjectName(QStringLiteral("SagaDiagnostics"));
    summary->setTextFormat(Qt::PlainText);
    summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    summary->setWordWrap(true);
    details->addWidget(summary);
    auto* copy = new QPushButton(QStringLiteral("Copy diagnostics"), card);
    copy->setAutoDefault(false);
    copy->setObjectName(QStringLiteral("SagaCopyDiagnostics"));
    connect(copy, &QPushButton::clicked, this, [copy, summary]
    {
        auto* clipboard = QGuiApplication::clipboard();
        clipboard->setText(summary->text());
        copy->setText(clipboard->text() == summary->text()
            ? QStringLiteral("Copied") : QStringLiteral("Retry copy"));
    });
    details->addWidget(copy, 0, Qt::AlignLeft);
    column->addWidget(card);
    auto* close = new QPushButton(QStringLiteral("Close"), this);
    close->setDefault(true);
    close->setFocus();
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    column->addWidget(close, 0, Qt::AlignRight);
}
} // namespace SagaProduct
