// SPDX-License-Identifier: MPL-2.0
/// @file BehaviorBlocksCanvasNames.cpp
/// @brief The block canvas: boxes that name a scene, a sound, an object or an
///        animation, their lists and the mark of a name that is not there.

#include "SagaEditorQt/Panels/BehaviorBlocksCanvas.h"
#include "SagaEditorQt/Panels/BehaviorBlocksCanvasLook.h"

#include "BlockNamePicker.h"

#include <QHBoxLayout>
#include <QLineEdit>
#include <QPointer>
#include <QToolButton>

#include <functional>
#include <utility>

namespace SagaEditor
{
using namespace BehaviorBlocksCanvasDetail;

void BehaviorBlocksCanvas::SetNameSource(BlockNameSource source)
{
    nameSource_ = std::move(source);
}

void BehaviorBlocksCanvas::RefreshNames()
{
    auto problems = NameProblems();
    if (problems == nameProblems_) return;
    nameProblems_ = std::move(problems);
    if (shownPrint_) Rebuild();
}

std::string BehaviorBlocksCanvas::NameKey(const std::string& ownerId, int slot, int part)
{
    auto key = ownerId + "." + std::to_string(slot);
    return part < 0 ? key : key + "/" + std::to_string(part);
}

std::map<std::string, BlockNameProblem> BehaviorBlocksCanvas::NameProblems() const
{
    std::map<std::string, BlockNameProblem> problems;
    if (!nameSource_.names) return problems;
    // Each kind is read from the project once, and only when a box asks for it.
    std::map<BlockNameKind, std::vector<BlockName>> known;
    const auto check = [&](BlockNameKind kind, const std::string& written, std::string key)
    {
        if (kind == BlockNameKind::None || written.empty()) return;
        auto names = known.find(kind);
        if (names == known.end()) names = known.emplace(kind, nameSource_.names(kind)).first;
        if (auto problem = CheckBlockName(kind, written, names->second))
            problems.emplace(std::move(key), std::move(*problem));
    };
    const std::function<void(const std::vector<BehaviorBlock>&)> walk = [&](const std::vector<BehaviorBlock>& blocks)
    {
        for (const auto& block : blocks)
        {
            for (std::size_t index = 0; index < block.inputs.size(); ++index)
            {
                const auto& slot = block.inputs[index];
                const int at = static_cast<int>(index);
                if (!slot.editable) continue;
                check(BlockNameKindOf(block.templateId, slot), slot.value, NameKey(block.id, at));
                const auto inside = ValueNameKindOf(slot.valueBlock);
                std::size_t part = 0;
                for (const auto& [kind, text] : slot.valueWords)
                {
                    if (kind != "value") continue;
                    if (part < slot.valueParts.size() && slot.valueParts[part].kind == "Text")
                        check(inside, text, NameKey(block.id, at, static_cast<int>(part)));
                    ++part;
                }
            }
            for (const auto& body : block.bodies) walk(body.blocks);
        }
    };
    for (const auto& type : projection_.behaviors)
    {
        for (const auto& event : type.events) walk(event.blocks);
        for (const auto& loose : type.loose) walk(loose.blocks);
    }
    return problems;
}

QWidget* BehaviorBlocksCanvas::BuildNameTools(BlockNameKind kind, const std::string& key, QLineEdit* line,
    const QString& colorStyle, QWidget* parent)
{
    auto* tools = new QWidget(parent);
    auto* row = new QHBoxLayout(tools);
    row->setContentsMargins(Z(3), 0, 0, 0);
    row->setSpacing(Z(4));
    const auto word = QString::fromLatin1(BlockNameWord(kind));
    QPointer<QLineEdit> guard(line);
    const auto write = [guard](const std::string& name)
    {
        if (!guard) return;
        guard->setText(QString::fromStdString(name));
        Q_EMIT guard->editingFinished();
    };
    const auto open = [this, guard, write, kind]
    {
        if (!guard) return;
        auto* picker = new BlockNamePicker(theme_, kind, nameSource_, guard->text().toStdString(), write, this);
        picker->ShowUnder(*guard->parentWidget());
    };
    auto* pick = new QToolButton(tools);
    pick->setObjectName(QStringLiteral("saga.blocks.namePicker"));
    pick->setText(QStringLiteral("\u25BE"));
    pick->setFont(SansFont(12, 700));
    pick->setStyleSheet(colorStyle);
    pick->setCursor(Qt::PointingHandCursor);
    pick->setAccessibleName(QStringLiteral("Choose: %1").arg(word));
    pick->setToolTip(QStringLiteral("Choose from the project's %1s").arg(word));
    QObject::connect(pick, &QToolButton::clicked, this, open);

    if (const auto problem = nameProblems_.find(key); problem != nameProblems_.end())
    {
        const auto wrong = ChromeFor(theme_).error.name();
        const auto suggestion = QString::fromStdString(problem->second.suggestion);
        line->setStyleSheet(QStringLiteral("QLineEdit { color: %1; background: transparent; border: none;"
            " border-bottom: 1px solid %1; padding: 0px; }").arg(wrong));
        auto* mark = new QToolButton(tools);
        mark->setObjectName(QStringLiteral("saga.blocks.nameProblem"));
        mark->setProperty("sagaSuggestion", suggestion);
        mark->setText(suggestion.isEmpty() ? QStringLiteral("!") : suggestion + QLatin1Char('?'));
        mark->setFont(SansFont(12, 700));
        mark->setStyleSheet(QStringLiteral("color: %1; background: transparent; border: none; padding: 0px;").arg(wrong));
        mark->setCursor(Qt::PointingHandCursor);
        auto says = QStringLiteral("There is no %1 named \u201C%2\u201D in this project.").arg(word, line->text());
        says += suggestion.isEmpty() ? QStringLiteral(" Click to choose one.")
                                     : QStringLiteral(" Click to write \u201C%1\u201D.").arg(suggestion);
        mark->setAccessibleName(says);
        mark->setToolTip(QStringLiteral("<qt>%1</qt>").arg(says.toHtmlEscaped()));
        if (suggestion.isEmpty()) QObject::connect(mark, &QToolButton::clicked, this, open);
        else
            QObject::connect(mark, &QToolButton::clicked, this,
                [write, name = problem->second.suggestion] { write(name); });
        row->addWidget(mark);
    }
    row->addWidget(pick);
    return tools;
}

} // namespace SagaEditor
