// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/VisualBlocks/BehaviorBlocksController.h"

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Documents/SourceDocumentTransaction.h"
#include "SagaEditor/Scripting/SagaScriptLanguageServiceSession.h"

#include <nlohmann/json.hpp>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::json;

std::vector<BehaviorBlockSlot> ParseSlots(const Json& slots, const char* valueKey)
{
    std::vector<BehaviorBlockSlot> result;
    for (const auto& slot : slots)
    {
        result.push_back({slot.value("name", std::string{}), slot.value("kind", std::string{}),
            slot.value(valueKey, std::string{}), slot.value("editable", true)});
        if (const auto block = slot.find("block"); block != slot.end() && block->is_object())
        {
            result.back().valueBlock = block->value("templateId", std::string{});
            result.back().valueCondition = block->value("condition", false);
            for (const auto& word : block->value("words", Json::array()))
                result.back().valueWords.emplace_back(word.value("t", std::string{}), word.value("x", std::string{}));
            for (const auto& choice : block->value("choices", Json::array()))
                result.back().valueChoices.push_back({choice.value("templateId", std::string{}),
                    choice.value("choice", std::string{}), choice.value("code", std::string{})});
            for (const auto& part : block->value("values", Json::array()))
                result.back().valueParts.push_back({part.value("start", 0), part.value("length", 0),
                    part.value("kind", std::string{})});
        }
    }
    return result;
}

std::vector<BehaviorBlockToken> ParseTokens(const Json& tokens)
{
    std::vector<BehaviorBlockToken> result;
    for (const auto& token : tokens)
        result.push_back({token.value("t", std::string{}), token.value("x", std::string{}), token.value("slot", -1)});
    return result;
}

std::vector<BehaviorBlockScopeEntry> ParseScope(const Json& scope)
{
    std::vector<BehaviorBlockScopeEntry> result;
    for (const auto& entry : scope)
        result.push_back({entry.value("name", std::string{}), entry.value("type", std::string{}),
            entry.value("kind", std::string{})});
    return result;
}

BehaviorBlock ParseBlock(const Json& block)
{
    BehaviorBlock result;
    result.id = block.value("id", std::string{});
    result.templateId = block.value("templateId", std::string{});
    result.category = block.value("category", std::string{});
    result.label = block.value("label", std::string{});
    result.code = block.value("code", std::string{});
    result.level = block.value("level", std::string{});
    result.words = ParseTokens(block.value("words", Json::array()));
    result.tokens = ParseTokens(block.value("tokens", Json::array()));
    result.inputs = ParseSlots(block.value("slots", Json::array()), "value");
    for (const auto& body : block.value("bodies", Json::array()))
    {
        BehaviorBlockBody parsed{body.value("key", std::string{}), body.value("label", std::string{}),
            body.value("id", std::string{}), {}};
        for (const auto& child : body.value("blocks", Json::array())) parsed.blocks.push_back(ParseBlock(child));
        result.bodies.push_back(std::move(parsed));
    }
    result.container = block.value("container", false);
    result.startLine = block.value("startLine", 0u);
    result.endLine = block.value("endLine", 0u);
    result.note = block.value("note", std::string{});
    result.text = block.value("text", std::string{});
    result.scope = ParseScope(block.value("scope", Json::array()));
    for (const auto& choice : block.value("choices", Json::array()))
        result.choices.push_back({choice.value("templateId", std::string{}), choice.value("choice", std::string{}),
            choice.value("mark", 0)});
    return result;
}

const BehaviorBlock* FindIn(const std::vector<BehaviorBlock>& blocks, std::string_view id)
{
    for (const auto& block : blocks)
    {
        if (block.id == id) return &block;
        for (const auto& body : block.bodies)
            if (const auto* found = FindIn(body.blocks, id)) return found;
    }
    return nullptr;
}

Json OperationJson(const BehaviorBlockOperation& operation)
{
    Json json{{"kind", operation.kind}};
    if (!operation.blockId.empty()) json["blockId"] = operation.blockId;
    if (!operation.parentId.empty()) json["parentId"] = operation.parentId;
    if (!operation.templateId.empty()) json["templateId"] = operation.templateId;
    if (operation.kind == "setSlot") { json["value"] = operation.value; json["slot"] = operation.slot; }
    if (operation.kind == "setNote" || operation.kind == "paste") json["value"] = operation.value;
    if (!operation.typeName.empty()) json["typeName"] = operation.typeName;
    if (!operation.event.empty()) json["event"] = operation.event;
    if (!operation.name.empty()) json["name"] = operation.name;
    if (!operation.valueKind.empty()) json["valueKind"] = operation.valueKind;
    if (!operation.values.empty()) json["values"] = operation.values;
    if (operation.index) json["index"] = *operation.index;
    return json;
}
} // namespace

BehaviorBlocksProjection ParseBehaviorBlocksProjection(const std::string& payloadJson)
{
    BehaviorBlocksProjection result;
    try
    {
        const auto payload = Json::parse(payloadJson);
        result.documentId = payload.value("documentId", std::string{});
        result.documentVersion = payload.value("documentVersion", 0ull);
        result.sourceHash = payload.value("sourceHash", std::string{});
        for (const auto& behavior : payload.value("behaviors", Json::array()))
        {
            BehaviorBlocksType type;
            type.type = behavior.value("type", std::string{});
            for (const auto& event : behavior.value("events", Json::array()))
            {
                BehaviorBlockEvent parsed{event.value("id", std::string{}), event.value("event", std::string{}),
                    event.value("label", std::string{}), event.value("kind", std::string{"event"}), {},
                    event.value("startLine", 0u), ParseScope(event.value("scope", Json::array()))};
                for (const auto& block : event.value("blocks", Json::array())) parsed.blocks.push_back(ParseBlock(block));
                type.events.push_back(std::move(parsed));
            }
            for (const auto& stack : behavior.value("loose", Json::array()))
            {
                BehaviorBlockEvent parsed{stack.value("id", std::string{}), {}, {}, "loose", {},
                    stack.value("startLine", 0u), {}};
                for (const auto& block : stack.value("blocks", Json::array())) parsed.blocks.push_back(ParseBlock(block));
                type.loose.push_back(std::move(parsed));
            }
            for (const auto& name : behavior.value("gameNumbers", Json::array()))
                if (name.is_string()) type.gameNumbers.push_back(name.get<std::string>());
            for (const auto& missing : behavior.value("missingEvents", Json::array()))
                type.missingEvents.push_back(missing.get<std::string>());
            for (const auto& variable : behavior.value("variables", Json::array()))
                type.variables.push_back({variable.value("id", std::string{}), variable.value("name", std::string{}),
                    variable.value("type", std::string{}), variable.value("constant", false),
                    ParseSlots(variable.value("slots", Json::array()), "value"), variable.value("startLine", 0u),
                    variable.value("endLine", 0u)});
            result.behaviors.push_back(std::move(type));
        }
        for (const auto& entry : payload.value("palette", Json::array()))
            result.palette.push_back({entry.value("templateId", std::string{}), entry.value("category", std::string{}),
                entry.value("label", std::string{}), entry.value("code", std::string{}),
                entry.value("container", false), ParseSlots(entry.value("slots", Json::array()), "default"),
                ParseTokens(entry.value("words", Json::array())), ParseTokens(entry.value("tokens", Json::array())),
                entry.value("bodies", 0), entry.value("library", std::string{}), entry.value("level", std::string{}),
                entry.value("description", std::string{}), entry.value("ownerType", std::string{}),
                entry.value("faster", std::string{}), entry.value("family", std::string{}),
                entry.value("choice", std::string{})});
        for (const auto& value : payload.value("values", Json::array()))
        {
            BehaviorBlockValue parsed{value.value("templateId", std::string{}), value.value("category", std::string{}),
                value.value("label", std::string{}), value.value("code", std::string{}), value.value("condition", false),
                {}};
            for (const auto& word : value.value("words", Json::array()))
                parsed.words.emplace_back(word.value("t", std::string{}), word.value("x", std::string{}));
            result.values.push_back(std::move(parsed));
        }
        for (const auto& diagnostic : payload.value("libraryDiagnostics", Json::array()))
            result.libraryDiagnostics.push_back(diagnostic.value("message", std::string{}));
    }
    catch (const Json::exception& error)
    {
        result = {};
        result.diagnostic = std::string("The blocks could not be read: ") + error.what();
    }
    return result;
}

const BehaviorBlock* FindBehaviorBlock(const BehaviorBlocksProjection& projection, std::string_view id)
{
    for (const auto& behavior : projection.behaviors)
    {
        for (const auto& event : behavior.events)
            if (const auto* found = FindIn(event.blocks, id)) return found;
        for (const auto& stack : behavior.loose)
            if (const auto* found = FindIn(stack.blocks, id)) return found;
    }
    return nullptr;
}

BehaviorBlocksController::BehaviorBlocksController(SagaScriptLanguageServiceSession& languageService,
    UndoRedoStack& journal)
    : languageService_(languageService), journal_(journal) {}

BehaviorBlocksProjection BehaviorBlocksController::Project(const CSharpSourceDocument& document)
{
    return Project(document.Snapshot(), document.Text());
}

BehaviorBlocksProjection BehaviorBlocksController::Project(DocumentSnapshot source, std::string text)
{
    if (languageService_.State() != LanguageServiceState::Ready)
        return {.diagnostic = "The C# language service is not ready yet."};
    const Json payload{{"sourceText", text}, {"sourceHash", HashDocumentBytes(text)}};
    const auto response = languageService_.Request("blocks/projection", source, std::nullopt, payload.dump()).get();
    if (!response.Succeeded()) return {.diagnostic = response.errorCode + ": " + response.errorMessage};
    auto projection = ParseBehaviorBlocksProjection(response.payloadJson);
    if (projection.Succeeded() && projection.sourceHash != HashDocumentBytes(text))
        return {.diagnostic = "The C# changed while the blocks were made."};
    return projection;
}

std::string BehaviorBlocksController::Apply(CSharpSourceDocument& document, const BehaviorBlockOperation& operation)
{
    if (languageService_.State() != LanguageServiceState::Ready)
        return "The C# language service is not ready yet.";
    const auto before = document.Text();
    const auto beforeHash = HashDocumentBytes(before);
    const Json payload{{"sourceText", before}, {"sourceHash", beforeHash}, {"operation", OperationJson(operation)}};
    const auto response = languageService_.Request("blocks/plan", document, std::nullopt, payload.dump()).get();
    if (!response.Succeeded()) return response.errorMessage.empty() ? response.errorCode : response.errorMessage;
    try
    {
        const auto plan = Json::parse(response.payloadJson);
        if (!plan.value("accepted", false))
        {
            std::string reason = "This change would break the C#";
            const auto diagnostics = plan.value("diagnostics", Json::array());
            if (!diagnostics.empty()) reason += ": " + diagnostics.front().value("message", std::string{});
            return reason + ".";
        }
        auto candidate = plan.value("candidateText", std::string{});
        const auto candidateHash = plan.value("candidateHash", std::string{});
        if (HashDocumentBytes(candidate) != candidateHash) return "The planned C# did not match its hash.";
        if (HashDocumentBytes(document.Text()) != beforeHash) return "The C# changed while the edit was planned.";
        CSharpDocumentTransaction transaction(document, journal_);
        if (!transaction.ReplaceTextProvisional(std::move(candidate),
                [&](const CSharpSourceDocument& current)
                { return HashDocumentBytes(current.Text()) == candidateHash; },
                "Edit Blocks"))
            return "The C# changed while the edit was planned.";
        return {};
    }
    catch (const Json::exception& error)
    {
        return std::string("The block edit could not be read: ") + error.what();
    }
}
}
