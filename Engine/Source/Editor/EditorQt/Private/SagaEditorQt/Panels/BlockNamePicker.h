// SPDX-License-Identifier: MPL-2.0
/// @file BlockNamePicker.h
/// @brief The list that opens under a block's box that names something: the
///        project's scenes, sounds, objects or animations, with a search and
///        a preview of each.

#pragma once

#include "SagaEditorQt/Panels/BehaviorBlocksCanvas.h"

#include <QFrame>
#include <QPixmap>
#include <QTimer>

#include <functional>
#include <memory>
#include <string>
#include <vector>

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;

namespace SagaEditor
{

class SoundPreview;

/// Arrow keys and the pointer move through the names, a click or Enter picks
/// one and Escape leaves the box as it is. A sound has a button that plays
/// it, an object is marked in the scene and an animation plays in the list.
class BlockNamePicker final : public QFrame
{
public:
    BlockNamePicker(BlockTheme theme, BlockNameKind kind, BlockNameSource source, const std::string& current,
                    std::function<void(const std::string&)> picked, QWidget* parent);
    ~BlockNamePicker() override;

    /// Opens under a box, or over it when the screen ends below it.
    void ShowUnder(const QWidget& box);

protected:
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void Fill(const std::string& current);
    void AddListenButton(QListWidgetItem* item, const BlockName& name);
    void Filter(const QString& text);
    void Preview(int row);
    void Listen(const std::string& name);
    void ShowSounds(const QString& problem);
    void ShowFrame();
    void Pick(QListWidgetItem* item);

    BlockNameKind kind_;
    BlockNameSource source_;
    std::function<void(const std::string&)> picked_;
    std::vector<BlockName> names_; ///< The offered ones, one for each row.
    QLineEdit* search_ = nullptr;
    QListWidget* list_ = nullptr;
    QLabel* picture_ = nullptr;
    QLabel* note_ = nullptr;
    std::unique_ptr<SoundPreview> sound_;
    QString ink_; ///< The color of the names.
    std::vector<QPixmap> frames_; ///< The shown animation's pictures, read as they come up.
    std::size_t frame_ = 0;
    int previewed_ = -1;
    QTimer clock_;
};

} // namespace SagaEditor
