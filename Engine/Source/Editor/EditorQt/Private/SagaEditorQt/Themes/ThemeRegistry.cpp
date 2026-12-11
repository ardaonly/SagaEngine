// SPDX-License-Identifier: MPL-2.0
/// @file ThemeRegistry.cpp
/// @brief Qt backend implementation. The public header lives outside
///        UI/Qt/ (Themes/ThemeRegistry.h);
///        Qt headers are permitted only inside this folder. If you
///        need to use Qt for something new, add a sibling here.

#include "SagaEditor/Themes/ThemeRegistry.h"
#include "SagaEditor/Themes/BuiltinThemes.h"
#include <QApplication>
#include <QColor>
#include <QFont>
#include <QPalette>
#include <QStyle>
#include <QStyleHints>
#include <algorithm>

namespace SagaEditor
{

// ─── Helpers ──────────────────────────────────────────────────────────────────

static QColor ToQColor(const Color& c)
{
    return QColor(c.r, c.g, c.b, c.a);
}

static QFont FontDescriptorToQFont(const FontDescriptor& fd, const char* fallback)
{
    QFont f;
    // Inter and JetBrains Mono ship with Saga; the fallback covers a build
    // without them.
    f.setFamilies({QString::fromStdString(fd.family), QString::fromLatin1(fallback)});
    f.setPointSize(fd.pointSize);
    f.setBold(fd.bold);
    f.setItalic(fd.italic);
    return f;
}

// Fusion draws from the palette wherever the stylesheet is silent (scroll
// areas, popups, focus frames), so it gets the same tokens.
static QPalette ToQPalette(const ColorPalette& p)
{
    QPalette palette;
    palette.setColor(QPalette::Window, ToQColor(p.background));
    palette.setColor(QPalette::WindowText, ToQColor(p.text));
    palette.setColor(QPalette::Base, ToQColor(p.surface));
    palette.setColor(QPalette::AlternateBase, ToQColor(p.background));
    palette.setColor(QPalette::Text, ToQColor(p.text));
    palette.setColor(QPalette::PlaceholderText, ToQColor(p.faint));
    palette.setColor(QPalette::Button, ToQColor(p.surface));
    palette.setColor(QPalette::ButtonText, ToQColor(p.text));
    palette.setColor(QPalette::BrightText, ToQColor(p.onText));
    palette.setColor(QPalette::Highlight, ToQColor(p.accentSoft));
    palette.setColor(QPalette::HighlightedText, ToQColor(p.text));
    palette.setColor(QPalette::Link, ToQColor(p.accent));
    palette.setColor(QPalette::ToolTipBase, ToQColor(p.text));
    palette.setColor(QPalette::ToolTipText, ToQColor(p.onText));
    palette.setColor(QPalette::Light, ToQColor(p.surface));
    palette.setColor(QPalette::Midlight, ToQColor(p.line));
    palette.setColor(QPalette::Mid, ToQColor(p.lineStrong));
    palette.setColor(QPalette::Dark, ToQColor(p.lineStrong));
    palette.setColor(QPalette::Shadow, ToQColor(p.lineStrong));
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        palette.setColor(QPalette::Disabled, role, ToQColor(p.faint));
    return palette;
}

// ─── Construction ─────────────────────────────────────────────────────────────

// Re-applies the system-matching theme when Windows switches light/dark.
struct ThemeRegistry::SystemWatch
{
    QMetaObject::Connection connection;
    ~SystemWatch() { QObject::disconnect(connection); }
};

static SystemColorScheme CurrentSystemColorScheme()
{
    if (!qApp || !QGuiApplication::styleHints())
        return SystemColorScheme::Unknown;
    switch (QGuiApplication::styleHints()->colorScheme())
    {
    case Qt::ColorScheme::Dark: return SystemColorScheme::Dark;
    case Qt::ColorScheme::Light: return SystemColorScheme::Light;
    default: return SystemColorScheme::Unknown;
    }
}

ThemeRegistry::ThemeRegistry() = default;
ThemeRegistry::~ThemeRegistry() = default;

// ─── Registration ─────────────────────────────────────────────────────────────

void ThemeRegistry::Register(EditorTheme theme)
{
    const std::string key = theme.name;
    m_themes[key] = std::move(theme);
}

void ThemeRegistry::Unregister(const std::string& name)
{
    if (name == m_activeName)
        return; // refuse to remove the active theme
    m_themes.erase(name);
}

void ThemeRegistry::RegisterBuiltinThemes()
{
    Register(MakeSwissLightTheme());
    Register(MakeSwissDarkTheme());
    if (!Apply(kDefaultThemeName))
        m_activeName.clear();
}

// ─── Activation ───────────────────────────────────────────────────────────────

bool ThemeRegistry::Apply(const std::string& name)
{
    const std::string canonical = CanonicalThemeName(name);
    if (canonical != kSystemThemeName)
    {
        if (!ApplyResolved(canonical))
            return false;
        m_followSystem = false;
        m_systemWatch.reset();
        return true;
    }
    if (!ApplyResolved(ThemeForSystemColorScheme(CurrentSystemColorScheme())))
        return false;
    m_followSystem = true;
    if (!m_systemWatch && qApp && QGuiApplication::styleHints())
    {
        m_systemWatch = std::make_unique<SystemWatch>();
        m_systemWatch->connection = QObject::connect(
            QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, qApp,
            [this](Qt::ColorScheme)
            {
                if (m_followSystem)
                    (void)ApplyResolved(ThemeForSystemColorScheme(CurrentSystemColorScheme()));
            });
    }
    return true;
}

bool ThemeRegistry::IsFollowingSystem() const noexcept
{
    return m_followSystem;
}

std::string ThemeRegistry::GetPreferenceName() const
{
    return m_followSystem ? std::string(kSystemThemeName) : m_activeName;
}

bool ThemeRegistry::ApplyResolved(const std::string& canonical)
{
    auto it = m_themes.find(canonical);
    if (it == m_themes.end())
        return false;

    const EditorTheme& theme = it->second;

    // Fusion has no rounded platform chrome or shadows of its own; the
    // stylesheet and palette then carry the whole look.
    if (qApp)
    {
        if (QString::compare(qApp->style()->name(), QStringLiteral("fusion"),
                             Qt::CaseInsensitive) != 0)
            QApplication::setStyle(QStringLiteral("Fusion"));
        if (!theme.uiFont.family.empty())
        {
            QFont font = FontDescriptorToQFont(theme.uiFont, "Segoe UI");
            if (m_textScale != 100 && font.pointSizeF() > 0)
                font.setPointSizeF(font.pointSizeF() * m_textScale / 100.0);
            QApplication::setFont(font);
        }
        if (theme.builtin)
            QApplication::setPalette(ToQPalette(theme.palette));
        qApp->setStyleSheet(QString::fromStdString(
            ScaleStyleSheet(theme.stylesheet, m_textScale, m_density)));
    }

    m_activeName = canonical;

    for (auto& cb : m_callbacks)
        cb(theme);

    return true;
}

void ThemeRegistry::SetPresentation(int textScalePercent, const std::string& density)
{
    const int scale = std::clamp(textScalePercent, 50, 200);
    if (scale == m_textScale && density == m_density)
        return;
    m_textScale = scale;
    m_density = density;
    if (!m_activeName.empty())
        (void)ApplyResolved(m_activeName);
}

int ThemeRegistry::GetTextScale() const noexcept { return m_textScale; }
const std::string& ThemeRegistry::GetDensity() const noexcept { return m_density; }

const EditorTheme& ThemeRegistry::GetActive() const noexcept
{
    auto it = m_themes.find(m_activeName);
    static const EditorTheme kFallback{};
    return (it != m_themes.end()) ? it->second : kFallback;
}

const std::string& ThemeRegistry::GetActiveName() const noexcept
{
    return m_activeName;
}

// ─── Queries ──────────────────────────────────────────────────────────────────

const EditorTheme* ThemeRegistry::Find(const std::string& name) const
{
    auto it = m_themes.find(name);
    return (it != m_themes.end()) ? &it->second : nullptr;
}

std::vector<std::string> ThemeRegistry::GetAllNames() const
{
    std::vector<std::string> names;
    names.reserve(m_themes.size());
    for (const auto& [key, _] : m_themes)
        names.push_back(key);
    std::sort(names.begin(), names.end());
    return names;
}

void ThemeRegistry::OnThemeChanged(ThemeChangedCallback cb)
{
    m_callbacks.push_back(std::move(cb));
}

} // namespace SagaEditor
