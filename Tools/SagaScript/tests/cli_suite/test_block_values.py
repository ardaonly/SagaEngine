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
            # A value block chosen for a box writes its C# there.
            _request(6, "blocks/plan", root, **identity, payload={**exact, "operation": {
                "kind": "setSlot", "blockId": "Lab/OnUpdate/3", "slot": 1, "value": "MathF.Floor(2.5f)"}}),
            _request(7, "shutdown", root),
        ]
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses if item["messageType"] != "notification"}
        blocks = by_id[4]["payload"]["behaviors"][0]["events"][0]["blocks"]
        both, near, score, move, say = blocks

        assert both["templateId"] == "control.if-and"
        assert _block(both["slots"][0]) == ("value.pressed", True, ["Jump", "is", "pressed"])
        # A value block of a family picks its word, and each word keeps the values inside.
        assert [(item["choice"], item["code"]) for item in both["slots"][0]["block"]["choices"]] == [
            ("pressed", "Input.IsPressed(\"Jump\")"), ("held", "Input.IsHeld(\"Jump\")"),
            ("released", "Input.IsReleased(\"Jump\")")]
        assert both["slots"][1]["block"]["choices"] == []
        assert _block(both["slots"][1]) == ("value.shown", True, ["I am shown"])
        assert near["templateId"] == "control.if-less"
        assert _block(near["slots"][0]) == ("value.distance", False, ["distance to", "Player"])
        # Each value inside says where it is in the box's C#, so it can be changed alone.
        assert near["slots"][0]["value"] == "DistanceTo(\"Player\")"
        assert near["slots"][0]["block"]["values"] == [{"start": 11, "length": 8, "kind": "Text"}]
        assert both["slots"][0]["block"]["values"] == [{"start": 16, "length": 6, "kind": "Text"}]
        # A sum is not one value: it keeps its C#.
        assert all(_block(slot) is None for slot in score["slots"])
        # Brackets around a value do not hide it.
        assert _block(move["slots"][1]) == ("value.my-y", False, ["my", "height", "position"])
        assert [item["code"] for item in move["slots"][1]["block"]["choices"]] == [
            "Self.Position.Y", "Self.Position.X", "Self.Position.Z"]
        assert _block(move["slots"][0]) is None
        assert _block(say["slots"][0]) == ("value.shared", False, ["game number", "score"])

        offered = {item["templateId"]: item for item in by_id[4]["payload"]["values"]}
        assert len(offered) == 23
        assert offered["value.floor"]["code"] == "MathF.Floor(2.5f)" and offered["value.floor"]["condition"] is False
        assert [w["x"] for w in offered["value.floor"]["words"]] == ["2.5", "rounded", "down"]
        assert offered["value.pressed"]["condition"] is True
        assert offered["value.near"]["code"] == "IsNear(\"Player\", 3)"
        chosen = by_id[6]["payload"]
        assert chosen.get("accepted") is True, chosen
        assert "        Self.Move(0, MathF.Floor(2.5f), 0);\n" in chosen["candidateText"]

        edited = by_id[5]["payload"]
        assert edited.get("accepted") is True, edited
        assert "        if (DistanceTo(\"Coin\") < 2)\n" in edited["candidateText"]


TESTS = (test_value_boxes_read_as_value_blocks,)
