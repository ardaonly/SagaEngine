// SPDX-License-Identifier: MPL-2.0
/// @file EditorStyle.cpp
/// @brief Bundled editor content, themed icons and style-role helpers.

#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"

#include <QAbstractButton>
#include <QEvent>
#include <QFontDatabase>
#include <QLabel>
#include <QStyle>
#include <QWidget>

#include <algorithm>
#include <functional>
#include <utility>
#include <system_error>
#include <vector>

namespace SagaEditor
{
namespace
{
/// Redraws an icon whenever the theme switches between light and dark.
/// Lives as a child of the widget it watches.
class ThemedIconBinding final : public QObject
{
public:
    ThemedIconBinding(QWidget* watched, std::function<void(const QIcon&)> apply,
                      EditorIcon icon, EditorIconSurface surface, EditorIconColor color,
                      int pixelSize)
        : QObject(watched), apply_(std::move(apply)), icon_(icon), surface_(surface),
          color_(color), pixelSize_(pixelSize)
    {
        watched->installEventFilter(this);
        Redraw();
    }

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::ApplicationPaletteChange ||
            event->type() == QEvent::PaletteChange)
            Redraw();
        return QObject::eventFilter(watched, event);
    }

private:
    void Redraw()
    {
        const int dark = IsDarkTheme() ? 1 : 0;
        if (dark == drawnDark_)
            return;
        drawnDark_ = dark;
        apply_(MakeEditorIcon(icon_, surface_, color_, pixelSize_));
    }

    std::function<void(const QIcon&)> apply_;
    EditorIcon icon_;
    EditorIconSurface surface_;
    EditorIconColor color_;
    int pixelSize_;
    int drawnDark_ = -1;
};

void Repolish(QWidget* widget)
{
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}
} // namespace

bool InitializeEditorContent(const std::filesystem::path& executablePath)
{
    const std::filesystem::path content =
        executablePath.parent_path().parent_path() / "content" / "editor";
    SetEditorContentRoot(content);

    std::error_code error;
    const std::filesystem::path fontRoot = content / "fonts";
    if (!std::filesystem::is_directory(fontRoot, error))
        return false;
    std::vector<std::filesystem::path> fonts;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(fontRoot, error))
        if (entry.is_regular_file() && entry.path().extension() == ".ttf")
            fonts.push_back(entry.path());
    if (error || fonts.empty())
        return false;
    std::sort(fonts.begin(), fonts.end());

    bool allLoaded = true;
    for (const auto& font : fonts)
        allLoaded = QFontDatabase::addApplicationFont(
            QString::fromStdWString(font.wstring())) >= 0 && allLoaded;
    return allLoaded && std::filesystem::is_directory(content / "icons", error);
}

void SetStyleRole(QWidget* widget, const char* role)
{
    if (!widget) return;
    widget->setProperty("role", QString::fromLatin1(role));
    Repolish(widget);
}

void SetButtonKind(QAbstractButton* button, const char* kind)
{
    if (!button) return;
    button->setProperty("kind", QString::fromLatin1(kind));
    Repolish(button);
}

void ApplyKickerStyle(QLabel* label)
{
    if (!label) return;
    label->setText(label->text().toUpper());
    QFont font = label->font();
    font.setLetterSpacing(QFont::AbsoluteSpacing, 0.8);
    label->setFont(font);
    SetStyleRole(label, "kicker");
}

QLabel* MakeKickerLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    ApplyKickerStyle(label);
    return label;
}

void BindThemedIcon(QWidget* watched, std::function<void(const QIcon&)> apply,
                    EditorIcon icon, EditorIconSurface surface, EditorIconColor color,
                    int pixelSize)
{
    if (!watched || !apply) return;
    new ThemedIconBinding(watched, std::move(apply), icon, surface, color, pixelSize);
}

} // namespace SagaEditor
