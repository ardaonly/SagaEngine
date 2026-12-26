// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Kit/DrawingAssembly.h"

#include <QDialog>
#include <functional>
#include <memory>

namespace SagaEditor
{
class AssemblyDialog final : public QDialog
{
public:
    using Read = std::function<std::string(const std::string&)>;
    using Apply = std::function<std::string(const DrawingAssembly&)>;
    AssemblyDialog(QWidget* parent, DrawingAssembly draft, const std::vector<std::string>& models,
                   Read read, Apply apply);
    ~AssemblyDialog() override;
    void reject() override;

private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace SagaEditor
