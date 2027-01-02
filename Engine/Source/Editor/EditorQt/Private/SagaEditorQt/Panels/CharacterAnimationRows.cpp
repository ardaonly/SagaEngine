// SPDX-License-Identifier: MPL-2.0
#include "CharacterAnimationRows.h"

#include <QCheckBox>
#include <QComboBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QVBoxLayout>

#include <utility>

namespace SagaEditor
{
namespace
{
QComboBox* PlayingChoice(const QJsonObject& component, QWidget* parent, std::function<void(const QJsonValue&)> commit)
{
    auto* choice = new QComboBox(parent);
    choice->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    choice->setMinimumContentsLength(10);
    for (const auto& clip : component.value(QStringLiteral("clips")).toArray())
        choice->addItem(clip.toObject().value(QStringLiteral("name")).toString());
    choice->setCurrentIndex(choice->findText(component.value(QStringLiteral("playing")).toString()));
    choice->setToolTip(QObject::tr("The animation it starts with, and goes back to after one that plays once"));
    QObject::connect(choice, &QComboBox::activated, choice,
        [choice, commit = std::move(commit)](int index) { commit(choice->itemText(index)); }, Qt::QueuedConnection);
    return choice;
}

QWidget* RepeatSwitches(const QJsonObject& component, const QString& name, QWidget* parent,
                        const std::function<void(const QJsonValue&)>& commit)
{
    auto* host = new QWidget(parent);
    auto* column = new QVBoxLayout(host);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(2);
    const auto clips = component.value(QStringLiteral("clips")).toArray();
    for (qsizetype index = 0; index < clips.size(); ++index)
    {
        const auto clip = clips[index].toObject();
        auto* repeats = new QCheckBox(clip.value(QStringLiteral("name")).toString(), host);
        repeats->setObjectName(name + QString::number(index));
        repeats->setChecked(clip.value(QStringLiteral("loop")).toBool());
        repeats->setToolTip(QObject::tr("On: it repeats. Off: it plays once."));
        QObject::connect(repeats, &QCheckBox::clicked, repeats, [clips, index, commit](bool checked)
        {
            auto changed = clips;
            auto one = changed[index].toObject();
            one.insert(QStringLiteral("loop"), checked);
            changed[index] = one;
            commit(changed);
        }, Qt::QueuedConnection);
        column->addWidget(repeats);
    }
    return host;
}
} // namespace

QWidget* MakeCharacterAnimationRow(const QJsonObject& component, const std::string& key, const QString& name,
                                   QWidget* parent, std::function<void(const QJsonValue&)> commit)
{
    QWidget* row = nullptr;
    if (key == "playing") row = PlayingChoice(component, parent, std::move(commit));
    else if (key == "clips") row = RepeatSwitches(component, name, parent, commit);
    if (row) row->setObjectName(name);
    return row;
}

std::string CharacterAnimationSignature(const QJsonObject& component)
{
    return QJsonDocument(QJsonObject{{QStringLiteral("clips"), component.value(QStringLiteral("clips"))},
                                     {QStringLiteral("playing"), component.value(QStringLiteral("playing"))}})
        .toJson(QJsonDocument::Compact).toStdString();
}
} // namespace SagaEditor
