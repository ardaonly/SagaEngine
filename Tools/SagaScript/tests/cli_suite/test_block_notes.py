# SPDX-License-Identifier: MPL-2.0
"""What a block carries besides its statement: its note (the // lines right
above it), the variables it can read and its copied C#, and the edits that
use them: write a note, paste copied blocks."""

from __future__ import annotations

import tempfile
from pathlib import Path

from .test_language_service import (
    BLOCK_STUBS,
    _request,
    _run,
    _sha256_text,
)


NOTES_SOURCE = (
    "public sealed class Lamp : SagaBehavior\n"
    "{\n"
    "    private int lit = 0;\n"
    "    public float Speed = 2;\n"
    "\n"
    "    public override void OnUpdate(float deltaTime)\n"
    "    {\n"
    "        // Count the frames\n"
    "        // while the lamp is on.\n"
    "        lit += 1;\n"
    "        var glow = 2;\n"
    "\n"
    "        // Not a note: a blank line follows.\n"
    "\n"
    "        if (lit > 3)\n"
    "        {\n"
    "            Self.Move(glow, 0, 0); // trailing comments are not notes\n"
    "        }\n"
    "        for (var step = 0; step < 2; step++)\n"
    "        {\n"
    "            Log.Info(\"tick\");\n"
    "        }\n"
    "    }\n"
    "\n"
    "    private void Flash()\n"
    "    {\n"
    "        Log.Info(\"flash\");\n"
    "    }\n"
    "}\n"
    "\n"
    "public sealed class Other : SagaBehavior\n"
    "{\n"
    "    public override void OnStart()\n"
    "    {\n"
    "    }\n"
    "}\n"
)


def test_block_notes_scope_and_paste() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-notes-") as temporary:
        root = Path(temporary).resolve()
        source = NOTES_SOURCE + BLOCK_STUBS
        identity = {"documentId": "lamp", "documentVersion": 1}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        operations = {
            10: {"kind": "setNote", "blockId": "Lamp/OnUpdate/1", "value": "How bright\n\nit gets"},
            11: {"kind": "setNote", "blockId": "Lamp/OnUpdate/0", "value": "Counts frames"},
            12: {"kind": "setNote", "blockId": "Lamp/OnUpdate/0", "value": "  "},
            13: {"kind": "move", "blockId": "Lamp/OnUpdate/0", "parentId": "Lamp/OnUpdate", "index": 1},
            14: {"kind": "duplicate", "blockId": "Lamp/OnUpdate/0"},
            15: {"kind": "delete", "blockId": "Lamp/OnUpdate/0"},
            16: {"kind": "move", "blockId": "Lamp/OnUpdate/3/0", "parentId": "Lamp/OnUpdate", "index": 0},
            17: {"kind": "paste", "parentId": "Lamp/OnUpdate/2", "index": 0,
                 "value": "        // copied\n        Log.Info(\"a\");\n        if (lit > 1)\n        {\n"
                          "            Log.Info(\"b\");\n        }\n"},
            18: {"kind": "paste", "parentId": "Lamp/OnUpdate", "value": "} void Escape() {"},
            19: {"kind": "paste", "parentId": "Other/OnStart", "value": "Flash();"},
            20: {"kind": "paste", "parentId": "Lamp/OnUpdate", "value": "Flash();"},
            21: {"kind": "setNote", "blockId": "Lamp/@fields/lit", "value": "x"},
            22: {"kind": "insert", "parentId": "Lamp/OnUpdate/3", "templateId": "control.break"},
            23: {"kind": "insert", "parentId": "Lamp/OnUpdate", "templateId": "control.break"},
            24: {"kind": "insert", "parentId": "Lamp/OnUpdate", "templateId": "variable.reduce"},
            25: {"kind": "extract", "blockId": "Lamp/OnUpdate/0", "name": "Count"},
        }
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Lamp.cs"), "text": source}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
        ]
        for request_id, operation in operations.items():
            messages.append(_request(request_id, "blocks/plan", root, **identity,
                                     payload={**exact, "operation": operation}))
        messages.append(_request(40, "shutdown", root))
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses}

        projection = by_id[4]["payload"]
        lamp = projection["behaviors"][0]
        update = next(item for item in lamp["events"] if item["event"] == "OnUpdate")
        count, glow, branch, loop = update["blocks"]
        # A note is the // lines right above a block; a comment above a blank
        # line or after code on the same line is not.
        assert count["note"] == "Count the frames\nwhile the lamp is on."
        assert glow["note"] == "" and branch["note"] == ""
        assert branch["children"][0]["note"] == ""
        # The copied text carries the note and loses the block's indentation.
        assert count["text"] == "// Count the frames\n// while the lamp is on.\nlit += 1;"
        assert branch["text"] == ("if (lit > 3)\n{\n    Self.Move(glow, 0, 0); // trailing comments are not notes\n}")
        # What each block can read: locals declared before it, loop variables,
        # the event's parameters and the behavior's fields, nearest first.
        assert [item["name"] for item in count["scope"]] == ["deltaTime", "lit", "Speed"]
        assert [item["name"] for item in branch["scope"]] == ["glow", "deltaTime", "lit", "Speed"]
        assert {"name": "glow", "type": "int", "kind": "local"} in branch["scope"]
        assert {"name": "Speed", "type": "float", "kind": "field"} in branch["scope"]
        assert [item["name"] for item in loop["children"][0]["scope"]][:2] == ["step", "glow"]
        assert [item["name"] for item in update["scope"]] == ["glow", "deltaTime", "lit", "Speed"]
        palette = {item["templateId"]: item for item in projection["palette"]}
        assert {"control.if-released", "control.break", "control.continue", "variable.reduce"} <= set(palette)
        assert palette["control.if-released"]["container"] is True
        assert palette["variable.reduce"]["code"] == "{0} -= {1};"

        def candidate(request_id: int) -> str:
            payload = by_id[request_id]["payload"]
            assert payload["accepted"] is True, (request_id, payload["diagnostics"])
            return payload["candidateText"]

        def error(request_id: int) -> str:
            item = by_id[request_id]
            if item["messageType"] == "error":
                return item["payload"]["code"]
            assert item["payload"]["accepted"] is False, item
            return "rejected"

        assert "        lit += 1;\n        // How bright\n        //\n        // it gets\n        var glow = 2;\n" in candidate(10)
        assert "    {\n        // Counts frames\n        lit += 1;\n" in candidate(11)
        assert "    {\n        lit += 1;\n        var glow = 2;\n" in candidate(12)
        # A note moves, copies and goes away with its block.
        assert ("        var glow = 2;\n\n        // Not a note: a blank line follows.\n\n"
                "        // Count the frames\n        // while the lamp is on.\n        lit += 1;\n"
                "        if (lit > 3)\n") in candidate(13)
        assert candidate(14).count("// while the lamp is on.\n        lit += 1;\n") == 2
        assert "    {\n        var glow = 2;\n" in candidate(15) and "Count the frames" not in candidate(15)
        # A block put in front of a block with a note goes above the note.
        assert ("    {\n        Log.Info(\"tick\");\n        // Count the frames\n        // while the lamp is on.\n"
                "        lit += 1;\n") in candidate(16)
        pasted = candidate(17)
        assert ("        if (lit > 3)\n        {\n            // copied\n            Log.Info(\"a\");\n"
                "            if (lit > 1)\n            {\n                Log.Info(\"b\");\n            }\n"
                "            Self.Move(glow") in pasted
        assert error(18) == "Blocks.InvalidCode"
        assert error(19) == "Blocks.WrongBehavior"
        assert "            Log.Info(\"tick\");\n        }\n        Flash();\n    }\n" in candidate(20)
        assert error(21) == "Blocks.Unsupported"
        assert "            Log.Info(\"tick\");\n            break;\n        }\n" in candidate(22)
        assert error(23) == "rejected"
        assert "        lit -= 1;\n    }\n" in candidate(24)
        extracted = candidate(25)
        assert ("    private void Count()\n    {\n        // Count the frames\n        // while the lamp is on.\n"
                "        lit += 1;\n    }\n") in extracted


TESTS = (test_block_notes_scope_and_paste,)
