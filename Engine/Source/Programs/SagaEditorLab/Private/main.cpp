// SPDX-License-Identifier: MPL-2.0
/// @file main.cpp
/// @brief Run unattended scene checks or open the EditorLab panel.

#include "SagaEditorLab/Scenario/SceneBatchCheck.h"
#include "SagaEditorLab/ScenarioRunnerPanel.h"

#include <QApplication>
#include <QCoreApplication>
#include <QWidget>

#include <string_view>

int main(int argc, char* argv[])
{
    if (argc > 1 && std::string_view(argv[1]) == "--check-scenes")
    {
        QCoreApplication app(argc, argv);
        return SagaEditorLab::RunSceneBatchCheck(app.arguments().mid(2));
    }

    QApplication app(argc, argv);

    SagaEditorLab::ScenarioRunnerPanel panel;
    panel.Widget()->show();

    return app.exec();
}
