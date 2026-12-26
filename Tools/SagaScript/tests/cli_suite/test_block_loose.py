# SPDX-License-Identifier: MPL-2.0
"""Blocks with no event above them. They stay in the behavior's C# file as
comment lines at the end of its class, under a line that marks them, so the
file builds and the game runs without them; the blocks canvas shows them as
a loose stack, takes blocks onto it and gives them back to an event."""

from __future__ import annotations

import tempfile
from pathlib import Path

from .test_language_service import BLOCK_STUBS, _request, _run, _sha256_text


SOURCE = (
    "public sealed class Lift : SagaBehavior\n"
    "{\n"
    "    public float Speed = 2;\n"
    "\n"
    "    public override void OnUpdate(float deltaTime)\n"
    "    {\n"
    "        // Goes up.\n"
    "        Self.Move(0, Speed, 0);\n"
    "        Self.Rotate(0, 90, 0);\n"
    "    }\n"
    "\n"
    "    // Saga: blocks with no event (not run) 3\n"
    "    // Self.Move(1, 0, 0);\n"
    "    // if (Speed > 1)\n"
    "    // {\n"
    "    //     Self.Rotate(0, 45, 0);\n"
    "    // }\n"
    "}\n"
)


def _plan(operations: dict[int, dict], source: str) -> tuple[dict, dict]:
    with tempfile.TemporaryDirectory(prefix="sagascript-loose-") as temporary:
        root = Path(temporary).resolve()
        text = source + BLOCK_STUBS
        identity = {"documentId": "lift", "documentVersion": 1}
        exact = {"sourceText": text, "sourceHash": _sha256_text(text)}
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, **identity, payload={"path": str(root / "Lift.cs"), "text": text}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
        ]
        for request_id, operation in operations.items():
            messages.append(_request(request_id, "blocks/plan", root, **identity,
                                     payload={**exact, "operation": operation}))
        messages.append(_request(90, "shutdown", root))
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses}
        return by_id[4]["payload"], by_id


def _candidate(by_id: dict, request_id: int) -> str:
    payload = by_id[request_id]["payload"]
    assert payload["accepted"] is True, (request_id, payload["diagnostics"])
    return payload["candidateText"].removesuffix(BLOCK_STUBS)


def test_loose_blocks_are_comment_lines_shown_as_a_stack() -> None:
    projection, by_id = _plan({
        10: {"kind": "move", "blockId": "Lift/OnUpdate/0", "parentId": "Lift/@loose/+", "index": 0},
        11: {"kind": "move", "blockId": "Lift/@loose/3/0", "parentId": "Lift/OnUpdate", "index": 0},
        12: {"kind": "move", "blockId": "Lift/@loose/3", "parentId": "Lift/OnUpdate", "index": 2},
        13: {"kind": "insert", "parentId": "Lift/@loose/+", "templateId": "motion.rotate"},
        14: {"kind": "insert", "parentId": "Lift/@loose/3", "index": 1, "templateId": "motion.rotate"},
        15: {"kind": "delete", "blockId": "Lift/@loose/3/1"},
        16: {"kind": "delete", "blockId": "Lift/@loose/3"},
        17: {"kind": "setSlot", "blockId": "Lift/@loose/3/0", "slot": 0, "value": "5"},
        18: {"kind": "move", "blockId": "Lift/OnUpdate/1", "parentId": "Lift/@loose/3", "index": 1},
    }, SOURCE)

    lift = projection["behaviors"][0]
    [stack] = lift["loose"]
    assert stack["id"] == "Lift/@loose/3" and stack["number"] == 3
    assert stack["startLine"] == 12 and stack["endLine"] == 17
    move, branch = stack["blocks"]
    assert move["id"] == "Lift/@loose/3/0" and move["templateId"] == "motion.move"
    assert move["startLine"] == 13, "the lines are those of the file, not of the comment"
    assert branch["container"] is True and branch["startLine"] == 14 and branch["endLine"] == 17
    assert branch["bodies"][0]["blocks"][0]["startLine"] == 16

    # An event's block dropped on the empty canvas becomes a new stack of
    # comment lines, its note with it; the file still builds.
    detached = _candidate(by_id, 10)
    assert "        // Goes up.\n        Self.Move(0, Speed, 0);" not in detached
    assert detached.endswith(
        "    // }\n"
        "\n"
        "    // Saga: blocks with no event (not run) 4\n"
        "    // // Goes up.\n"
        "    // Self.Move(0, Speed, 0);\n"
        "}\n")

    # Back under an event the lines are C# again, indented to fit.
    attached = _candidate(by_id, 11)
    assert "    public override void OnUpdate(float deltaTime)\n    {\n        Self.Move(1, 0, 0);\n" in attached
    assert "    // Self.Move(1, 0, 0);\n" not in attached and "(not run) 3\n    // if (Speed > 1)" in attached

    # The whole stack goes back, and its marking line with it.
    whole = _candidate(by_id, 12)
    assert "Saga: blocks with no event" not in whole
    assert ("        Self.Rotate(0, 90, 0);\n        Self.Move(1, 0, 0);\n        if (Speed > 1)\n"
            "        {\n            Self.Rotate(0, 45, 0);\n        }\n    }\n}\n") in whole

    # A palette block dropped on the empty canvas, or on a stack.
    assert "(not run) 4\n    // Self.Rotate(" in _candidate(by_id, 13)
    assert "    // Self.Move(1, 0, 0);\n    // Self.Rotate(" in _candidate(by_id, 14)

    assert "// if (Speed > 1)" not in _candidate(by_id, 15)
    assert "Saga: blocks with no event" not in _candidate(by_id, 16)

    # Changing a block that does not run waits until it is under an event.
    refused = by_id[17]
    assert refused["messageType"] == "error" and refused["payload"]["code"] == "Blocks.NotRun", refused

    moved = _candidate(by_id, 18)
    assert "    // Self.Move(1, 0, 0);\n    // Self.Rotate(0, 90, 0);\n    // if (Speed > 1)\n" in moved
