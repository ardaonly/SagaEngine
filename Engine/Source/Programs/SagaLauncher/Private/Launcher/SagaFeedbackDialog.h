// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QDialog>
#include <QUrl>
#include <functional>

namespace SagaProduct
{
class SagaFeedbackDialog final : public QDialog
{
public:
    using OpenLink = std::function<bool(const QUrl&)>;
    explicit SagaFeedbackDialog(QWidget* parent, OpenLink openLink = {});
    [[nodiscard]] static QUrl KnownIssues();
};
} // namespace SagaProduct
