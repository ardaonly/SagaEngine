// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QString>
#include <functional>
#include <string>

class QJsonObject;
class QJsonValue;
class QWidget;

namespace SagaEditor
{
/// The editor of a character animation's setting that is not a plain value: a
/// choice among its animations, or which of them repeat. Null for the others.
/// `commit` gets the new value once the click that made it is over, since the
/// Inspector may then build its rows again.
[[nodiscard]] QWidget* MakeCharacterAnimationRow(const QJsonObject& component, const std::string& key,
                                                 const QString& name, QWidget* parent,
                                                 std::function<void(const QJsonValue&)> commit);

/// What those rows show. The Inspector builds them again when it changes.
[[nodiscard]] std::string CharacterAnimationSignature(const QJsonObject& component);
} // namespace SagaEditor
