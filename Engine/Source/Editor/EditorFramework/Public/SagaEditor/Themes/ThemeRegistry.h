// SPDX-License-Identifier: MPL-2.0
/// @file ThemeRegistry.h
/// @brief Registry and runtime applicator for editor themes.

#pragma once

#include "SagaEditor/Themes/EditorTheme.h"
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace SagaEditor
{

// ─── Theme Registry ───────────────────────────────────────────────────────────

/// Stores all available EditorThemes and applies the active one to the UI backend.
/// Themes can be registered by packages at any point before the editor renders
/// its first frame. Switching themes at runtime takes effect immediately.
class ThemeRegistry
{
public:
    using ThemeChangedCallback = std::function<void(const EditorTheme&)>;

    ThemeRegistry();
    ~ThemeRegistry();
    ThemeRegistry(const ThemeRegistry&) = delete;
    ThemeRegistry& operator=(const ThemeRegistry&) = delete;

    // ─── Registration ─────────────────────────────────────────────────────────

    /// Add a theme to the registry. Overwrites any existing theme with the same name.
    void Register(EditorTheme theme);

    /// Remove a theme by name. No-op if the theme is currently active.
    void Unregister(const std::string& name);

    /// Register the built-in themes (SwissLight, SwissDark) and apply the default.
    void RegisterBuiltinThemes();

    // ─── Activation ───────────────────────────────────────────────────────────

    /// Apply a theme by name. Returns false if the name is not registered.
    /// "System" applies the built-in theme matching the operating system's
    /// light/dark setting and keeps following it while it is active.
    [[nodiscard]] bool Apply(const std::string& name);

    /// True while the active theme follows the system setting.
    [[nodiscard]] bool IsFollowingSystem() const noexcept;

    /// What the user chose: "System" while following the system, otherwise
    /// the active theme's name. Store this, not GetActiveName().
    [[nodiscard]] std::string GetPreferenceName() const;

    /// Text size (percent) and density ("system", "compact", "comfortable")
    /// applied on top of every theme. Re-applies the active theme.
    void SetPresentation(int textScalePercent, const std::string& density);
    [[nodiscard]] int GetTextScale() const noexcept;
    [[nodiscard]] const std::string& GetDensity() const noexcept;

    /// Return the currently active theme.
    [[nodiscard]] const EditorTheme& GetActive() const noexcept;

    /// Return the name of the currently active (resolved) theme.
    [[nodiscard]] const std::string& GetActiveName() const noexcept;

    // ─── Queries ──────────────────────────────────────────────────────────────

    [[nodiscard]] const EditorTheme*       Find(const std::string& name) const;
    [[nodiscard]] std::vector<std::string> GetAllNames()                 const;

    // ─── Change Notification ──────────────────────────────────────────────────

    /// Register a callback fired every time the active theme changes.
    void OnThemeChanged(ThemeChangedCallback cb);

private:
    std::unordered_map<std::string, EditorTheme> m_themes;
    std::string                                   m_activeName;
    std::vector<ThemeChangedCallback>             m_callbacks;
    bool                                          m_followSystem = false;
    int                                           m_textScale = 100;
    std::string                                   m_density = "system";
    struct SystemWatch;
    std::unique_ptr<SystemWatch>                  m_systemWatch;

    bool ApplyResolved(const std::string& name);
};

} // namespace SagaEditor
