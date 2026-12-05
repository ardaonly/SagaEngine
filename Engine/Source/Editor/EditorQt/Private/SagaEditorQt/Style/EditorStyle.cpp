// SPDX-License-Identifier: MPL-2.0
/// @file EditorStyle.cpp
/// @brief Bundled fonts, line icons and style-role helpers.

#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"

#include <QAbstractButton>
#include <QEvent>
#include <QGuiApplication>
#include <QFontDatabase>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QStringList>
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
QString& IconFamily()
{
    static QString family;
    return family;
}

/// Redraws a line icon whenever the application palette changes, so icons
/// follow a theme switch. Lives as a child of the widget it watches.
class ThemedIconBinding final : public QObject
{
public:
    ThemedIconBinding(QWidget* watched, std::function<void(const QIcon&)> apply,
                      EditorIcon icon, QPalette::ColorRole role, int pixelSize)
        : QObject(watched), apply_(std::move(apply)), icon_(icon), role_(role),
          pixelSize_(pixelSize)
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
        const QColor color = QGuiApplication::palette().color(QPalette::Active, role_);
        if (color == drawnWith_)
            return;
        drawnWith_ = color;
        apply_(MakeEditorIcon(icon_, color, pixelSize_));
    }

    std::function<void(const QIcon&)> apply_;
    EditorIcon icon_;
    QPalette::ColorRole role_;
    int pixelSize_;
    QColor drawnWith_;
};

void Repolish(QWidget* widget)
{
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}
} // namespace

bool LoadBundledEditorFonts(const std::filesystem::path& executablePath)
{
    const std::filesystem::path root =
        executablePath.parent_path().parent_path() / "content" / "editor" / "fonts";
    std::error_code error;
    if (!std::filesystem::is_directory(root, error))
        return false;

    std::vector<std::filesystem::path> fonts;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root, error))
        if (entry.is_regular_file() && entry.path().extension() == ".ttf")
            fonts.push_back(entry.path());
    if (error || fonts.empty())
        return false;
    std::sort(fonts.begin(), fonts.end());

    bool allLoaded = true;
    for (const auto& font : fonts)
    {
        const int id = QFontDatabase::addApplicationFont(
            QString::fromStdWString(font.wstring()));
        if (id < 0)
        {
            allLoaded = false;
            continue;
        }
        if (font.parent_path().filename() == "Lucide")
        {
            const QStringList families = QFontDatabase::applicationFontFamilies(id);
            if (!families.isEmpty())
                IconFamily() = families.front();
        }
    }
    return allLoaded && !IconFamily().isEmpty();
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

QString EditorIconGlyph(EditorIcon icon)
{
    return QString(QChar(static_cast<char16_t>(icon)));
}

QFont EditorIconFont(int pixelSize)
{
    QFont font(IconFamily());
    font.setPixelSize(pixelSize);
    font.setStyleStrategy(QFont::NoFontMerging);
    return font;
}

QIcon MakeEditorIcon(EditorIcon icon, const QColor& color, int pixelSize)
{
    QIcon result;
    // Without the bundled icon font the glyph would draw as a box.
    if (IconFamily().isEmpty())
        return result;
    // Draw at 1x and 2x so the icon stays sharp on high-DPI screens.
    for (const qreal scale : {1.0, 2.0})
    {
        const int side = static_cast<int>(pixelSize * scale);
        QPixmap pixmap(side, side);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::TextAntialiasing);
        painter.setPen(color);
        painter.setFont(EditorIconFont(side));
        painter.drawText(pixmap.rect(), Qt::AlignCenter, EditorIconGlyph(icon));
        painter.end();
        pixmap.setDevicePixelRatio(scale);
        result.addPixmap(pixmap);
    }
    return result;
}

void BindThemedIcon(QWidget* watched, std::function<void(const QIcon&)> apply,
                    EditorIcon icon, QPalette::ColorRole role, int pixelSize)
{
    if (!watched || !apply) return;
    new ThemedIconBinding(watched, std::move(apply), icon, role, pixelSize);
}

} // namespace SagaEditor
