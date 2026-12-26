// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QDialog>
#include <functional>
#include <string>

namespace SagaEditor
{
/// Edits a draft. The caller owns project I/O. A failed save leaves the draft open.
class DrawingDialog final : public QDialog
{
public:
    using Save = std::function<std::string(const std::string& id, const std::string& bytes)>;
    DrawingDialog(QWidget* parent, const std::string& name, const std::string& source,
                  bool copy, Save save);
    void reject() override;

private:
    std::function<bool()> cancelGesture_;
    bool dirty_ = false;
};
} // namespace SagaEditor
