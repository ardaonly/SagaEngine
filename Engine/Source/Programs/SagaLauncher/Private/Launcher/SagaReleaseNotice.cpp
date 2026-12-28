// SPDX-License-Identifier: MPL-2.0
#include "Launcher/SagaReleaseNotice.h"
#include "Launcher/SagaFeedbackDialog.h"

#include "SagaEditor/Settings/IEditorSettingsStore.h"
#include "SagaEditorQt/EditorStyle.h"
#include "SagaEngine/BuildVersion.h"

#include <QDesktopServices>
#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

namespace SagaProduct
{
SagaEditorRelease SagaEditorRelease::Current()
{
    return {QStringLiteral(SAGA_VERSION_BASE), QStringLiteral(SAGA_EDITOR_PREVIEW_LABEL)};
}

bool SagaEditorRelease::Confirm(QWidget& parent, SagaEditor::IEditorSettingsStore& settings) const
{
    if (preview.isEmpty())
        return true;

    // A rebuild or a switch back to an earlier preview must not repeat the notice.
    const auto key = QStringLiteral("ReleaseNotices/%1/%2").arg(version, preview).toStdString();
    if (settings.GetString(key, "") == "seen")
        return true;

    QDialog dialog(&parent);
    dialog.setObjectName(QStringLiteral("SagaReleaseNotice"));
    dialog.setWindowTitle(QStringLiteral("Welcome to Saga"));
    dialog.setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    auto* column = new QVBoxLayout(&dialog);
    column->setContentsMargins(24, 22, 24, 20);
    column->setSpacing(10);
    column->addWidget(SagaEditor::MakeKickerLabel(
        QStringLiteral("Saga %1  /  %2").arg(version, preview), &dialog));
    auto* heading = new QLabel(QStringLiteral("Welcome to Saga"), &dialog);
    SagaEditor::SetStyleRole(heading, "sectionTitle");
    column->addWidget(heading);
    auto* body = new QLabel(QStringLiteral(
        "This preview may crash or lose unsaved changes. Future versions may not support "
        "this project format. Back up important projects before editing them."), &dialog);
    body->setWordWrap(true);
    body->setMinimumWidth(380);
    column->addWidget(body);
    column->addSpacing(8);

    auto* actions = new QHBoxLayout();
    auto* linkError = new QLabel(&dialog);
    linkError->setTextInteractionFlags(Qt::TextSelectableByMouse);
    linkError->hide();
    column->addWidget(linkError);
    auto* issues = new QPushButton(QStringLiteral("Known issues"), &dialog);
    issues->setAutoDefault(false);
    QObject::connect(issues, &QPushButton::clicked, &dialog, [linkError]
    {
        const auto url = SagaFeedbackDialog::KnownIssues();
        if (!QDesktopServices::openUrl(url))
        {
            linkError->setText(url.toString());
            linkError->show();
        }
    });
    actions->addWidget(issues);
    auto* feedback = new QPushButton(QStringLiteral("Send feedback"), &dialog);
    feedback->setAutoDefault(false);
    QObject::connect(feedback, &QPushButton::clicked, &dialog, [&dialog]
    {
        SagaFeedbackDialog(&dialog).exec();
    });
    actions->addWidget(feedback);
    actions->addStretch();
    auto* proceed = new QPushButton(QStringLiteral("Continue"), &dialog);
    proceed->setObjectName(QStringLiteral("SagaReleaseContinue"));
    SagaEditor::SetButtonKind(proceed, "accent");
    proceed->setDefault(true);
    proceed->setFocus();
    QObject::connect(proceed, &QPushButton::clicked, &dialog, &QDialog::accept);
    actions->addWidget(proceed);
    column->addLayout(actions);

    if (dialog.exec() != QDialog::Accepted)
        return false;
    settings.SetString(key, "seen");
    settings.Flush();
    return true;
}
} // namespace SagaProduct
