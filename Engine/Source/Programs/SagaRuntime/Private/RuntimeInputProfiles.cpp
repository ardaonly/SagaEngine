// SPDX-License-Identifier: MPL-2.0
#include "RuntimeScriptSession.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <system_error>

namespace SagaRuntimeApp
{
namespace
{
namespace fs = std::filesystem;
namespace Play = SagaRuntime::Play;
using Json = nlohmann::json;
using Status = RuntimeScriptInputPort::ProfileStatus;
constexpr size_t MaxProfiles = 16;
constexpr size_t MaxBytes = 256 * 1024;

bool ValidName(std::string_view name)
{
    return !name.empty() && name.size() <= 64 && name.front() != ' ' && name.back() != ' ' &&
        std::none_of(name.begin(), name.end(), [](unsigned char ch) {
            return ch < 32 || ch == 127 || ch == '/' || ch == '\\';
        });
}

bool ValidReplacement(const Play::RuntimeInputAction& action,
                      const Play::RuntimePhysicalBinding& binding, std::string_view control)
{
    using namespace SagaEngine::Input;
    if (action.valueType == "Button") return ParseDigitalControl(binding.device, control).has_value();
    const auto type = action.valueType == "Axis2D" ? ActionValueType::Axis2D : ActionValueType::Axis1D;
    const auto trigger = [](std::string_view key) { return key == "LeftTrigger" || key == "RightTrigger"; };
    return trigger(binding.control) == trigger(control) &&
           ParseAxisBinding(type, binding.device, control, binding.direction).has_value();
}
}

std::filesystem::path RuntimeScriptInputPort::ProfilePath(
    std::string_view project, std::string_view artifact)
{
    fs::path root;
#ifdef _WIN32
    wchar_t* path = nullptr;
    size_t length = 0;
    if (_wdupenv_s(&path, &length, L"LOCALAPPDATA") == 0 && path) root = path;
    std::free(path);
#elif defined(__APPLE__)
    if (const char* home = std::getenv("HOME")) root = fs::path(home) / "Library/Application Support";
#else
    if (const char* config = std::getenv("XDG_CONFIG_HOME")) root = config;
    if (!root.is_absolute())
        if (const char* home = std::getenv("HOME")) root = fs::path(home) / ".config";
#endif
    if (!root.is_absolute() || project.empty() || artifact.empty()) return {};
    const auto hash = Play::Sha256Bytes(std::string(project) + '\0' + std::string(artifact));
    if (!hash.starts_with("sha256:")) return {};
    return root / "SagaEngine" / "Input" / (hash.substr(7) + ".json");
}

bool RuntimeScriptInputPort::Load(Profiles& profiles) const
{
    if (profileFile_.empty()) return true;
    std::error_code ec;
    if (!fs::exists(profileFile_, ec)) return !ec;
    const auto length = fs::file_size(profileFile_, ec);
    if (ec || length == 0 || length > MaxBytes) return false;
    std::ifstream input(profileFile_, std::ios::binary);
    std::string bytes(static_cast<size_t>(length), '\0');
    if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return false;
    try
    {
        const auto doc = Json::parse(bytes, [](int depth, Json::parse_event_t, Json&) {
            if (depth > 8) throw std::invalid_argument("Profile nesting limit");
            return true;
        });
        const auto& players = doc.at("profiles");
        if (doc.at("version") != 1 || !players.is_object() || players.size() > MaxProfiles ||
            !players.contains("Default")) return false;
        profiles.active = doc.at("active").get<std::string>();
        if (!players.contains(profiles.active)) return false;
        for (const auto& [name, changes] : players.items())
        {
            if (!ValidName(name) || !changes.is_array()) return false;
            auto& overrides = profiles.players[name];
            for (const auto& change : changes)
            {
                Slot slot{change.at("action").get<std::string>(), change.at("device").get<std::string>(),
                          change.at("original").get<std::string>()};
                if (!overrides.emplace(std::move(slot), change.at("control").get<std::string>()).second)
                    return false;
            }
        }
        return true;
    }
    catch (const Json::exception&) { return false; }
    catch (const std::invalid_argument&) { return false; }
}

bool RuntimeScriptInputPort::Save(const Profiles& profiles) const
{
    if (profileFile_.empty()) return true;
    // A second Play session may already have changed this file since startup.
    Profiles current;
    if (!Load(current) || current.active != profiles_.active || current.players != profiles_.players)
        return false;
    Json players = Json::object();
    for (const auto& [name, overrides] : profiles.players)
    {
        auto& changes = players[name] = Json::array();
        for (const auto& [slot, control] : overrides)
        {
            const auto& [action, device, original] = slot;
            changes.push_back({{"action", action}, {"device", device},
                               {"original", original}, {"control", control}});
        }
    }
    const Json doc = {{"version", 1}, {"active", profiles.active}, {"profiles", std::move(players)}};
    std::string bytes;
    try { bytes = doc.dump(); }
    catch (const Json::exception&) { return false; }
    if (bytes.size() > MaxBytes) return false;

    std::error_code ec;
    if (!profileFile_.parent_path().empty()) fs::create_directories(profileFile_.parent_path(), ec);
    if (ec) return false;
    auto temp = profileFile_;
    temp += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp";
    std::ofstream output(temp, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    if (output)
    {
        fs::rename(temp, profileFile_, ec);
        if (!ec) return true;
    }
    fs::remove(temp, ec);
    return false;
}

RuntimeScriptInputPort::ProfileStatus RuntimeScriptInputPort::Build(
    const Overrides& overrides, InputMap& map, Compiled& compiled) const
{
    map = defaults_;
    size_t found = 0;
    for (auto& action : map.actions)
    {
        for (auto& binding : action.bindings)
        {
            const auto it = overrides.find({action.actionId, binding.device, binding.control});
            if (it == overrides.end()) continue;
            if (!ValidReplacement(action, binding, it->second)) return Status::InvalidControl;
            binding.control = it->second;
            binding.displayLabel = binding.control;
            binding.displayName = binding.device + " " + binding.control;
            ++found;
        }
    }
    if (found != overrides.size()) return Status::UnknownBinding;
    return Compile(map, compiled) ? Status::Ok : Status::Conflict;
}

bool RuntimeScriptInputPort::Configure(const InputMap& input, std::filesystem::path file)
{
    Compiled compiled;
    if (!Compile(input, compiled)) return false;
    defaults_ = input;
    effective_ = defaults_;
    profileFile_ = std::move(file);
    Profiles players;
    storageError_ = !Load(players);
    if (!storageError_)
    {
        // Validate inactive profiles too. Never rewrite a damaged or incompatible file.
        for (const auto& [name, changes] : players.players)
        {
            if (name == players.active || changes.empty()) continue;
            InputMap map;
            Compiled candidate;
            if (Build(changes, map, candidate) != Status::Ok)
            {
                storageError_ = true;
                break;
            }
        }
    }
    if (!storageError_ && !players.players.at(players.active).empty())
    {
        InputMap map;
        Compiled candidate;
        storageError_ = Build(players.players.at(players.active), map, candidate) != Status::Ok;
        if (!storageError_)
        {
            effective_ = std::move(map);
            compiled = std::move(candidate);
        }
    }
    profiles_ = storageError_ ? Profiles{} : std::move(players);
    status_ = storageError_ ? Status::StorageError : Status::Ok;
    capture_.reset();
    DisconnectInput();
    actions_ = std::move(compiled.actions);
    vectors_ = std::move(compiled.vectors);
    primary_ = std::move(compiled.primary);
    ++revision_;
    Clear();
    return true;
}

RuntimeScriptInputPort::ProfileResult RuntimeScriptInputPort::Profile(
    ProfileOp operation, const std::string& action, const std::string& device,
    const std::string& original, const std::string& value)
{
    const auto finish = [&](Status status) -> ProfileResult { return {status_ = status, {}}; };
    if (operation == ProfileOp::Status) return {status_, {}};
    if (operation == ProfileOp::Active) return {Status::Ok, profiles_.active};
    if (operation == ProfileOp::CancelCapture)
    {
        if (!capture_) return {status_, {}};
        capture_.reset();
        return finish(Status::Cancelled);
    }
    if (capture_ && operation != ProfileOp::Binding) return {Status::Busy, {}};
    if (storageError_ && operation != ProfileOp::Binding) return finish(Status::StorageError);

    const Slot slot{action, device, original};
    if (operation != ProfileOp::Select && operation != ProfileOp::ResetProfile)
    {
        const auto it = std::find_if(defaults_.actions.begin(), defaults_.actions.end(),
            [&](const auto& item) { return item.actionId == action; });
        if (it == defaults_.actions.end() || std::none_of(it->bindings.begin(), it->bindings.end(),
            [&](const auto& b) { return b.device == device && b.control == original; }))
            return operation == ProfileOp::Binding ? ProfileResult{Status::UnknownBinding, {}}
                                                   : finish(Status::UnknownBinding);
        if (operation == ProfileOp::Binding)
        {
            const auto& changes = profiles_.players.at(profiles_.active);
            const auto binding = changes.find(slot);
            return {Status::Ok, binding == changes.end() ? original : binding->second};
        }
        if (operation == ProfileOp::BeginCapture)
        {
            // Gesture names can be rebound explicitly. A single raw down cannot identify a gesture.
            if (device == "Touch" || !SagaEngine::Input::ParseDigitalControl(device, original))
                return finish(Status::InvalidControl);
            if (network_) network_->stream.CancelInput();
            capture_ = slot;
            return finish(Status::Waiting);
        }
    }

    auto next = profiles_;
    auto& changes = next.players.at(next.active);
    switch (operation)
    {
    case ProfileOp::Select:
        if (!ValidName(value) || (!next.players.contains(value) && next.players.size() >= MaxProfiles))
            return finish(Status::InvalidProfile);
        next.players.try_emplace(value);
        next.active = value;
        break;
    case ProfileOp::ResetProfile: changes.clear(); break;
    case ProfileOp::ResetBinding: changes.erase(slot); break;
    case ProfileOp::Rebind:
        if (value == original) changes.erase(slot);
        else changes[slot] = value;
        break;
    default: return finish(Status::Unavailable);
    }
    if (next.active == profiles_.active && changes == profiles_.players.at(next.active))
        return finish(Status::Ok);

    InputMap map;
    Compiled candidate;
    const auto status = Build(next.players.at(next.active), map, candidate);
    if (status != Status::Ok) return finish(status);
    if (!actions_.CompatibleControls(candidate.actions)) return finish(Status::InvalidControl);
    if (!Save(next)) return finish(Status::StorageError);
    actions_.ReplaceControls(std::move(candidate.actions));
    primary_ = std::move(candidate.primary);
    effective_ = std::move(map);
    profiles_ = std::move(next);
    ++revision_;
    return finish(Status::Ok);
}
} // namespace SagaRuntimeApp
