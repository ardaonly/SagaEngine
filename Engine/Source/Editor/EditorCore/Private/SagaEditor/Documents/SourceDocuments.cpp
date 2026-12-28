// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Documents/SourceDocuments.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <initializer_list>
#include <set>
#include <string_view>
#include <tuple>

namespace SagaEditor
{
namespace
{
std::vector<DocumentDiagnostic> ValidateCSharp(const std::string& text)
{
    if (text.find('\0') != std::string::npos)
        return {{"Script.Source.NulByte", "C# source cannot contain NUL bytes."}};
    return {};
}

std::vector<DocumentDiagnostic> ValidateInputMap(const std::string& text)
{
    using Json = nlohmann::json;
    // The fields the game reads (RuntimePlayContracts.cpp). Contexts, axes
    // and stick settings are part of a valid map, as in Coin Rush Arena;
    // whether a key fits its axis is the game's own check.
    const auto onlyKnown = [](const Json& object, std::initializer_list<std::string_view> known)
    {
        for (const auto& [key, value] : object.items())
            if (std::find(known.begin(), known.end(), key) == known.end()) return false;
        return true;
    };
    const auto filled = [](const Json& object, const char* key)
    {
        return object.contains(key) && object[key].is_string() &&
            !object[key].get_ref<const std::string&>().empty();
    };
    Json root;
    try { root = Json::parse(text); }
    catch (const Json::exception& error) { return {{"Input.JsonInvalid", error.what()}}; }
    if (!root.is_object() || root.value("schemaVersion", -1) != 1 ||
        !filled(root, "inputMapId") ||
        !root.contains("actions") || !root["actions"].is_array() ||
        !onlyKnown(root, {"schemaVersion", "inputMapId", "actions", "contexts", "interactions"}) ||
        (root.contains("contexts") && !root["contexts"].is_array()) ||
        (root.contains("interactions") && !root["interactions"].is_array()))
        return {{"Input.SchemaInvalid", "Input source must use schema version 1 with inputMapId and actions."}};
    std::set<std::string> actionIds;
    std::set<std::tuple<std::string, std::string, std::string>> physicalBindings;
    for (const auto& action : root["actions"])
    {
        if (!action.is_object() ||
            !onlyKnown(action, {"actionId", "displayName", "runtimeRole", "bindings",
                                "context", "consumeInput", "valueType"}) ||
            !action.contains("actionId") || !action["actionId"].is_string() ||
            !action.contains("displayName") || !action["displayName"].is_string() ||
            !action.contains("runtimeRole") || !action["runtimeRole"].is_string() ||
            !action.contains("bindings") || !action["bindings"].is_array() ||
            (action.contains("context") && !filled(action, "context")) ||
            (action.contains("valueType") && !filled(action, "valueType")) ||
            (action.contains("consumeInput") && !action["consumeInput"].is_boolean()))
            return {{"Input.ActionInvalid", "Input actions require actionId, displayName, runtimeRole, and bindings."}};
        const auto actionId = action["actionId"].get<std::string>();
        if (actionId.empty() || !actionIds.insert(actionId).second)
            return {{"Input.ActionDuplicate", "Input action identities must be non-empty and unique."}};
        if (action["displayName"].get_ref<const std::string&>().empty() ||
            action["runtimeRole"].get_ref<const std::string&>().empty())
            return {{"Input.ActionInvalid", "Input action display name and runtime role are required."}};
        const auto context = action.value("context", std::string{});
        for (const auto& binding : action["bindings"])
        {
            if (!binding.is_object() ||
                !onlyKnown(binding, {"device", "control", "displayName", "displayLabel",
                                     "direction", "processor"}) ||
                !binding.contains("device") || !binding["device"].is_string() ||
                !binding.contains("control") || !binding["control"].is_string() ||
                !binding.contains("displayName") || !binding["displayName"].is_string() ||
                (binding.contains("direction") && !filled(binding, "direction")) ||
                (binding.contains("processor") && !binding["processor"].is_object()))
                return {{"Input.BindingInvalid", "Physical bindings require device, control, and displayName."}};
            const auto device = binding["device"].get<std::string>();
            const auto control = binding["control"].get<std::string>();
            if (device.empty() || control.empty() ||
                binding["displayName"].get_ref<const std::string&>().empty())
                return {{"Input.BindingInvalid", "Physical binding values cannot be empty."}};
            // One key may serve two actions only when they sit in different contexts.
            if (!physicalBindings.emplace(context, device, control).second)
                return {{"Input.BindingDuplicate", "A physical binding cannot map ambiguously to multiple actions."}};
        }
    }
    return {};
}

#define SAGA_FORWARD_DOCUMENT(ClassName) \
const DocumentSnapshot& ClassName::Snapshot() const noexcept { return text_->Snapshot(); } \
const std::vector<DocumentDiagnostic>& ClassName::Diagnostics() const noexcept { return text_->Diagnostics(); } \
const std::string& ClassName::Text() const noexcept { return text_->Text(); } \
bool ClassName::Load() { return text_->Load(); } \
DocumentSaveStatus ClassName::Save() { return text_->Save(); } \
bool ClassName::Reload() { return text_->Reload(); } \
DocumentExternalChangeState ClassName::CheckExternalChange() { return text_->CheckExternalChange(); } \
DocumentCloseStatus ClassName::RequestClose() const noexcept { return text_->RequestClose(); } \
bool ClassName::CanUndo() const noexcept { return text_->CanUndo(); } \
bool ClassName::CanRedo() const noexcept { return text_->CanRedo(); } \
bool ClassName::Undo() { return text_->Undo(); } \
bool ClassName::Redo() { return text_->Redo(); }
}

ProjectDocument::ProjectDocument(std::filesystem::path sourcePath)
    : text_(std::make_unique<TextDocument>("project:" + sourcePath.filename().string(),
        DocumentKind::Project, std::move(sourcePath), 0, true)) {}
ProjectDocument::~ProjectDocument() = default;
const DocumentSnapshot& ProjectDocument::Snapshot() const noexcept { return text_->Snapshot(); }
const std::vector<DocumentDiagnostic>& ProjectDocument::Diagnostics() const noexcept { return text_->Diagnostics(); }
const std::string& ProjectDocument::Text() const noexcept { return text_->Text(); }
bool ProjectDocument::ReplaceText(std::string text)
{
    if (!text_->ReplaceText(std::move(text))) return false;
    NotifyChanged(); return true;
}
bool ProjectDocument::Load() { const auto result = text_->Load(); if (result) NotifyChanged(); return result; }
DocumentSaveStatus ProjectDocument::Save()
{ const auto result = text_->Save(); if (result == DocumentSaveStatus::Saved) NotifyChanged(); return result; }
bool ProjectDocument::Reload() { const auto result = text_->Reload(); if (result) NotifyChanged(); return result; }
DocumentExternalChangeState ProjectDocument::CheckExternalChange() { return text_->CheckExternalChange(); }
DocumentCloseStatus ProjectDocument::RequestClose() const noexcept { return text_->RequestClose(); }
bool ProjectDocument::CanUndo() const noexcept { return text_->CanUndo(); }
bool ProjectDocument::CanRedo() const noexcept { return text_->CanRedo(); }
bool ProjectDocument::Undo() { const auto result = text_->Undo(); if (result) NotifyChanged(); return result; }
bool ProjectDocument::Redo() { const auto result = text_->Redo(); if (result) NotifyChanged(); return result; }
const DocumentRecoverySnapshot& ProjectDocument::Recovery() const noexcept { return text_->Recovery(); }
void ProjectDocument::FlushRecovery() { text_->FlushRecovery(); }
void ProjectDocument::RestoreDiscardedRecovery() { text_->RestoreDiscardedRecovery(); }
bool ProjectDocument::DiscardOfferedRecovery() { return text_->DiscardOfferedRecovery(); }
bool ProjectDocument::RecoverAsDirtyBuffer()
{ const auto result = text_->RecoverAsDirtyBuffer(); if (result) NotifyChanged(); return result; }
bool ProjectDocument::DiscardRecovery() { return text_->DiscardRecovery(); }
ProjectDocument::ChangeSubscription ProjectDocument::SubscribeChanges(ChangeCallback callback)
{
    if (!callback) return InvalidChangeSubscription;
    const auto subscription = nextSubscription_++;
    callbacks_.emplace(subscription, std::move(callback));
    return subscription;
}
void ProjectDocument::UnsubscribeChanges(ChangeSubscription subscription)
{ callbacks_.erase(subscription); }
void ProjectDocument::NotifyChanged()
{
    const auto callbacks = callbacks_;
    for (const auto& [subscription, callback] : callbacks)
    { (void)subscription; if (callback) callback(); }
}

CSharpSourceDocument::CSharpSourceDocument(std::filesystem::path sourcePath)
    : text_(std::make_unique<TextDocument>("script:" + sourcePath.filename().string(),
        DocumentKind::CSharpSource, std::move(sourcePath), 1, true, ValidateCSharp)) {}
CSharpSourceDocument::~CSharpSourceDocument() = default;
const DocumentSnapshot& CSharpSourceDocument::Snapshot() const noexcept { return text_->Snapshot(); }
const std::vector<DocumentDiagnostic>& CSharpSourceDocument::Diagnostics() const noexcept { return text_->Diagnostics(); }
const std::string& CSharpSourceDocument::Text() const noexcept { return text_->Text(); }
const DocumentRecoverySnapshot& CSharpSourceDocument::Recovery() const noexcept { return text_->Recovery(); }
bool CSharpSourceDocument::ReplaceText(std::string text)
{
    if (!text_->ReplaceText(std::move(text))) return false;
    NotifyChanged(); return true;
}
bool CSharpSourceDocument::ReplaceTextProvisional(
    std::string text,
    const std::function<bool(const CSharpSourceDocument&)>& validateCandidate)
{
    const auto result = text_->ReplaceTextProvisional(std::move(text),
        [this, &validateCandidate]
        { return !validateCandidate || validateCandidate(*this); });
    if (result) NotifyChanged();
    return result;
}
bool CSharpSourceDocument::Load() { const auto result = text_->Load(); if (result) NotifyChanged(); return result; }
DocumentSaveStatus CSharpSourceDocument::Save()
{ const auto result = text_->Save(); if (result == DocumentSaveStatus::Saved) NotifyChanged(); return result; }
bool CSharpSourceDocument::Reload() { const auto result = text_->Reload(); if (result) NotifyChanged(); return result; }
DocumentExternalChangeState CSharpSourceDocument::CheckExternalChange() { return text_->CheckExternalChange(); }
DocumentCloseStatus CSharpSourceDocument::RequestClose() const noexcept { return text_->RequestClose(); }
bool CSharpSourceDocument::CanUndo() const noexcept { return text_->CanUndo(); }
bool CSharpSourceDocument::CanRedo() const noexcept { return text_->CanRedo(); }
bool CSharpSourceDocument::Undo() { const auto result = text_->Undo(); if (result) NotifyChanged(); return result; }
bool CSharpSourceDocument::Redo() { const auto result = text_->Redo(); if (result) NotifyChanged(); return result; }
void CSharpSourceDocument::RestoreDiscardedRecovery() { text_->RestoreDiscardedRecovery(); }
bool CSharpSourceDocument::DiscardOfferedRecovery() { return text_->DiscardOfferedRecovery(); }
bool CSharpSourceDocument::RecoverAsDirtyBuffer()
{ const auto result = text_->RecoverAsDirtyBuffer(); if (result) NotifyChanged(); return result; }
void CSharpSourceDocument::FlushRecovery() { text_->FlushRecovery(); }
bool CSharpSourceDocument::DiscardRecovery()
{ const auto result = text_->DiscardRecovery(); if (result) NotifyChanged(); return result; }
CSharpSourceDocument::ChangeSubscription CSharpSourceDocument::SubscribeChanges(ChangeCallback callback)
{
    if (!callback) return InvalidChangeSubscription;
    const auto subscription = nextSubscription_++;
    callbacks_.emplace(subscription, std::move(callback));
    return subscription;
}
void CSharpSourceDocument::UnsubscribeChanges(ChangeSubscription subscription)
{ callbacks_.erase(subscription); }
void CSharpSourceDocument::NotifyChanged()
{
    const auto callbacks = callbacks_;
    for (const auto& [subscription, callback] : callbacks)
    { (void)subscription; if (callback) callback(); }
}

InputMapDocument::InputMapDocument(std::filesystem::path sourcePath)
    : text_(std::make_unique<TextDocument>("input:" + sourcePath.filename().string(),
        DocumentKind::InputMap, std::move(sourcePath), 1, true, ValidateInputMap)) {}
InputMapDocument::~InputMapDocument() = default;
const DocumentSnapshot& InputMapDocument::Snapshot() const noexcept { return text_->Snapshot(); }
const std::vector<DocumentDiagnostic>& InputMapDocument::Diagnostics() const noexcept { return text_->Diagnostics(); }
const std::string& InputMapDocument::Text() const noexcept { return text_->Text(); }
bool InputMapDocument::ReplaceText(std::string text)
{
    if (!text_->ReplaceText(std::move(text))) return false;
    NotifyChanged(); return true;
}
bool InputMapDocument::Load() { const auto result = text_->Load(); if (result) NotifyChanged(); return result; }
DocumentSaveStatus InputMapDocument::Save()
{ const auto result = text_->Save(); if (result == DocumentSaveStatus::Saved) NotifyChanged(); return result; }
bool InputMapDocument::Reload() { const auto result = text_->Reload(); if (result) NotifyChanged(); return result; }
DocumentExternalChangeState InputMapDocument::CheckExternalChange() { return text_->CheckExternalChange(); }
DocumentCloseStatus InputMapDocument::RequestClose() const noexcept { return text_->RequestClose(); }
bool InputMapDocument::CanUndo() const noexcept { return text_->CanUndo(); }
bool InputMapDocument::CanRedo() const noexcept { return text_->CanRedo(); }
bool InputMapDocument::Undo() { const auto result = text_->Undo(); if (result) NotifyChanged(); return result; }
bool InputMapDocument::Redo() { const auto result = text_->Redo(); if (result) NotifyChanged(); return result; }
const DocumentRecoverySnapshot& InputMapDocument::Recovery() const noexcept { return text_->Recovery(); }
void InputMapDocument::FlushRecovery() { text_->FlushRecovery(); }
void InputMapDocument::RestoreDiscardedRecovery() { text_->RestoreDiscardedRecovery(); }
bool InputMapDocument::DiscardOfferedRecovery() { return text_->DiscardOfferedRecovery(); }
bool InputMapDocument::RecoverAsDirtyBuffer()
{ const auto result = text_->RecoverAsDirtyBuffer(); if (result) NotifyChanged(); return result; }
bool InputMapDocument::DiscardRecovery() { return text_->DiscardRecovery(); }
InputMapDocument::ChangeSubscription InputMapDocument::SubscribeChanges(ChangeCallback callback)
{
    if (!callback) return InvalidChangeSubscription;
    const auto subscription = nextSubscription_++;
    callbacks_.emplace(subscription, std::move(callback));
    return subscription;
}
void InputMapDocument::UnsubscribeChanges(ChangeSubscription subscription)
{ callbacks_.erase(subscription); }
void InputMapDocument::NotifyChanged()
{
    const auto callbacks = callbacks_;
    for (const auto& [subscription, callback] : callbacks)
    { (void)subscription; if (callback) callback(); }
}

#undef SAGA_FORWARD_DOCUMENT

} // namespace SagaEditor
