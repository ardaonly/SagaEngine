// SPDX-License-Identifier: MPL-2.0
/// @file EditorPreferences.h
/// @brief Qt-free personal editor preferences layered on Saga Studio's layout.
///
/// Preferences only change how the editor looks and what it shows. They never
/// change project data or behaviour, and every value is bounded so the editor
/// stays recognisably Saga.

#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace SagaEditor
{
class IEditorSettingsStore;
struct StudioLayout;

/// One person's choices. Empty values follow Saga Studio's defaults.
struct PersonalPreferences
{
    std::string codeBoxView;                ///< "", "blocks", "split" or "code".
    /// Which blocks the Code Box shows: "", "high", "mixed" or "low".
    std::string blockDepth;
    /// Engine words, ids and tool pages (entity ids, package modules, the
    /// Run tab, Console). Off unless the person turns them on.
    std::optional<bool> technicalDetails;
    std::optional<std::vector<std::string>> toolbarCommands;
    /// When Play shows what each object sends over the network: "", "off",
    /// "expensive" (only where it is expensive) or "always".
    std::string networkCost;
};

/// Saga Studio's presentation after personal preferences are applied.
struct EffectivePresentation
{
    std::string codeBoxView;
    std::string blockDepth;
    bool technicalDetails = false;
    std::vector<std::string> toolbarCommands;
    /// How behavior blocks are drawn: "" follows the editor theme, or
    /// "swiss", "code" or "puzzle".
    std::string blockLook;
    /// Whether choosing a turn, a distance or a time in the blocks opens its
    /// panel with the dial or slider. On unless the person turned it off.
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
    static constexpr const char* CodeBoxViewSettingKey = "Editor/Preferences/CodeBoxView/v1";
    static constexpr const char* BlockDepthSettingKey = "Editor/Preferences/BlockDepth/v1";
    static constexpr const char* TechnicalDetailsSettingKey =
        "Editor/Preferences/TechnicalDetails/v1";
    static constexpr const char* ToolbarSettingKey = "Editor/Preferences/Toolbar/v1";
    static constexpr const char* NetworkCostSettingKey = "Editor/Preferences/NetworkCost/v1";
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

    /// Whether a chosen measure in the blocks opens its panel; on by default.
    [[nodiscard]] bool BlockValuePanel() const;
    [[nodiscard]] bool SetBlockValuePanel(bool shown);

    [[nodiscard]] PersonalPreferences Own() const;
    /// "" follows Saga Studio; otherwise "blocks", "split" or "code".
    [[nodiscard]] bool SetCodeBoxView(const std::string& view);
    /// "" follows Saga Studio; otherwise "high", "mixed" or "low".
    [[nodiscard]] bool SetBlockDepth(const std::string& depth);
    /// No value follows Saga Studio, which keeps them off.
    [[nodiscard]] bool SetTechnicalDetails(std::optional<bool> visible);
    [[nodiscard]] bool SetToolbarCommands(std::optional<std::vector<std::string>> commands);
    /// "" follows technical details; otherwise "off", "expensive" or "always".
    [[nodiscard]] bool SetNetworkCost(const std::string& when);
    /// Forgets the Code Box, block, technical details, toolbar and network
    /// choices; text size and block look stay.
    void ResetCodeAndBlocks();
    void ResetAll();

    [[nodiscard]] EffectivePresentation Effective(const StudioLayout& layout) const;

    /// Commands a person may put on the main toolbar, in toolbar order.
    [[nodiscard]] static const std::vector<std::string>& ToolbarCandidates();
    /// The name a toolbar command shows; the id itself when it has none.
    [[nodiscard]] static std::string ToolbarCommandLabel(const std::string& commandId);
    [[nodiscard]] static bool IsCodeBoxView(const std::string& view);
    [[nodiscard]] static bool IsBlockDepth(const std::string& depth);
    [[nodiscard]] static bool IsNetworkCost(const std::string& when);

    void SetOnChanged(Changed changed);

private:
    void Notify();

    IEditorSettingsStore* settings_ = nullptr;
    int textScale_ = DefaultTextScale;
    Changed changed_;
};
} // namespace SagaEditor
