// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QString>

class QWidget;
namespace SagaEditor
{
class IEditorSettingsStore;
}

namespace SagaProduct
{
struct SagaEditorRelease
{
    QString version;
    QString preview;

    [[nodiscard]] static SagaEditorRelease Current();
    [[nodiscard]] bool Confirm(QWidget& parent, SagaEditor::IEditorSettingsStore& settings) const;
};
} // namespace SagaProduct
