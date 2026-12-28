// SPDX-License-Identifier: MPL-2.0
#include "Launcher/SagaLearnGuide.h"

#include "SagaEditorQt/EditorStyle.h"

#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace SagaProduct
{
std::span<const SagaLearnStep> SagaLearnGuide::Steps(Sample sample)
{
    static constexpr SagaLearnStep firstGame[] = {
        {"Create your copy",
         "Choose Start first game, give your project a name and click Create project. "
         "In the editor, click First game guide in the status bar to keep these steps nearby."},
        {"Open the door",
         "Press Play or F5. Use WASD to walk and E to open and close the door. "
         "Notice how fast it moves, then press Stop in the editor."},
        {"Make the door twice as fast",
         "Select the door in Hierarchy. Change Speed from 2.5 to 5 in Values, "
         "or change the Speed constant in Scripts/DoorController.cs from 2.5f to 5f. "
         "Save, press Play and try E again. Then stop the game."},
        {"Add a cube",
         "Right-click in Hierarchy and choose Add > Cube. Move it into view with the arrows. "
         "W selects Move, E selects Rotate and R selects Scale."},
        {"Make the cube spin",
         "Select the cube. In Inspector choose Add Component, then New Behavior. "
         "In the Code box, open Blocks and drag \"turn ... degrees each second\" into Forever."},
        {"Test your change",
         "Press Play and look for the spinning cube. If it stays still, check Problems "
         "and make sure the turn block is inside Forever. Stop when you are done."},
        {"Share your game",
         "Open Export Game from the project menu. Check the game name and output folder, "
         "then export. Share the entire game folder or its ZIP so the launcher can find the game."},
    };
    static constexpr SagaLearnStep coinRush[] = {
        {"Create a local race",
         "Choose Coin Rush Arena and create a copy. Both players can run on this computer."},
        {"Connect two players",
         "Open the arrow beside Play and select Server + 2 Players. Then press Play. "
         "Wait for both player windows to open."},
        {"Race for coins",
         "Click a player window and press Space to start the 60-second race. "
         "Move with WASD or the arrow keys. Switch windows to control the other runner."},
        {"Compare the scores",
         "Collect a coin and check that both windows show the same score. "
         "Press Stop in the editor. To play alone, select Single Player beside Play."},
    };
    if (sample == Sample::CoinRush)
        return coinRush;
    return firstGame;
}

SagaLearnGuide::SagaLearnGuide(Sample sample, QWidget* parent)
    : QToolButton(parent), sample_(sample)
{
    setObjectName(QStringLiteral("SagaOpenGuide"));
    setText(sample == Sample::CoinRush ? QStringLiteral("Coin Rush guide")
                                      : QStringLiteral("First game guide"));
    SagaEditor::SetButtonKind(this, "link");
    auto* guide = new QDialog(this, Qt::Tool);
    guide->setObjectName(QStringLiteral("SagaQuickGuide"));
    guide->setWindowTitle(text());
    guide->setMinimumWidth(360);
    auto* column = new QVBoxLayout(guide);
    column->setContentsMargins(20, 18, 20, 16);
    column->setSpacing(12);
    auto* progress = SagaEditor::MakeKickerLabel({}, guide);
    column->addWidget(progress);
    auto* pages = new QStackedWidget(guide);
    pages->setObjectName(QStringLiteral("SagaGuidePages"));
    // Opening a project already completed the first step on Learn.
    for (const auto& step : Steps(sample).subspan(1))
    {
        auto* page = new QWidget(pages);
        auto* words = new QVBoxLayout(page);
        words->setContentsMargins(0, 0, 0, 0);
        auto* title = new QLabel(QString::fromUtf8(step.title), page);
        SagaEditor::SetStyleRole(title, "sectionTitle");
        words->addWidget(title);
        auto* body = new QLabel(QString::fromUtf8(step.body), page);
        body->setWordWrap(true);
        words->addWidget(body);
        words->addStretch();
        pages->addWidget(page);
    }
    column->addWidget(pages);
    auto* actions = new QHBoxLayout();
    auto* back = new QPushButton(QStringLiteral("Back"), guide);
    auto* next = new QPushButton(guide);
    next->setObjectName(QStringLiteral("SagaGuideNext"));
    SagaEditor::SetButtonKind(next, "accent");
    actions->addWidget(back);
    actions->addStretch();
    actions->addWidget(next);
    column->addLayout(actions);
    const auto updateStep = [pages, progress, back, next](int index)
    {
        progress->setText(QStringLiteral("STEP %1 / %2").arg(index + 1).arg(pages->count()));
        back->setEnabled(index > 0);
        next->setText(index + 1 == pages->count() ? QStringLiteral("Done") : QStringLiteral("Next"));
    };
    connect(pages, &QStackedWidget::currentChanged, guide, updateStep);
    updateStep(0);
    connect(back, &QPushButton::clicked, guide, [pages] { pages->setCurrentIndex(pages->currentIndex() - 1); });
    connect(next, &QPushButton::clicked, guide, [pages, guide]
    {
        if (pages->currentIndex() + 1 == pages->count())
            guide->accept();
        else
            pages->setCurrentIndex(pages->currentIndex() + 1);
    });
    connect(this, &QToolButton::clicked, guide, [guide]
    {
        guide->show();
        guide->raise();
        guide->activateWindow();
    });
}
} // namespace SagaProduct
