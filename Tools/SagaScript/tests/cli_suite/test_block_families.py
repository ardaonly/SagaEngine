# SPDX-License-Identifier: MPL-2.0
"""One block for one job. Blocks that do the same job in slightly different
ways are one block whose word is picked from a list: "when Jump is pressed"
becomes "when Jump is held" by picking held. Each word still writes its own
C#, compiled against the engine's scripting library, and that C# reads back
as the same block with that word chosen."""

from __future__ import annotations

import tempfile
from pathlib import Path

from .test_language_service import (
    _package_snapshot,
    _request,
    _run,
    _sha256_text,
)


FAMILY_SOURCE = (
    "using SagaEngine.Scripting;\n"
    "public sealed class Lab : SagaBehavior\n"
    "{\n"
    "    private float score = 0;\n"
    "\n"
    "    public override void OnUpdate(float deltaTime)\n"
    "    {\n"
    "        if (Input.IsPressed(\"Jump\"))\n"
    "        {\n"
    "            Log.Info(\"up\");\n"
    "        }\n"
    "        Self.Move(0, 1.5f, 0);\n"
    "        Self.Rotate(0, 90 * Time.Delta, 0);\n"
    "        Self.Position = Self.Position with { Y = 2 };\n"
    "        score = Self.Position.X;\n"
    "        score = MathF.Floor(score);\n"
    "        if (score > 3)\n"
    "        {\n"
    "            Log.Info(\"high\");\n"
    "        }\n"
    "        else\n"
    "        {\n"
    "            Log.Info(\"low\");\n"
    "        }\n"
    "        if (score > 3)\n"
    "        {\n"
    "            Log.Info(\"over\");\n"
    "        }\n"
    "        score += 2;\n"
    "        Copy(\"Coin\");\n"
    "        Self.Destroy();\n"
    "        Log.Info(\"done\");\n"
    "        Self.Position += Vector3.Up * 2;\n"
    "        Self.Visible = false;\n"
    "        World.Find(\"Door\").Color = Color.Green;\n"
    "        Context.State.TrySetBool(\"door\", true);\n"
    "        if (Self.Active)\n"
    "        {\n"
    "        }\n"
    "        if (Self.Active)\n"
    "        {\n"
    "            Log.Info(\"on\");\n"
    "        }\n"
    "        else\n"
    "        {\n"
    "        }\n"
    "    }\n"
    "}\n"
)

# Each block of a family is picked by a word on the block.
FAMILY_WORDS = {
    "control.if-pressed": ["pressed", "held", "released"],
    "motion.move": ["once", "each second"],
    "motion.rotate": ["once", "each second"],
    "motion.set-y": ["height", "side", "depth"],
    "motion.position": ["I, the point", "I, the object", "the object, the point"],
    "detect.my-y": ["height", "side", "depth"],
    "math.round": ["off", "down", "up"],
    "math.sine": ["sine", "cosine"],
    "math.smaller": ["smaller", "larger"],
    "control.if-more": ["is more than", "is less than", "equals"],
    "control.if-and": ["and", "or"],
    "variable.change": ["change", "reduce"],
    "replay.pause": ["pause", "resume"],
    "game.destroy": ["this object", "the touched object", "the object"],
    "game.copy": ["in its place", "at"],
    "control.if": ["then", "then, otherwise"],
    "looks.size-percent": ["evenly", "by axis"],
    "looks.grow": ["grow", "multiply"],
    "motion.face-direction": ["face", "set rotation to"],
    "motion.step": [f"{way}, {often}" for often in ("once", "each second")
                    for way in ("forward", "back", "up", "down", "right", "left")],
    "game.active": ["me", "the object"],
    "looks.visible": ["show, me", "show, the object", "switch, me"],
    "looks.color": ["me, color", "the object, color", "me, color code"],
}

# A library declares its families with [SagaBlock] Family and Choice.
SAVE_BOOL = "api:M:SagaEngine.Scripting.ScriptStatePort.TrySetBool(System.String,System.Boolean)"
SAVE_NUMBER = "api:M:SagaEngine.Scripting.ScriptStatePort.TrySetInt32(System.String,System.Int32)"
SAVE_TEXT = "api:M:SagaEngine.Scripting.ScriptStatePort.TrySetString(System.String,System.String)"

# blockId, the block it becomes, and the C# it then has.
SWAPS = [
    ("Lab/OnUpdate/0", "control.if-held",
     "        if (Input.IsHeld(\"Jump\"))\n        {\n            Log.Info(\"up\");\n        }\n"),
    ("Lab/OnUpdate/1", "motion.glide", "        Self.Move(0, 1.5f * Time.Delta, 0);\n"),
    ("Lab/OnUpdate/2", "motion.rotate", "        Self.Rotate(0, 90, 0);\n"),
    ("Lab/OnUpdate/3", "motion.set-x", "        Self.Position = Self.Position with { X = 2 };\n"),
    ("Lab/OnUpdate/4", "detect.my-z", "        score = Self.Position.Z;\n"),
    ("Lab/OnUpdate/5", "math.ceiling", "        score = MathF.Ceiling(score);\n"),
    ("Lab/OnUpdate/7", "control.if-equals",
     "        if (score == 3)\n        {\n            Log.Info(\"over\");\n        }\n"),
    ("Lab/OnUpdate/8", "variable.reduce", "        score -= 2;\n"),
    ("Lab/OnUpdate/9", "game.copy-at", "        CopyAt(\"Coin\", 0, 1, 0);\n"),
    ("Lab/OnUpdate/10", "game.object-remove", "        World.Find(\"Coin\").Destroy();\n"),
    ("Lab/OnUpdate/12", "motion.step-back", "        Self.Position -= Self.Forward * 2;\n"),
    ("Lab/OnUpdate/13", "game.object-shown", "        World.Find(\"Door\").Visible = false;\n"),
    ("Lab/OnUpdate/14", "looks.color", "        Self.Color = Color.Green;\n"),
    # A block with two words to pick changes by either of them.
    ("Lab/OnUpdate/12", "motion.rise-each-second", "        Self.Position += 2 * Time.Delta * Vector3.Up;\n"),
    ("Lab/OnUpdate/13", "looks.toggle", "        Self.Visible = !Self.Visible;\n"),
    ("Lab/OnUpdate/14", "looks.hex", "        Self.Color = Color.FromHex(\"#1F5EFF\");\n"),
    # A library's family: a value of another kind gives way to the new box's own.
    ("Lab/OnUpdate/15", SAVE_NUMBER, "        Context.State.TrySetInt32(\"door\", 0);\n"),
]


def test_one_block_for_one_job() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-families-") as temporary:
        root = Path(temporary).resolve()
        payload, _ = _package_snapshot(root)
        identity = {"documentId": "lab", "documentVersion": 1}
        exact = {"sourceText": FAMILY_SOURCE, "sourceHash": _sha256_text(FAMILY_SOURCE)}
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=payload),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Lab.cs"), "text": FAMILY_SOURCE}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
        ]
        for offset, (block, template, _) in enumerate(SWAPS):
            messages.append(_request(10 + offset, "blocks/plan", root, **identity, payload={
                **exact, "operation": {"kind": "swap", "blockId": block, "templateId": template}}))
        # Only a block of the same family, and an if keeps its else.
        refused = {
            40: {"kind": "swap", "blockId": "Lab/OnUpdate/0", "templateId": "motion.glide"},
            41: {"kind": "swap", "blockId": "Lab/OnUpdate/11", "templateId": "game.broadcast"},
            42: {"kind": "swap", "blockId": "Lab/OnUpdate/6", "templateId": "control.if-less"},
            # An otherwise part with blocks in it is not thrown away.
            43: {"kind": "swap", "blockId": "Lab/OnUpdate/6", "templateId": "control.if"},
        }
        otherwise = {"kind": "swap", "blockId": "Lab/OnUpdate/16", "templateId": "control.if-else"}
        for request_id, operation in refused.items():
            messages.append(_request(request_id, "blocks/plan", root, **identity,
                                     payload={**exact, "operation": operation}))
        messages.append(_request(44, "blocks/plan", root, **identity, payload={**exact, "operation": otherwise}))
        messages.append(_request(45, "blocks/plan", root, **identity, payload={**exact, "operation": {
            "kind": "swap", "blockId": "Lab/OnUpdate/17", "templateId": "control.if"}}))
        key_edits = [(46, "W"), (47, "Space"), (48, "e")]
        for request_id, key in key_edits:
            messages.append(_request(request_id, "blocks/plan", root, **identity, payload={
                **exact, "operation": {"kind": "setSlot", "blockId": "Lab/OnUpdate/0", "slot": 0, "value": key}}))
        messages.append(_request(50, "shutdown", root))
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses if item["messageType"] != "notification"}

        projection = by_id[4]["payload"]
        palette = {item["templateId"]: item for item in projection["palette"]}
        for head, words in FAMILY_WORDS.items():
            members = [item for item in palette.values() if item.get("family") == head]
            assert sorted(item["choice"] for item in members) == sorted(words), (head, members)
            # The palette's own block of the family shows its word on the block.
            assert {"t": "choice", "x": words[0].split(", ")[0]} in palette[head]["words"], palette[head]["words"]
        assert "family" not in palette["game.say"] and "choice" not in palette["game.say"]
        saves = [palette[item] for item in (SAVE_BOOL, SAVE_NUMBER, SAVE_TEXT)]
        assert [item.get("family") for item in saves] == [SAVE_BOOL] * 3, saves
        assert [item["choice"] for item in saves] == ["yes or no", "number", "text"]
        assert not [item for item in projection.get("libraryDiagnostics", []) if "Family" in item["id"]]

        blocks = projection["behaviors"][0]["events"][0]["blocks"]
        jump = blocks[0]
        assert [item["x"] for item in jump["words"]] == ["when", "Jump", "is", "pressed"]
        assert jump["words"][-1]["t"] == "choice"
        assert jump["choices"] == [
            {"templateId": "control.if-pressed", "choice": "pressed"},
            {"templateId": "control.if-held", "choice": "held"},
            {"templateId": "control.if-released", "choice": "released"},
        ]
        assert [item["x"] for item in blocks[2]["words"]] == ["tip", "0", "turn", "90", "roll", "0", "degrees", "each second"]
        assert [item["x"] for item in blocks[3]["words"]] == ["set my", "height", "position to", "2", "meters"]
        # An if with an otherwise part is the if block with that word picked.
        assert blocks[6]["templateId"] == "control.if-else"
        assert [item["x"] for item in blocks[6]["words"]] == ["if", "score > 3", "then, otherwise"]
        assert [item["choice"] for item in blocks[6]["choices"]] == ["then", "then, otherwise"]
        assert blocks[6]["bodies"][1]["label"] == "otherwise"
        assert [item["x"] for item in blocks[7]["words"]] == ["if", "score", "is more than", "3"]
        assert [item["x"] for item in blocks[8]["words"]] == ["change", "score", "by", "2"]
        assert blocks[11]["choices"] == []
        assert [item["x"] for item in blocks[12]["words"]] == ["move", "up", "2", "meters", "once"]
        assert [(item.get("mark", 0), item["choice"]) for item in blocks[12]["choices"]] == [
            (0, "forward"), (0, "back"), (0, "up"), (0, "down"), (0, "right"), (0, "left"),
            (1, "once"), (1, "each second")]
        assert [(item.get("mark", 0), item["choice"]) for item in blocks[13]["choices"]] == [
            (0, "show"), (0, "switch"), (1, "me"), (1, "the object")]
        assert [item["x"] for item in blocks[13]["words"]] == ["show", "me", "false"]
        assert [item["x"] for item in blocks[14]["words"]] == ["set color of", "the object", "Door", "to", "color", "Green"]
        assert [item["x"] for item in blocks[15]["words"]] == ["show", "yes or no", "true", "on the screen as", "door"]
        assert [item["choice"] for item in blocks[15]["choices"]] == ["yes or no", "number", "text"]

        for offset, (_, template, code_line) in enumerate(SWAPS):
            result = by_id[10 + offset]["payload"]
            assert result.get("accepted") is True, (template, result)
            assert code_line in result["candidateText"], (template, result["candidateText"])
            # Only that block changed.
            assert result["candidateText"].count("\n") == FAMILY_SOURCE.count("\n"), template
        for request_id in refused:
            item = by_id[request_id]
            assert item["messageType"] == "error", item["payload"]
            assert item["payload"]["code"] == ("Blocks.Unsupported" if request_id == 43 else "Blocks.NotAChoice"), item
        added = by_id[44]["payload"]
        assert added.get("accepted") is True, added
        assert ("        if (Self.Active)\n        {\n        }\n        else\n        {\n        }\n        if (Self.Active)\n"
                in added["candidateText"]), added["candidateText"]
        for request_id, key in key_edits:
            edit = by_id[request_id]["payload"]
            assert edit.get("accepted") is True, edit
            assert edit["candidateText"] == FAMILY_SOURCE.replace('Input.IsPressed("Jump")', f'Input.IsPressed("{key}")')
        removed = by_id[45]["payload"]
        assert removed.get("accepted") is True, removed
        assert ("            Log.Info(\"on\");\n        }\n    }\n" in removed["candidateText"]), removed["candidateText"]


TESTS = (test_one_block_for_one_job,)
