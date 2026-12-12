# SPDX-License-Identifier: MPL-2.0
"""The blocks a small game is made of: clocks (every N seconds, once after N
seconds), messages between behaviors, values the whole game shares such as a
score, and blocks that find another object by its scene id (near, chase,
face). Each reads back from its C# and inserts C# that compiles."""

from __future__ import annotations

import tempfile
from pathlib import Path

from .test_language_service import (
    BLOCK_STUBS,
    _request,
    _run,
    _sha256_text,
)


GAME_STUBS = BLOCK_STUBS.replace(
    "public virtual void OnStart() { }",
    "protected SharedValues Shared => new(); "
    "protected bool Every(float seconds) => false; protected bool After(float seconds) => false; "
    "protected void Broadcast(string message) { } protected bool Received(string message) => false; "
    "protected bool IsNear(string target, float distance) => false; "
    "protected void Chase(string target, float metersPerSecond) { } protected void Face(string target) { } "
    "public virtual void OnStart() { }",
) + (
    "public sealed class SharedValues { public float Get(string name) => 0; "
    "public bool AtLeast(string name, float value) => false; "
    "public void Set(string name, float value) { } public void Change(string name, float amount) { } }\n"
)

GAME_SOURCE = (
    "public sealed class Coin : SagaBehavior\n"
    "{\n"
    "    public override void OnStart()\n"
    "    {\n"
    "        Shared.Set(\"score\", 0);\n"
    "    }\n"
    "\n"
    "    public override void OnUpdate(float deltaTime)\n"
    "    {\n"
    "        Self.Rotate(0, 90 * deltaTime, 0);\n"
    "        if (IsNear(\"Player\", 1.5f))\n"
    "        {\n"
    "            Shared.Change(\"score\", 1);\n"
    "            Broadcast(\"coin taken\");\n"
    "            Self.Destroy();\n"
    "        }\n"
    "        if (Every(2))\n"
    "        {\n"
    "            Log.Info(\"shine\");\n"
    "        }\n"
    "    }\n"
    "}\n"
    "\n"
    "public sealed class Ghost : SagaBehavior\n"
    "{\n"
    "    public override void OnUpdate(float deltaTime)\n"
    "    {\n"
    "        Chase(\"Player\", 2.5f);\n"
    "        Face(\"Player\");\n"
    "        if (Received(\"coin taken\"))\n"
    "        {\n"
    "            Log.Info(\"faster\");\n"
    "        }\n"
    "        if (After(10))\n"
    "        {\n"
    "            Log.Info(\"awake\");\n"
    "        }\n"
    "        if (Shared.AtLeast(\"score\", 5))\n"
    "        {\n"
    "            Log.Info(\"you win\");\n"
    "        }\n"
    "    }\n"
    "}\n"
)


def _words(block: dict) -> list[str]:
    return [item["x"] for item in block["words"]]


def test_game_blocks_read_and_insert() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-game-") as temporary:
        root = Path(temporary).resolve()
        source = GAME_SOURCE + GAME_STUBS
        identity = {"documentId": "coin", "documentVersion": 1}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        inserts = {
            10: ("control.every", "Coin/OnStart"),
            11: ("control.after", "Coin/OnStart"),
            12: ("control.received", "Coin/OnStart"),
            13: ("control.if-near", "Coin/OnStart"),
            14: ("control.if-shared", "Coin/OnStart"),
            15: ("motion.chase", "Coin/OnStart"),
            16: ("motion.face", "Coin/OnStart"),
            17: ("game.broadcast", "Coin/OnStart"),
            18: ("variable.shared-set", "Coin/OnStart"),
            19: ("variable.shared-change", "Coin/OnStart"),
        }
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Coin.cs"), "text": source}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
        ]
        for request_id, (template, parent) in inserts.items():
            messages.append(_request(request_id, "blocks/plan", root, **identity, payload={
                **exact, "operation": {"kind": "insert", "parentId": parent, "templateId": template}}))
        messages.append(_request(20, "blocks/plan", root, **identity, payload={
            **exact, "operation": {"kind": "setSlot", "blockId": "Ghost/OnUpdate/0", "slot": 1, "value": "4"}}))
        messages.append(_request(21, "blocks/plan", root, **identity, payload={
            **exact, "operation": {"kind": "setSlot", "blockId": "Coin/OnUpdate/1", "slot": 0, "value": "Goal"}}))
        messages.append(_request(40, "shutdown", root))
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses}

        projection = by_id[4]["payload"]
        behaviors = {item["type"]: item for item in projection["behaviors"]}

        def event(behavior: str, name: str) -> list[dict]:
            return next(item for item in behaviors[behavior]["events"] if item["event"] == name)["blocks"]

        (reset,) = event("Coin", "OnStart")
        assert reset["templateId"] == "variable.shared-set"
        assert _words(reset) == ["set shared", "score", "to", "0"]
        spin, near, every = event("Coin", "OnUpdate")
        assert near["templateId"] == "control.if-near"
        assert _words(near) == ["if near", "Player", "within", "1.5", "meters"]
        assert [item["templateId"] for item in near["children"]] == [
            "variable.shared-change", "game.broadcast", "game.destroy"]
        assert _words(near["children"][1]) == ["broadcast", "coin taken"]
        assert every["templateId"] == "control.every"
        assert _words(every) == ["every", "2", "seconds"]
        chase, face, received, after, won = event("Ghost", "OnUpdate")
        assert chase["templateId"] == "motion.chase"
        assert _words(chase) == ["chase", "Player", "at", "2.5", "meters each second"]
        assert face["templateId"] == "motion.face"
        assert received["templateId"] == "control.received"
        assert _words(received) == ["when I receive", "coin taken"]
        assert after["templateId"] == "control.after"
        assert won["templateId"] == "control.if-shared"
        palette = {item["templateId"]: item for item in projection["palette"]}
        assert palette["control.every"]["container"] is True
        assert palette["control.received"]["category"] == "Control"
        assert palette["game.broadcast"]["category"] == "Game"
        assert palette["variable.shared-change"]["category"] == "Variables"

        def candidate(request_id: int) -> str:
            payload = by_id[request_id]["payload"]
            assert payload["accepted"] is True, (request_id, payload["diagnostics"])
            return payload["candidateText"]

        expected = {
            10: "        if (Every(1))\n        {\n        }\n",
            11: "        if (After(3))\n        {\n        }\n",
            12: "        if (Received(\"start\"))\n        {\n        }\n",
            13: "        if (IsNear(\"Player\", 1))\n        {\n        }\n",
            14: "        if (Shared.AtLeast(\"score\", 10))\n        {\n        }\n",
            15: "        Chase(\"Player\", 3);\n",
            16: "        Face(\"Player\");\n",
            17: "        Broadcast(\"start\");\n",
            18: "        Shared.Set(\"score\", 0);\n",
            19: "        Shared.Change(\"score\", 1);\n",
        }
        for request_id, text in expected.items():
            assert ("        Shared.Set(\"score\", 0);\n" + text + "    }\n") in candidate(request_id), request_id
        assert "        Chase(\"Player\", 4);\n" in candidate(20)
        assert "        if (IsNear(\"Goal\", 1.5f))\n" in candidate(21)


TESTS = (test_game_blocks_read_and_insert,)
