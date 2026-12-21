// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Preferences/EditorPreferences.h"
#include "SagaEditor/Authoring/AuthoringMode.h"
#include "SagaEditor/Settings/IEditorSettingsStore.h"

#include <algorithm>
#include <utility>
#include <charconv>

namespace SagaEditor
{
namespace
{
constexpr const char* kMissing = "\x1f" "saga-missing-preference" "\x1f";

std::vector<std::string> SplitCommands(const std::string& text)
{
    std::vector<std::string> values;
    std::size_t start = 0;
    while (start <= text.size())
    {
        const std::size_t comma = text.find(',', start);
        const std::size_t end = comma == std::string::npos ? text.size() : comma;
        if (end > start)
            values.push_back(text.substr(start, end - start));
        if (comma == std::string::npos)
            break;
        start = comma + 1;
    }
    return values;
}

std::vector<std::string> KnownCommandsInOrder(const std::vector<std::string>& commands)
{
    // Play is the editor's one primary button, so it always stays.
    std::vector<std::string> result;
    for (const auto& candidate : EditorPreferencesService::ToolbarCandidates())
        if (candidate == EditorPreferencesService::RequiredToolbarCommand ||
            std::find(commands.begin(), commands.end(), candidate) != commands.end())
            result.push_back(candidate);
    return result;
}
}

void EditorPreferencesService::Init(IEditorSettingsStore& settings)
{
    settings_ = &settings;
    textScale_ = DefaultTextScale;
    const std::string stored = settings.GetString(TextScaleSettingKey, {});
    int value = 0;
    const auto parsed = std::from_chars(stored.data(), stored.data() + stored.size(), value);
    if (parsed.ec == std::errc{} && parsed.ptr == stored.data() + stored.size() &&
        std::find(TextScales().begin(), TextScales().end(), value) != TextScales().end())
        textScale_ = value;
}

int EditorPreferencesService::TextScale() const noexcept { return textScale_; }

bool EditorPreferencesService::SetTextScale(int percent)
{
    if (std::find(TextScales().begin(), TextScales().end(), percent) == TextScales().end())
        return false;
    if (percent == textScale_)
        return true;
    textScale_ = percent;
    if (settings_)
    {
        settings_->SetString(TextScaleSettingKey, std::to_string(percent));
        settings_->Flush();
    }
    Notify();
    return true;
}

const std::vector<int>& EditorPreferencesService::TextScales()
{
    static const std::vector<int> scales = {90, 100, 115, 130};
    return scales;
}

std::string EditorPreferencesService::BlockLook() const
{
    if (!settings_)
        return {};
    const std::string look = settings_->GetString(BlockLookSettingKey, {});
    return IsBlockLook(look) ? look : std::string{};
}

bool EditorPreferencesService::SetBlockLook(const std::string& look)
{
    if (!settings_ || (!look.empty() && !IsBlockLook(look)))
        return false;
    if (look.empty()) settings_->Remove(BlockLookSettingKey);
    else settings_->SetString(BlockLookSettingKey, look);
    settings_->Flush();
    Notify();
    return true;
}

bool EditorPreferencesService::BlockValuePanel() const
{
    return !settings_ || settings_->GetString(BlockValuePanelSettingKey, {}) != "off";
}

bool EditorPreferencesService::SetBlockValuePanel(bool shown)
{
    if (!settings_)
        return false;
    // Only the change from the default is kept.
    if (shown) settings_->Remove(BlockValuePanelSettingKey);
    else settings_->SetString(BlockValuePanelSettingKey, "off");
    settings_->Flush();
    Notify();
    return true;
}

bool EditorPreferencesService::IsBlockLook(const std::string& look)
{
    return look == "swiss" || look == "code" || look == "puzzle";
}

WorkModePreferences EditorPreferencesService::ForMode(const std::string& modeId) const
{
    WorkModePreferences result;
    if (!settings_ || !IsModeId(modeId))
        return result;
    const std::string view = settings_->GetString(Key(modeId, "CodeBoxView"), {});
    if (IsCodeBoxView(view))
        result.codeBoxView = view;
    const std::string depth = settings_->GetString(Key(modeId, "BlockDepth"), {});
    if (IsBlockDepth(depth))
        result.blockDepth = depth;
    const std::string details = settings_->GetString(Key(modeId, "TechnicalDetails"), {});
    if (details == "on") result.technicalDetails = true;
    if (details == "off") result.technicalDetails = false;
    const std::string toolbar = settings_->GetString(Key(modeId, "Toolbar"), kMissing);
    if (toolbar != kMissing)
        result.toolbarCommands = KnownCommandsInOrder(SplitCommands(toolbar));
    const std::string networkCost = settings_->GetString(Key(modeId, "NetworkCost"), {});
    if (IsNetworkCost(networkCost))
        result.networkCost = networkCost;
    return result;
}

bool EditorPreferencesService::SetCodeBoxView(const std::string& modeId,
                                              const std::string& view)
{
    if (!settings_ || !IsModeId(modeId) || (!view.empty() && !IsCodeBoxView(view)))
        return false;
    if (view.empty()) settings_->Remove(Key(modeId, "CodeBoxView"));
    else settings_->SetString(Key(modeId, "CodeBoxView"), view);
    settings_->Flush();
    Notify();
    return true;
}

bool EditorPreferencesService::SetBlockDepth(const std::string& modeId,
                                             const std::string& depth)
{
    if (!settings_ || !IsModeId(modeId) || (!depth.empty() && !IsBlockDepth(depth)))
        return false;
    if (depth.empty()) settings_->Remove(Key(modeId, "BlockDepth"));
    else settings_->SetString(Key(modeId, "BlockDepth"), depth);
    settings_->Flush();
    Notify();
    return true;
}

bool EditorPreferencesService::SetTechnicalDetails(const std::string& modeId,
                                                   std::optional<bool> visible)
{
    if (!settings_ || !IsModeId(modeId))
        return false;
    if (!visible) settings_->Remove(Key(modeId, "TechnicalDetails"));
    else settings_->SetString(Key(modeId, "TechnicalDetails"), *visible ? "on" : "off");
    settings_->Flush();
    Notify();
    return true;
}

bool EditorPreferencesService::SetToolbarCommands(const std::string& modeId,
    std::optional<std::vector<std::string>> commands)
{
    if (!settings_ || !IsModeId(modeId))
        return false;
    if (commands)
    {
        for (const auto& command : *commands)
            if (std::find(ToolbarCandidates().begin(), ToolbarCandidates().end(), command) ==
                ToolbarCandidates().end())
                return false;
        std::string joined;
        for (const auto& command : KnownCommandsInOrder(*commands))
            joined += (joined.empty() ? "" : ",") + command;
        settings_->SetString(Key(modeId, "Toolbar"), joined);
    }
    else
    {
        settings_->Remove(Key(modeId, "Toolbar"));
    }
    settings_->Flush();
    Notify();
    return true;
}

bool EditorPreferencesService::SetNetworkCost(const std::string& modeId, const std::string& when)
{
    if (!settings_ || !IsModeId(modeId) || (!when.empty() && !IsNetworkCost(when)))
        return false;
    if (when.empty()) settings_->Remove(Key(modeId, "NetworkCost"));
    else settings_->SetString(Key(modeId, "NetworkCost"), when);
    settings_->Flush();
    Notify();
    return true;
}

void EditorPreferencesService::ResetMode(const std::string& modeId)
{
    if (!settings_ || !IsModeId(modeId))
        return;
    for (const char* name : {"CodeBoxView", "BlockDepth", "TechnicalDetails", "Toolbar", "NetworkCost"})
        settings_->Remove(Key(modeId, name));
    settings_->Flush();
    Notify();
}

void EditorPreferencesService::ResetAll(const std::vector<EditorWorkMode>& modes)
{
    if (!settings_)
        return;
    for (const auto& mode : modes)
        for (const char* name : {"CodeBoxView", "BlockDepth", "TechnicalDetails", "Toolbar", "NetworkCost"})
            settings_->Remove(Key(mode.id, name));
    settings_->Remove(TextScaleSettingKey);
    settings_->Remove(BlockLookSettingKey);
    settings_->Remove(BlockValuePanelSettingKey);
    textScale_ = DefaultTextScale;
    settings_->Flush();
    Notify();
}

EffectiveWorkModePresentation EditorPreferencesService::Effective(
    const EditorWorkMode& mode) const
{
    const WorkModePreferences own = ForMode(mode.id);
    EffectiveWorkModePresentation result;
    result.codeBoxView = own.codeBoxView.empty() ? mode.codeBoxView : own.codeBoxView;
    result.blockDepth = own.blockDepth.empty() ? mode.blockDepth : own.blockDepth;
    result.technicalDetails = own.technicalDetails.value_or(mode.technicalDetails);
    result.toolbarCommands = own.toolbarCommands.value_or(mode.toolbarCommands);
    result.blockLook = BlockLook();
    result.blockValuePanel = BlockValuePanel();
    result.networkCost = !own.networkCost.empty() ? own.networkCost
        : (result.technicalDetails ? "always" : "expensive");
    return result;
}

const std::vector<std::string>& EditorPreferencesService::ToolbarCandidates()
{
    static const std::vector<std::string> commands = {
        "saga.command.world.play",
        "saga.command.world.stop",
        "saga.command.file.save",
        "saga.command.edit.undo",
        "saga.command.edit.redo",
        "saga.command.view.code_box",
        "saga.command.view.problems",
        "saga.command.view.packages",
    };
    return commands;
}

bool EditorPreferencesService::IsCodeBoxView(const std::string& view)
{
    return view == "blocks" || view == "split" || view == "code";
}

bool EditorPreferencesService::IsBlockDepth(const std::string& depth)
{
    return depth == "high" || depth == "mixed" || depth == "low";
}

bool EditorPreferencesService::IsNetworkCost(const std::string& when)
{
    return when == "off" || when == "expensive" || when == "always";
}

void EditorPreferencesService::SetOnChanged(Changed changed) { changed_ = std::move(changed); }

bool EditorPreferencesService::IsModeId(const std::string& modeId)
{
    return modeId == "quick-production" || modeId == "balanced" || modeId == "full-control";
}

std::string EditorPreferencesService::Key(const std::string& modeId, const char* name) const
{
    return std::string(ModeSettingPrefix) + modeId + "/" + name;
}

void EditorPreferencesService::Notify()
{
    if (changed_)
        changed_();
}
std::string EditorPreferencesService::ToolbarCommandLabel(const std::string& commandId)
{
    static const std::pair<const char*, const char*> labels[] = {
        {"saga.command.world.play", "Play"},
        {"saga.command.world.stop", "Stop"},
        {"saga.command.file.save", "Save All"},
        {"saga.command.edit.undo", "Undo"},
        {"saga.command.edit.redo", "Redo"},
        {"saga.command.view.code_box", "Code Box"},
        {"saga.command.view.problems", "Problems"},
        {"saga.command.view.replay_timeline", "Replay Timeline"},
        {"saga.command.view.packages", "Packages"},
    };
    for (const auto& [id, label] : labels)
        if (commandId == id) return label;
    return commandId;
}

} // namespace SagaEditor
