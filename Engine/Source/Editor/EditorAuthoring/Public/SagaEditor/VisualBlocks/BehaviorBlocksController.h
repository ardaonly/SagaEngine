// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Documents/SourceDocuments.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace SagaEditor
{
class SagaScriptLanguageServiceSession;
class UndoRedoStack;

/// One value in a block, such as the 90 in "turn by 0 90 0".
/// kind is Number, Text, Toggle, Color, Expression (any C# value, such as
/// "90 * deltaTime"), Variable or Name. Not editable when the C# there can
/// only be changed as C#, such as a ref argument.
struct BehaviorBlockSlot final
{
    std::string name;
    std::string kind;
    std::string value;
    bool editable = false;
    /// When the value's C# is a known value, such as Self.Position.Y, the
    /// value block it reads as ("my height position"); empty otherwise.
    /// Its words are w (a word) or value (a value inside it, as text).
    std::string valueBlock;
    bool valueCondition = false; ///< The value block is a condition, such as "Jump is pressed".
    std::vector<std::pair<std::string, std::string>> valueWords; ///< (kind, text) pairs; choice is its picked word.
    /// The words of the value block's family, such as down and up for
    /// "score rounded off", each with the C# it writes in the box.
    struct Choice
    {
        std::string templateId;
        std::string choice;
        std::string code;
    };
    std::vector<Choice> valueChoices;
    /// Each value inside the value block, in the order of its value words:
    /// where it is in value (UTF-16 units, as a QString counts them) and
    /// whether it is Text, a Number or other C# (Expression).
    struct Part
    {
        int start = 0;
        int length = 0;
        std::string kind;
    };
    std::vector<Part> valueParts;
};

/// One piece of a block's header. kind is w (a word), slot (a value box;
/// slot is its index in inputs), choice (the word a block of a family is
/// picked by, such as "held" in "when Jump is held") or, for the C# tokens,
/// kw, num, str, fn, type, var or p.
struct BehaviorBlockToken final
{
    std::string kind;
    std::string text;
    int slot = -1;
};

struct BehaviorBlock;

/// One way a block of a family can work, such as held for "when Jump is
/// pressed". A swap operation with its templateId switches the block to it.
struct BehaviorBlockChoice final
{
    std::string templateId;
    std::string choice;
    int mark = 0; ///< Which picked word of the block this is, counted from 0, for a block with two.
};

/// A variable code at a block can read: a local declared before it, a loop
/// variable, a parameter of its method or a field of its behavior. kind is
/// local, parameter or field; type is the C# type ("var" when it is not known).
struct BehaviorBlockScopeEntry final
{
    std::string name;
    std::string type;
    std::string kind;
};

/// The statements inside a container block: an if's first body (key empty)
/// or its else (key "e"). id is the parent id for blocks added to it.
struct BehaviorBlockBody final
{
    std::string key;
    std::string label;
    std::string id;
    std::vector<BehaviorBlock> blocks;
};

/// One C# statement. Statements that have no block of their own still show
/// their C# tokens, so nothing is hidden.
struct BehaviorBlock final
{
    std::string id;
    std::string templateId;
    std::string category; ///< Events, Control, Motion, Looks, Game, Variables or Code.
    std::string label;
    std::string code;
    std::string level; ///< High for everyday blocks, Low for blocks that show the exact engine call.
    std::vector<BehaviorBlockToken> words;  ///< The header in words, for the label themes.
    std::vector<BehaviorBlockToken> tokens; ///< The header as C#, for the code theme.
    std::vector<BehaviorBlockSlot> inputs;
    std::vector<BehaviorBlockBody> bodies;
    bool container = false;
    std::uint32_t startLine = 0;
    std::uint32_t endLine = 0;
    /// The // lines right above the statement, one per line; empty when it has none.
    /// A note moves, copies and goes away with its block.
    std::string note;
    /// The block as it is copied: its note and its C#, without its indentation.
    /// A paste operation takes it back.
    std::string text;
    std::vector<BehaviorBlockScopeEntry> scope; ///< What the block can read, nearest first.
    /// The blocks of its family, its own among them; empty for a block of its own.
    std::vector<BehaviorBlockChoice> choices;
};

/// One method shown as a hat block: an event such as OnUpdate ("Every
/// frame"), an input action or one of the behavior's own functions.
struct BehaviorBlockEvent final
{
    std::string id; ///< "Door/OnUpdate": the parent id for blocks added to it.
    std::string event;
    std::string label;
    std::string kind; ///< event, action or function.
    std::vector<BehaviorBlock> blocks;
    std::uint32_t startLine = 0;
    std::vector<BehaviorBlockScopeEntry> scope; ///< What a block added at the end can read.
};

/// A field of the behavior; its one slot is its starting value, if it has one.
struct BehaviorBlockVariable final
{
    std::string id; ///< "Door/@fields/Speed".
    std::string name;
    std::string type;
    bool constant = false;
    std::vector<BehaviorBlockSlot> inputs;
    std::uint32_t startLine = 0;
    std::uint32_t endLine = 0;
};

struct BehaviorBlocksType final
{
    std::string type;
    std::vector<BehaviorBlockEvent> events;
    std::vector<std::string> missingEvents;
    std::vector<BehaviorBlockVariable> variables;
    /// Stacks of blocks with no event above them, kept in the C# as comment
    /// lines at the end of the class so they do not run. Each one's id is
    /// "Door/@loose/<number>"; a parent id of "Door/@loose/+" makes a new one.
    std::vector<BehaviorBlockEvent> loose;
    /// The game numbers it reads or changes, by name: values every behavior
    /// and every player shares, such as a score.
    std::vector<std::string> gameNumbers;
};

/// A palette entry; each slot's value is the value it starts with.
struct BehaviorBlockTemplate final
{
    std::string templateId;
    std::string category;
    std::string label;
    std::string code;
    bool container = false;
    std::vector<BehaviorBlockSlot> inputs;
    std::vector<BehaviorBlockToken> words;
    std::vector<BehaviorBlockToken> tokens;
    int bodies = 0;
    /// Where the block comes from: empty for the built-in blocks, "project"
    /// for the project's own code, otherwise the assembly that declares it.
    /// Library blocks are found from the C# methods themselves; [SagaBlock]
    /// only changes their words or hides them.
    std::string library;
    std::string level; ///< High or Low.
    std::string description;
    /// Set for a behavior's own function: the one behavior it can go in.
    std::string ownerType;
    /// For an everyday block, the low-level call that does its work for many
    /// objects at once; the palette names it outside Quick.
    std::string faster;
    /// One block for one job: the templateId of the family's first block,
    /// which the palette shows; the others are picked by their word on the
    /// block. Empty for a block of its own.
    std::string family;
    std::string choice; ///< The word that picks this block in its family.
};

/// A value block a value box can take, such as "distance to Player".
/// code is the C# written in the box when it is chosen.
struct BehaviorBlockValue final
{
    std::string templateId;
    std::string category;
    std::string label;
    std::string code;
    bool condition = false; ///< A condition, such as "Jump is pressed", for an if or a yes or no box.
    std::vector<std::pair<std::string, std::string>> words; ///< (kind, text): w or value.
};

struct BehaviorBlocksProjection final
{
    std::string documentId;
    std::uint64_t documentVersion = 0;
    std::string sourceHash;
    std::vector<BehaviorBlocksType> behaviors;
    std::vector<BehaviorBlockTemplate> palette;
    std::vector<BehaviorBlockValue> values; ///< The value blocks a value box offers.
    /// Why a method marked [SagaBlock] did not become a block, one line each.
    std::vector<std::string> libraryDiagnostics;
    std::string diagnostic; ///< Why there is no projection; empty when there is one.
    [[nodiscard]] bool Succeeded() const noexcept { return diagnostic.empty(); }
};

/// One block edit. kind is setSlot (blockId, slot, value; a field id sets
/// its starting value), insert (parentId, index, templateId, optional
/// values), delete (blockId or field id), move (blockId, parentId, index
/// after the block is taken out), addEvent (typeName, event), addVariable
/// (typeName, name, valueKind Number, Text or Toggle), addFunction
/// (typeName, name), duplicate (blockId), wrap (blockId, templateId of a
/// container such as control.if or control.repeat), unwrap (blockId of a
/// container; its blocks take its place), rename (blockId of a private
/// field or a let block, name) or extract (blockId, name: the block moves
/// into a new function and a call takes its place), setNote (blockId, value:
/// the block's note; empty removes it), paste (parentId, index, value:
/// whole C# statements, such as a block's text) or swap (blockId,
/// templateId of another block of its family; its values and blocks stay).
struct BehaviorBlockOperation final
{
    std::string kind;
    std::string blockId;
    std::string parentId;
    std::string templateId;
    std::string value;
    std::string typeName;
    std::string event;
    std::string name;
    std::string valueKind;
    std::vector<std::string> values;
    int slot = -1;
    std::optional<int> index;
};

/// The block a block id names, or null.
[[nodiscard]] const BehaviorBlock* FindBehaviorBlock(const BehaviorBlocksProjection& projection, std::string_view id);

/// Reads a projection payload from the script tool's blocks/projection.
[[nodiscard]] BehaviorBlocksProjection ParseBehaviorBlocksProjection(const std::string& payloadJson);

/// Blocks as a view of a C# document: the script tool turns the C# into
/// blocks, and every block edit becomes one undoable edit of that C#.
class BehaviorBlocksController final
{
public:
    BehaviorBlocksController(SagaScriptLanguageServiceSession& languageService, UndoRedoStack& journal);
    [[nodiscard]] BehaviorBlocksProjection Project(const CSharpSourceDocument& document);
    /// The same from a copy of the document, so it can run off the UI thread.
    [[nodiscard]] BehaviorBlocksProjection Project(DocumentSnapshot source, std::string sourceText);
    /// Empty on success; otherwise why the edit was refused, and the C# is unchanged.
    [[nodiscard]] std::string Apply(CSharpSourceDocument& document, const BehaviorBlockOperation& operation);

private:
    SagaScriptLanguageServiceSession& languageService_;
    UndoRedoStack& journal_;
};
}
