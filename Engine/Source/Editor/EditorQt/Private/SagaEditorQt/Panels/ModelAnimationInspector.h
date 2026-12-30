// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QWidget>
#include <cstddef>
#include <memory>
#include <optional>

class QComboBox;

namespace SagaEditor
{
struct ModelAnimationClips;

/// Lives only as long as the current selection and its immutable clip list.
class ModelAnimationInspector final : public QWidget
{
public:
    ModelAnimationInspector(std::shared_ptr<const ModelAnimationClips> clips, QWidget* parent);
    [[nodiscard]] std::optional<std::size_t> SelectedClip() const;

    const std::shared_ptr<const ModelAnimationClips> source;

private:
    QComboBox* picker_ = nullptr;
};
} // namespace SagaEditor
