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
    "protected bool TryAwardNearestPlayer(string name, float amount, float distance) => false; "
    "protected void Chase(string target, float metersPerSecond) { } protected void Face(string target) { } "
    "protected Entity Copy(string target) => new(); "
    "protected Entity CopyAt(string target, float x, float y, float z) => new(); "
    "protected void Walk(float x, float z, float jumpHeight = 0f) { } "
    "protected bool ArriveAtEntry() => false; "
    "protected void WalkWithInput(float metersPerSecond = 5f, float jumpHeight = 1.2f, "
    "string moveAction = \"Move\", string jumpAction = \"Jump\") { } "
    "public virtual void OnStart() { }",
) + (
    "public sealed class SharedValues { public float Get(string name) => 0; "
    "public bool AtLeast(string name, float value) => false; "
    "public void Set(string name, float value) { } public void Change(string name, float amount) { } }\n"
)
GAME_STUBS = GAME_STUBS.replace(
    "public sealed class Entity { ",
    "public sealed class Entity { public bool PlayAnimation(string clip, float speed = 1f) => false; "
    "public void StopAnimation() { } public bool IsPlayingAnimation(string clip) => false; "
    "public bool AnimationEvent(string name) => false; ")
GAME_STUBS = GAME_STUBS.replace(
    "public sealed class WorldPort { ",
    "public sealed class WorldPort { public bool LoadScene(string scene) => false; "
    "public bool LoadScene(string scene, string entry) => false; "
    "public bool RestartScene() => false; ")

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
    "public sealed class Bonus : SagaBehavior\n"
    "{\n"
    "    public override void OnUpdate(float deltaTime)\n"
    "    {\n"
    "        if (TryAwardNearestPlayer(\"stars\", 5, 1.2f)) Self.Destroy();\n"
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
    "\n"
    "public sealed class Spawner : SagaBehavior\n"
    "{\n"
    "    public override void OnStart()\n"
    "    {\n"
    "        Copy(\"Coin\");\n"
    "        CopyAt(\"Coin\", 1, 2.5f, 3);\n"
    "    }\n"
    "}\n"
    "\n"
    "public sealed class Door : SagaBehavior\n"
    "{\n"
    "    public override void OnStart()\n"
    "    {\n"
    "        World.LoadScene(\"Castle\");\n"
    "    }\n"
    "}\n"
    "\n"
    "public sealed class Walker : SagaBehavior\n"
    "{\n"
    "    public override void OnUpdate(float deltaTime)\n"
    "    {\n"
    "        WalkWithInput(6, 1.5f);\n"
    "        Walk(0, -2);\n"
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
        for request_id, template in ((24, "game.copy"), (25, "game.copy-at"),
                                     (26, "motion.walk-input"), (27, "motion.walk"),
                                     (28, "game.load-scene"), (29, "game.restart-scene"),
                                     (30, "game.load-scene-at"), (31, "game.arrive"),
                                     (32, "looks.play-animation"), (33, "looks.stop-animation"),
                                     (34, "control.if-animation"), (35, "control.animation-event"),
                                     (36, "control.award-nearest")):
            messages.append(_request(request_id, "blocks/plan", root, **identity, payload={
                **exact, "operation": {"kind": "insert", "parentId": "Coin/OnStart", "templateId": template}}))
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
        assert _words(reset) == ["set game number", "score", "to", "0"]
        spin, near, every = event("Coin", "OnUpdate")
        assert near["templateId"] == "control.if-near"
        assert _words(near) == ["if near", "Player", "within", "1.5", "meters"]
        assert [item["templateId"] for item in near["children"]] == [
            "variable.shared-change", "game.broadcast", "game.destroy"]
        assert _words(near["children"][1]) == ["send message", "coin taken"]
        assert every["templateId"] == "control.every"
        assert _words(every) == ["every", "2", "seconds"]
        (bonus,) = event("Bonus", "OnUpdate")
        assert bonus["templateId"] == "control.award-nearest"
        assert _words(bonus) == ["increase", "stars", "by", "5", "for the nearest player within", "1.2", "meters, then"]
        assert [item["templateId"] for item in bonus["children"]] == ["game.destroy"]
        chase, face, received, after, won = event("Ghost", "OnUpdate")
        assert chase["templateId"] == "motion.chase"
        assert _words(chase) == ["chase", "Player", "at", "2.5", "meters each second"]
        assert face["templateId"] == "motion.face"
        assert received["templateId"] == "control.received"
        assert _words(received) == ["when I receive", "coin taken"]
        assert after["templateId"] == "control.after"
        assert won["templateId"] == "control.if-shared"
        copy, copy_at = event("Spawner", "OnStart")
        assert copy["templateId"] == "game.copy"
        assert _words(copy) == ["make a copy of", "Coin", "in its place"]
        assert copy_at["templateId"] == "game.copy-at"
        assert _words(copy_at) == ["make a copy of", "Coin", "at", "right", "1", "up", "2.5", "back", "3"]
        (go_to,) = event("Door", "OnStart")
        assert go_to["templateId"] == "game.load-scene"
        assert _words(go_to) == ["go to scene", "Castle"]
        walk_input, walk = event("Walker", "OnUpdate")
        assert walk_input["templateId"] == "motion.walk-input"
        assert _words(walk_input) == ["walk with the move keys at", "6", "and jump", "1.5"]
        assert walk["templateId"] == "motion.walk"
        assert _words(walk) == ["walk right", "0", "back", "-2", "meters each second"]
        palette = {item["templateId"]: item for item in projection["palette"]}
        assert palette["motion.walk-input"]["category"] == "Motion"
        assert palette["control.every"]["container"] is True
        assert palette["control.received"]["category"] == "Control"
        assert palette["game.broadcast"]["category"] == "Game"
        assert palette["game.load-scene"]["category"] == "Game"
        assert palette["game.restart-scene"]["category"] == "Game"
        assert palette["game.load-scene-at"]["category"] == "Game"
        assert palette["game.arrive"]["category"] == "Game"
        assert palette["looks.play-animation"]["category"] == "Looks"
        assert palette["control.animation-event"]["container"] is True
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
            24: "        Copy(\"Coin\");\n",
            25: "        CopyAt(\"Coin\", 0, 1, 0);\n",
            26: "        WalkWithInput(5, 1.2f);\n",
            27: "        Walk(0, -2);\n",
            28: "        World.LoadScene(\"Level2\");\n",
            29: "        World.RestartScene();\n",
            30: "        World.LoadScene(\"House\", \"Front Door\");\n",
            31: "        ArriveAtEntry();\n",
            32: "        Self.PlayAnimation(\"attack\");\n",
            33: "        Self.StopAnimation();\n",
            36: "        if (TryAwardNearestPlayer(\"coins\", 1, 1))\n        {\n        }\n",
            34: "        if (Self.IsPlayingAnimation(\"attack\"))\n        {\n        }\n",
            35: "        if (Self.AnimationEvent(\"hit\"))\n        {\n        }\n",
        }
        for request_id, text in expected.items():
            assert ("        Shared.Set(\"score\", 0);\n" + text + "    }\n") in candidate(request_id), request_id
        assert "        Chase(\"Player\", 4);\n" in candidate(20)
        assert "        if (IsNear(\"Goal\", 1.5f))\n" in candidate(21)


TOUCH_STUBS = GAME_STUBS.replace(
    "public virtual void OnStart() { }",
    "protected bool IsTouching(string target) => false; "
    "public virtual void OnTouch(GameObject other) { } public virtual void OnTouchEnd(GameObject other) { } "
    "public virtual void OnClick() { } "
    "public virtual void OnStart() { }",
) + "public sealed class GameObject { public bool Is(string id) => false; public void Destroy() { } }\n"

TOUCH_SOURCE = (
    "public sealed class Player : SagaBehavior\n"
    "{\n"
    "    public override void OnTouch(GameObject other)\n"
    "    {\n"
    "        if (other.Is(\"Coin\"))\n"
    "        {\n"
    "            Shared.Change(\"score\", 1);\n"
    "            other.Destroy();\n"
    "        }\n"
    "    }\n"
    "\n"
    "    public override void OnUpdate(float deltaTime)\n"
    "    {\n"
    "        if (IsTouching(\"Lava\"))\n"
    "        {\n"
    "            Self.Destroy();\n"
    "        }\n"
    "    }\n"
    "}\n"
)


def test_touch_events_and_blocks() -> None:
    """"When I touch something" is an event with the touched object as
    "other"; blocks ask what it is, remove it, or ask about a touch anywhere."""
    with tempfile.TemporaryDirectory(prefix="sagascript-touch-") as temporary:
        root = Path(temporary).resolve()
        source = TOUCH_SOURCE + TOUCH_STUBS
        identity = {"documentId": "player", "documentVersion": 1}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        operations = {
            10: {"kind": "addEvent", "typeName": "Player", "event": "OnTouchEnd"},
            11: {"kind": "insert", "parentId": "Player/OnTouch", "templateId": "control.if-touched"},
            12: {"kind": "insert", "parentId": "Player/OnTouch", "templateId": "game.destroy-touched"},
            13: {"kind": "insert", "parentId": "Player/OnUpdate", "templateId": "control.if-touching"},
            # Only a touch event has a touched object.
            14: {"kind": "insert", "parentId": "Player/OnUpdate", "templateId": "game.destroy-touched"},
            15: {"kind": "addEvent", "typeName": "Player", "event": "OnClick"},
        }
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Player.cs"), "text": source}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
        ]
        for request_id, operation in operations.items():
            messages.append(_request(request_id, "blocks/plan", root, **identity,
                                     payload={**exact, "operation": operation}))
        messages.append(_request(40, "shutdown", root))
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses}

        player = by_id[4]["payload"]["behaviors"][0]
        assert player["missingEvents"] == ["OnCreate", "OnStart", "OnDestroy", "OnTouchEnd", "OnClick", "OnPlayerJoined", "OnPlayerLeft"]
        events = {item["event"]: item for item in player["events"]}
        assert events["OnTouch"]["label"] == "When I touch something"
        (touched,) = events["OnTouch"]["blocks"]
        assert touched["templateId"] == "control.if-touched"
        assert _words(touched) == ["if the touched object is", "Coin"]
        assert [item["templateId"] for item in touched["children"]] == [
            "variable.shared-change", "game.destroy-touched"]
        (lava,) = events["OnUpdate"]["blocks"]
        assert lava["templateId"] == "control.if-touching"
        assert _words(lava) == ["if touching", "Lava"]

        def candidate(request_id: int) -> str:
            payload = by_id[request_id]["payload"]
            assert payload["accepted"] is True, (request_id, payload["diagnostics"])
            return payload["candidateText"]

        assert "public override void OnTouchEnd(GameObject other)\n    {\n    }" in candidate(10)
        assert "        if (other.Is(\"Coin\"))\n        {\n        }\n    }\n" in candidate(11)
        assert "        other.Destroy();\n    }\n" in candidate(12)
        assert "        if (IsTouching(\"Coin\"))\n        {\n        }\n    }\n" in candidate(13)
        assert by_id[14]["payload"]["accepted"] is False
        # A click is an event of its own, with nothing passed in.
        assert "public override void OnClick()\n    {\n    }" in candidate(15)


def test_replay_round_trips_through_the_game_palette() -> None:
    calls = {
        "replay.record": "Replay.StartRecording();",
        "replay.finish": "Replay.StopRecording();",
        "replay.play": 'Replay.Play("Ghost");',
        "replay.pause": "Replay.Pause();",
        "replay.seek": "Replay.Seek(0);",
        "replay.resume": "Replay.Resume();",
        "replay.stop": "Replay.Stop();",
        "replay.clear": "Replay.Clear();",
        "replay.at-end": "if (Replay.AtEnd())",
    }
    stubs = BLOCK_STUBS.replace("public virtual void OnStart() { }",
        "protected ScriptReplay Replay => new(); public virtual void OnStart() { }") + (
        "public sealed class ScriptReplay { public bool StartRecording() => true; "
        "public bool StopRecording() => true; public bool Play(string ghost) => true; "
        "public bool Pause() => true; public bool Seek(float seconds) => true; "
        "public bool Resume() => true; public void Stop() { } public void Clear() { } "
        "public bool AtEnd() => true; }")
    source = ("public sealed class Run : SagaBehavior\n{\n    public override void OnStart()\n    {\n        " +
              "\n        ".join(calls.values()) + " { }\n    }\n}\n" + stubs)
    with tempfile.TemporaryDirectory(prefix="saga-replay-") as temporary:
        root = Path(temporary).absolute()
        identity = {"documentId": "run", "documentVersion": 1}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Run.cs"), "text": source}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
        ]
        for index, template in enumerate(calls, 10):
            messages.append(_request(index, "blocks/plan", root, **identity, payload={
                **exact, "operation": {"kind": "insert", "parentId": "Run/OnStart", "templateId": template}}))
        messages.append(_request(30, "shutdown", root))
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        payloads = {item["requestId"]: item["payload"] for item in responses}
        behavior = next(item for item in payloads[4]["behaviors"] if item["type"] == "Run")
        blocks = next(event for event in behavior["events"] if event["event"] == "OnStart")["blocks"]
        assert [block["templateId"] for block in blocks] == list(calls)
        for index, code_text in enumerate(calls.values(), 10):
            assert payloads[index]["accepted"], payloads[index]["diagnostics"]
            assert payloads[index]["candidateText"].count(code_text) == 2


TESTS = (test_game_blocks_read_and_insert, test_touch_events_and_blocks,
         test_replay_round_trips_through_the_game_palette)
