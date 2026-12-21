// SPDX-License-Identifier: MPL-2.0
/// @file PlayProblemStrip.cpp
/// @brief Why the game did not start, over the scene.

#include "PlayProblemStrip.h"

#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"

#include <QDesktopServices>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

namespace SagaEditor
{

PlayProblemStrip::PlayProblemStrip(QWidget* parent) : QFrame(parent)
{
    setObjectName(QStringLiteral("SagaPlayProblem"));
    SetStyleRole(this, "playProblem");
    setAttribute(Qt::WA_StyledBackground, true);
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(12, 8, 8, 8);
    row->setSpacing(10);

    auto* mark = new QLabel(this);
    mark->setFixedSize(16, 16);
    BindThemedIcon(mark, [mark](const QIcon& icon) { mark->setPixmap(icon.pixmap(16, 16)); },
                   EditorIcon::Error, EditorIconSurface::Theme, EditorIconColor::Category);
    row->addWidget(mark, 0, Qt::AlignTop);

    auto* words = new QVBoxLayout();
    words->setSpacing(2);
    auto* title = new QLabel(QStringLiteral("The game did not start"), this);
    title->setObjectName(QStringLiteral("SagaPlayProblemTitle"));
    SetStyleRole(title, "playProblemTitle");
    words->addWidget(title);
    message_ = new QLabel(this);
    message_->setObjectName(QStringLiteral("SagaPlayProblemMessage"));
    message_->setWordWrap(true);
    message_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    SetStyleRole(message_, "muted");
    words->addWidget(message_);
    row->addLayout(words, 1);

    openLog_ = new QToolButton(this);
    openLog_->setObjectName(QStringLiteral("SagaPlayProblemLog"));
    openLog_->setText(QStringLiteral("Open run log"));
    openLog_->setToolTip(QStringLiteral("What the game wrote while it tried to start"));
    row->addWidget(openLog_, 0, Qt::AlignVCenter);

    auto* again = new QToolButton(this);
    again->setObjectName(QStringLiteral("SagaPlayProblemTryAgain"));
    again->setText(QStringLiteral("Try again"));
    again->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    SetButtonKind(again, "primary");
    BindThemedIcon(again, [again](const QIcon& icon) { again->setIcon(icon); }, EditorIcon::Play,
                   EditorIconSurface::Inverse, EditorIconColor::Mono);
    row->addWidget(again, 0, Qt::AlignVCenter);

    auto* close = new QToolButton(this);
    close->setObjectName(QStringLiteral("SagaPlayProblemClose"));
    close->setToolTip(QStringLiteral("Hide this message"));
    close->setAutoRaise(true);
    BindThemedIcon(close, [close](const QIcon& icon) { close->setIcon(icon); }, EditorIcon::Close,
                   EditorIconSurface::Theme, EditorIconColor::Mono, 12);
    row->addWidget(close, 0, Qt::AlignTop);

    QObject::connect(openLog_, &QToolButton::clicked, this, [this]
    {
        // Headless runs (tests, CI) never open another program.
        if (log_.empty() || QGuiApplication::platformName() == QStringLiteral("offscreen")) return;
        QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdWString(log_.wstring())));
    });
    QObject::connect(again, &QToolButton::clicked, this, [this]
    {
        hide();
        if (onTryAgain) onTryAgain();
    });
    QObject::connect(close, &QToolButton::clicked, this, &QWidget::hide);
    hide();
}

void PlayProblemStrip::Show(const std::string& message, const std::filesystem::path& log)
{
    message_->setText(QString::fromStdString(message));
    std::error_code error;
    log_ = !log.empty() && std::filesystem::exists(log, error) ? log : std::filesystem::path{};
    openLog_->setVisible(!log_.empty());
    show();
}

} // namespace SagaEditor
