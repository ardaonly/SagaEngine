// SPDX-License-Identifier: MPL-2.0
/// @file PlayProblemStrip.h
/// @brief The strip over the scene that says why the game did not start,
///        with Try again and the run's log, as in the editor design.

#pragma once

#include <QFrame>

#include <filesystem>
#include <functional>
#include <string>

class QLabel;
class QToolButton;

namespace SagaEditor
{

class PlayProblemStrip final : public QFrame
{
public:
    explicit PlayProblemStrip(QWidget* parent = nullptr);

    /// Shows why the game did not start. A log that is not on disk leaves
    /// Open run log out.
    void Show(const std::string& message, const std::filesystem::path& log);

    /// Runs when Try again is pressed.
    std::function<void()> onTryAgain;

private:
    QLabel* message_ = nullptr;
    QToolButton* openLog_ = nullptr;
    std::filesystem::path log_;
};

} // namespace SagaEditor
