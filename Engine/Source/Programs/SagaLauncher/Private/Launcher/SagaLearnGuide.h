// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QToolButton>
#include <span>

namespace SagaProduct
{
struct SagaLearnStep
{
    const char* title;
    const char* body;
};

/// Keep the guide accessible while editing a sample, without blocking the editor.
class SagaLearnGuide final : public QToolButton
{
public:
    enum class Sample { FirstGame, CoinRush };
    explicit SagaLearnGuide(Sample sample, QWidget* parent);
    [[nodiscard]] static std::span<const SagaLearnStep> Steps(Sample sample);
    [[nodiscard]] Sample CurrentSample() const noexcept { return sample_; }

private:
    Sample sample_;
};
} // namespace SagaProduct
