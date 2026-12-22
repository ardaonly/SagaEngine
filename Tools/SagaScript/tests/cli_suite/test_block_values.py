# SPDX-License-Identifier: MPL-2.0
"""Value blocks: a value box whose C# is a known value shows that value as
a small block, such as "my height position" for Self.Position.Y, and a
condition such as Input.IsPressed("Jump") as a condition block. The C# in
the box stays the source of truth."""

from __future__ import annotations

import tempfile
from pathlib import Path

from .test_language_service import (
    _package_snapshot,
    _request,
    _run,
    _sha256_text,
)


VALUE_SOURCE = (
    "using SagaEngine.Scripting;\n"
    "public sealed class Lab : SagaBehavior\n"
    "{\n"
    "    private float score = 0;\n"
    "\n"
    "    public override void OnUpdate(float deltaTime)\n"
    "    {\n"
    "        if (Input.IsPressed(\"Jump\") && Self.Visible)\n"
    "        {\n"
    "        }\n"
    "        if (DistanceTo(\"Player\") < 2)\n"
    "        {\n"
    "        }\n"
    "        score = MathF.Floor(Self.Position.Y) + 1;\n"
    "        Self.Move(0, (Self.Position.Y), 0);\n"
    "        Log.Info(Shared.Get(\"score\"));\n"
    "    }\n"
    "}\n"
)


def _block(slot: dict) -> tuple[str, bool, list[str]] | None:
    block = slot.get("block")
    return None if block is None else (block["templateId"], block["condition"], [w["x"] for w in block["words"]])


def test_value_boxes_read_as_value_blocks() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-values-") as temporary:
        root = Path(temporary).resolve()
        payload, _ = _package_snapshot(root)
        identity = {"documentId": "lab", "documentVersion": 1}
        exact = {"sourceText": VALUE_SOURCE, "sourceHash": _sha256_text(VALUE_SOURCE)}
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=payload),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Lab.cs"), "text": VALUE_SOURCE}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
            # Editing a box with a value block still edits its C#.
            _request(5, "blocks/plan", root, **identity, payload={**exact, "operation": {
                "kind": "setSlot", "blockId": "Lab/OnUpdate/1", "slot": 0, "value": "DistanceTo(\"Coin\")"}}),
            _request(6, "shutdown", root),
        ]
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses if item["messageType"] != "notification"}
        blocks = by_id[4]["payload"]["behaviors"][0]["events"][0]["blocks"]
        both, near, score, move, say = blocks

        assert both["templateId"] == "control.if-and"
        assert _block(both["slots"][0]) == ("value.pressed", True, ["Jump", "is pressed"])
        assert _block(both["slots"][1]) == ("value.shown", True, ["I am shown"])
        assert near["templateId"] == "control.if-less"
        assert _block(near["slots"][0]) == ("value.distance", False, ["distance to", "Player"])
        # A sum is not one value: it keeps its C#.
        assert all(_block(slot) is None for slot in score["slots"])
        # Brackets around a value do not hide it.
        assert _block(move["slots"][1]) == ("value.my-y", False, ["my height position"])
        assert _block(move["slots"][0]) is None
        assert _block(say["slots"][0]) == ("value.shared", False, ["shared", "score"])

        edited = by_id[5]["payload"]
        assert edited.get("accepted") is True, edited
        assert "        if (DistanceTo(\"Coin\") < 2)\n" in edited["candidateText"]


TESTS = (test_value_boxes_read_as_value_blocks,)
