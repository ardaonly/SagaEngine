// SPDX-License-Identifier: MPL-2.0
/// @file EditorPreferences.h
/// @brief Qt-free personal editor preferences layered on the official work modes.
///
/// Preferences only change how the editor looks and what it shows. They never
/// change project data, behaviour or the three official modes themselves, and
/// every value is bounded so the editor stays recognisably Saga.

#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace SagaEditor
{
class IEditorSettingsStore;
struct EditorWorkMode;

/// One person's choices for one official work mode. Empty values follow
/// the mode's own defaults.
struct WorkModePreferences
{
    std::string codeBoxView;                ///< "", "blocks", "split" or "code".
    /// Which blocks the Code Box shows: "", "high", "mixed" or "low". Any
    /// mode can show either level; the mode only picks where it starts.
    std::string blockDepth;
    std::optional<bool> technicalDetails;   ///< Show advanced tool buttons.
    std::optional<std::vector<std::string>> toolbarCommands;
    /// When Play shows what each object sends over the network: "", "off",
    /// "expensive" (only where it is expensive) or "always".
    std::string networkCost;
};

/// A mode's presentation after personal preferences are applied.
struct EffectiveWorkModePresentation
{
    std::string codeBoxView;
    std::string blockDepth;
    bool technicalDetails = false;
    std::vector<std::string> toolbarCommands;
    /// How behavior blocks are drawn: "" follows the editor theme, or
    /// "swiss", "code" or "puzzle". The same in every mode.
    std::string blockLook;
    /// Whether choosing a turn, a distance or a time in Quick's blocks opens
    /// its panel with the dial or slider. On unless the person turned it off.
    bool blockValuePanel = true;
    /// "off", "expensive" or "always". Follows technical details unless the
    /// person chose: with them every sending object shows its cost, without
    /// them only the expensive ones do.
    std::string networkCost;
};

class EditorPreferencesService
{
public:
    using Changed = std::function<void()>;

    static constexpr const char* TextScaleSettingKey = "Editor/Preferences/TextScale/v1";
    static constexpr const char* BlockLookSettingKey = "Editor/Preferences/BlockLook/v1";
    static constexpr const char* BlockValuePanelSettingKey = "Editor/Preferences/BlockValuePanel/v1";
    static constexpr const char* ModeSettingPrefix = "Editor/Preferences/Mode/";
    static constexpr int DefaultTextScale = 100;
    static constexpr const char* RequiredToolbarCommand = "saga.command.world.play";

    void Init(IEditorSettingsStore& settings);

    /// Text size in percent of the theme's base size.
    [[nodiscard]] int TextScale() const noexcept;
    [[nodiscard]] bool SetTextScale(int percent);
    [[nodiscard]] static const std::vector<int>& TextScales();

    /// How behavior blocks are drawn; empty follows the editor theme.
    [[nodiscard]] std::string BlockLook() const;
    [[nodiscard]] bool SetBlockLook(const std::string& look);
    [[nodiscard]] static bool IsBlockLook(const std::string& look);

    /// Whether a chosen measure in Quick's blocks opens its panel; on by default.
    [[nodiscard]] bool BlockValuePanel() const;
    [[nodiscard]] bool SetBlockValuePanel(bool shown);

    [[nodiscard]] WorkModePreferences ForMode(const std::string& modeId) const;
    [[nodiscard]] bool SetCodeBoxView(const std::string& modeId, const std::string& view);
    /// "" follows the mode; otherwise "high", "mixed" or "low".
    [[nodiscard]] bool SetBlockDepth(const std::string& modeId, const std::string& depth);
    [[nodiscard]] bool SetTechnicalDetails(const std::string& modeId,
                                           std::optional<bool> visible);
    [[nodiscard]] bool SetToolbarCommands(const std::string& modeId,
        std::optional<std::vector<std::string>> commands);
    /// "" follows the mode; otherwise "off", "expensive" or "always".
    [[nodiscard]] bool SetNetworkCost(const std::string& modeId, const std::string& when);
    void ResetMode(const std::string& modeId);
    void ResetAll(const std::vector<EditorWorkMode>& modes);

    [[nodiscard]] EffectiveWorkModePresentation Effective(const EditorWorkMode& mode) const;

    /// Commands a person may put on the main toolbar, in toolbar order.
    [[nodiscard]] static const std::vector<std::string>& ToolbarCandidates();
    /// The name a toolbar command shows; the id itself when it has none.
    [[nodiscard]] static std::string ToolbarCommandLabel(const std::string& commandId);
    [[nodiscard]] static bool IsCodeBoxView(const std::string& view);
    [[nodiscard]] static bool IsBlockDepth(const std::string& depth);
    [[nodiscard]] static bool IsNetworkCost(const std::string& when);

    void SetOnChanged(Changed changed);

private:
    [[nodiscard]] static bool IsModeId(const std::string& modeId);
    [[nodiscard]] std::string Key(const std::string& modeId, const char* name) const;
    void Notify();

    IEditorSettingsStore* settings_ = nullptr;
    int textScale_ = DefaultTextScale;
    Changed changed_;
};
} // namespace SagaEditor
