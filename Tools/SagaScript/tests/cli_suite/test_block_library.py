"""Blocks that come from C# itself: library methods, a behavior's own
functions, and the edits that reshape code (duplicate, wrap, take out,
rename, move into a function)."""

from __future__ import annotations

import tempfile
from pathlib import Path

from .test_language_service import (
    BLOCK_STUBS,
    _package_snapshot,
    _request,
    _run,
    _run_in_order,
    _sha256_text,
)


LIBRARY_STUBS = (
    "[System.AttributeUsage(System.AttributeTargets.Method)]\n"
    "public sealed class SagaBlockAttribute : System.Attribute { public SagaBlockAttribute() { } "
    "public SagaBlockAttribute(string label) { } "
    "public string Category { get; init; } = \"\"; public int Level { get; init; } "
    "public string Code { get; init; } = \"\"; public string Description { get; init; } = \"\"; "
    "public bool Hidden { get; init; } }\n"
    "public sealed class Sound { /// <summary>Plays a sound once.</summary>\n"
    "public void Play(float volume, string clip) { } public bool IsPlaying() => false; "
    "private void Mix() { } }\n"
    "public static class Score { [SagaBlock(\"add {points} points\", Category = \"Variables\", Level = 1)] "
    "public static void Add(int points) { } public static void Clear() { } "
    "[SagaBlock(\"broken {missing}\")] public static void Broken(int value) { } "
    "[SagaBlock(Hidden = true)] public static void Secret() { } public static int Total() => 0; }\n"
    "public static class Exit { public static void Now() { } "
    "[SagaBlock(\"end the game\", Category = \"Control\", Code = \"Exit.Now();\")] public static bool Quit() => true; }\n"
    "public abstract class GameBehavior : SagaBehavior { protected Sound Audio => new(); "
    "protected void Shake(float amount) { } }\n"
)

LIBRARY_SOURCE = (
    "public sealed class Player : GameBehavior\n"
    "{\n"
    "    private int lives = 3;\n"
    "    public int Speed = 2;\n"
    "\n"
    "    public override void OnUpdate(float deltaTime)\n"
    "    {\n"
    "        Audio.Play(0.5f, \"jump\");\n"
    "        Score.Add(10);\n"
    "        var step = 1;\n"
    "        if (lives > 0)\n"
    "        {\n"
    "            Shake(step);\n"
    "        }\n"
    "        else\n"
    "        {\n"
    "            Log.Info(\"over\");\n"
    "        }\n"
    "        Heal(2);\n"
    "        for (var i = 0; i < 2; i++)\n"
    "        {\n"
    "            Shake(1);\n"
    "        }\n"
    "    }\n"
    "\n"
    "    private void Heal(int amount)\n"
    "    {\n"
    "        lives += amount;\n"
    "    }\n"
    "}\n"
    "\n"
    "public sealed class Other : SagaBehavior\n"
    "{\n"
    "    public override void OnStart() { }\n"
    "}\n"
)


def test_blocks_from_libraries_functions_and_structure_edits() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-language-") as temporary:
        root = Path(temporary).resolve()
        source = LIBRARY_SOURCE + LIBRARY_STUBS + BLOCK_STUBS
        identity = {"documentId": "player", "documentVersion": 1}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        operations = {
            10: {"kind": "insert", "parentId": "Player/OnUpdate", "templateId": "api:M:Sound.Play(System.Single,System.String)"},
            11: {"kind": "setSlot", "blockId": "Player/OnUpdate/0", "slot": 1, "value": "land"},
            12: {"kind": "insert", "parentId": "Player/OnUpdate", "index": 0, "templateId": "api:M:Exit.Quit"},
            13: {"kind": "insert", "parentId": "Player/OnUpdate", "templateId": "function:Player.Heal"},
            14: {"kind": "insert", "parentId": "Other/OnStart", "templateId": "function:Player.Heal"},
            15: {"kind": "addFunction", "typeName": "Player", "name": "Respawn"},
            16: {"kind": "addFunction", "typeName": "Player", "name": "Heal"},
            17: {"kind": "duplicate", "blockId": "Player/OnUpdate/2"},
            18: {"kind": "duplicate", "blockId": "Player/OnUpdate/0"},
            19: {"kind": "wrap", "blockId": "Player/OnUpdate/1", "templateId": "control.repeat"},
            20: {"kind": "wrap", "blockId": "Player/OnUpdate/1", "templateId": "motion.move"},
            21: {"kind": "unwrap", "blockId": "Player/OnUpdate/3"},
            22: {"kind": "rename", "blockId": "Player/@fields/lives", "name": "health"},
            23: {"kind": "rename", "blockId": "Player/OnUpdate/2", "name": "jump"},
            24: {"kind": "rename", "blockId": "Player/@fields/Speed", "name": "pace"},
            25: {"kind": "rename", "blockId": "Player/OnUpdate/2", "name": "lives"},
            26: {"kind": "insert", "parentId": "Player/OnUpdate", "templateId": "api:M:Score.Add(System.Int32)"},
            27: {"kind": "unwrap", "blockId": "Player/OnUpdate/5"},
            28: {"kind": "wrap", "blockId": "Player/OnUpdate/4", "templateId": "control.if-pressed"},
            29: {"kind": "insert", "parentId": "Player/OnUpdate", "index": 0, "templateId": "function:GameBehavior.Shake"},
            30: {"kind": "extract", "blockId": "Player/OnUpdate/3", "name": "React"},
            31: {"kind": "extract", "blockId": "Player/OnUpdate/2", "name": "Step"},
            32: {"kind": "extract", "blockId": "Player/OnUpdate/1", "name": "Heal"},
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

        projection = by_id[4]["payload"]
        player = projection["behaviors"][0]
        assert player["type"] == "Player"
        update = next(item for item in player["events"] if item["event"] == "OnUpdate")
        play, add, _, _, heal, _ = update["blocks"]
        # Library blocks read in the label's order, whatever the parameter order.
        assert play["templateId"] == "api:M:Sound.Play(System.Single,System.String)"
        assert play["category"] == "Looks" and play["level"] == "High"
        # Found without markup: the words come from the method and its parameters.
        assert [slot["value"] for slot in play["slots"]] == ["0.5", "jump"]
        assert [token["x"] for token in play["words"] if token["t"] == "w"] == ["play", "clip"]
        assert add["templateId"] == "api:M:Score.Add(System.Int32)" and add["level"] == "Low"
        assert heal["templateId"] == "function:Player.Heal"
        assert heal["words"] == [{"t": "w", "x": "heal"}, {"t": "slot", "x": "2", "slot": 0}]
        palette = {item["templateId"]: item for item in projection["palette"]}
        assert palette["api:M:Sound.Play(System.Single,System.String)"]["code"] == "Audio.Play({0}, {1});"
        assert palette["api:M:Sound.Play(System.Single,System.String)"]["label"] == "play {volume} clip {clip}"
        assert palette["api:M:Sound.Play(System.Single,System.String)"]["description"] == "Plays a sound once."
        assert palette["api:M:Score.Clear"]["label"] == "clear" and palette["api:M:Score.Clear"]["code"] == "Score.Clear();"
        # [SagaBlock] only changes the words, category and level.
        assert palette["api:M:Score.Add(System.Int32)"]["label"] == "add {points} points"
        # Methods that return a value, private ones and hidden ones are not blocks on their own.
        assert not {"api:M:Sound.IsPlaying", "api:M:Sound.Mix", "api:M:Score.Secret", "api:M:Score.Total"} & set(palette)
        # A call the built-in blocks already show stays a built-in block.
        assert not any(item["templateId"].startswith("api:M:Entity.") for item in projection["palette"])
        categories = [item["category"] for item in projection["palette"]]
        assert categories == sorted(categories, key=["Control", "Motion", "Looks", "Detect", "Math", "Game", "Variables", "Lists"].index)
        assert palette["api:M:Exit.Quit"]["code"] == "Exit.Now();"
        # A base class in the same file shares its functions with the behaviors that derive from it.
        assert palette["function:GameBehavior.Shake"]["code"] == "Shake({0});"
        assert palette["function:Player.Heal"]["ownerType"] == "Player"
        assert palette["function:Player.Heal"]["library"] == "project"
        assert "api:M:Score.Broken(System.Int32)" not in palette
        assert [item["id"] for item in projection["libraryDiagnostics"]] == ["Blocks.Library.UnknownParameter"]

        def candidate(request_id: int) -> str:
            payload = by_id[request_id]["payload"]
            assert payload["accepted"] is True, (request_id, payload["diagnostics"])
            return payload["candidateText"]

        def error(request_id: int) -> str:
            item = by_id[request_id]
            assert item["messageType"] == "error", item
            return item["payload"]["code"]

        assert "        }\n        Audio.Play(0, \"\");\n    }\n" in candidate(10)
        assert "        Audio.Play(0.5f, \"land\");\n" in candidate(11)
        assert "    {\n        Exit.Now();\n        Audio.Play" in candidate(12)
        assert "        }\n        Heal(0);\n    }\n" in candidate(13)
        assert error(14) == "Blocks.WrongBehavior"
        assert "    private void Respawn()\n    {\n    }\n}\n" in candidate(15)
        assert error(16) == "Blocks.NameTaken"
        assert "        var step = 1;\n        var step2 = 1;\n" in candidate(17)
        assert candidate(18).count("Audio.Play(0.5f, \"jump\");") == 2
        assert ("        for (var i = 0; i < 10; i++)\n        {\n            Score.Add(10);\n"
                "        }\n        var step = 1;\n") in candidate(19)
        assert error(20) == "Blocks.NotAContainer"
        assert error(21) == "Blocks.Unsupported"
        renamed = candidate(22)
        assert "private int health = 3;" in renamed and "health += amount;" in renamed
        assert "if (health > 0)" in renamed and "lives" not in renamed
        assert "var jump = 1;" in candidate(23) and "Shake(jump);" in candidate(23)
        assert error(24) == "Blocks.Unsupported"
        assert error(25) == "Blocks.NameTaken"
        assert "        }\n        Score.Add(0);\n    }\n" in candidate(26)
        assert "        Heal(2);\n        Shake(1);\n    }\n" in candidate(27)
        assert ("        if (Input.IsPressed(\"Jump\"))\n        {\n            Heal(2);\n        }\n"
                in candidate(28))
        assert "    {\n        Shake(0);\n        Audio.Play" in candidate(29)
        extracted = candidate(30)
        assert "        var step = 1;\n        React(step);\n        Heal(2);\n" in extracted
        assert ("    private void React(int step)\n    {\n        if (lives > 0)\n        {\n"
                "            Shake(step);\n        }\n        else\n        {\n            Log.Info(\"over\");\n"
                "        }\n    }\n}\n") in extracted
        assert error(31) == "Blocks.Unsupported"
        assert error(32) == "Blocks.NameTaken"


def test_runtime_bridge_blocks_come_from_the_package_reference() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-library-") as temporary:
        root = Path(temporary).resolve()
        payload, _ = _package_snapshot(root)
        document = root / "Beacon.cs"
        source = (
            "using SagaEngine.Scripting;\n"
            "public sealed class Beacon : SagaBehavior\n"
            "{\n"
            "    public override void OnUpdate(float deltaTime)\n"
            "    {\n"
            "        Self.LookAt(0, 0, 5);\n"
            "        Log.Warn(\"low\");\n"
            "    }\n"
            "}\n"
        )
        identity = {"documentId": "beacon", "documentVersion": 1}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        warn = "api:M:SagaEngine.Scripting.ScriptLogger.Warn(System.String)"
        save = "api:M:SagaEngine.Scripting.ScriptStatePort.TrySetInt32(System.String,System.Int32)"
        toward = ("api:M:SagaEngine.Scripting.GameObject.MoveTowards"
                  "(System.Single,System.Single,System.Single,System.Single)")
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=payload),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(document), "text": source}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
            _request(5, "blocks/plan", root, **identity, payload={**exact, "operation": {
                "kind": "insert", "parentId": "Beacon/OnUpdate", "templateId": save}}),
            _request(6, "blocks/plan", root, **identity, payload={**exact, "operation": {
                "kind": "insert", "parentId": "Beacon/OnUpdate", "templateId": toward}}),
            _request(7, "blocks/plan", root, **identity, payload={**exact, "operation": {
                "kind": "insert", "parentId": "Beacon/OnUpdate", "index": 0,
                "templateId": "api:M:SagaEngine.Scripting.ScriptRuntimePort.RequestExit"}}),
            _request(8, "shutdown", root),
        ]
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses
                 if item["messageType"] != "notification"}
        projection = by_id[4]["payload"]
        assert projection["libraryDiagnostics"] == []
        blocks = projection["behaviors"][0]["events"][0]["blocks"]
        assert [block["templateId"] for block in blocks] == [
            "api:M:SagaEngine.Scripting.GameObject.LookAt(System.Single,System.Single,System.Single)", warn]
        assert [slot["value"] for slot in blocks[0]["slots"]] == ["0", "0", "5"]
        palette = {item["templateId"]: item for item in projection["palette"]}
        assert palette[warn]["code"] == "Log.Warn({0});" and palette[warn]["category"] == "Looks"
        # A block with no words of its own takes them from the method's name
        # and parameters; a High block names the way each number goes.
        assert palette[warn]["label"] == "warn {message}"
        assert palette[warn]["level"] == "Low"
        assert palette[toward]["label"] == "move toward right {x} up {y} back {z} at most {maxDistance} meters"
        assert palette[toward]["category"] == "Motion"
        # Only the project's own references give blocks, never the tool's.
        assert all(key.startswith(("api:M:SagaEngine.Scripting.", "function:"))
                   for key in palette if ":" in key and not key.split(":")[0] in {
                       "control", "motion", "looks", "game", "variable"}), sorted(palette)
        assert palette[warn]["library"] == "SagaScript.RuntimeBridge"
        assert palette[save]["level"] == "Low" and palette[save]["category"] == "Variables"
        assert palette[save]["code"] == "Context.State.TrySetInt32({1}, {0});"

        def candidate(request_id: int) -> str:
            result = by_id[request_id]["payload"]
            assert result["accepted"] is True, (request_id, result["diagnostics"])
            return result["candidateText"]

        assert "        Log.Warn(\"low\");\n        Context.State.TrySetInt32(\"\", 0);\n" in candidate(5)
        assert "        Self.MoveTowards(0, 0, 0, 0);\n    }\n" in candidate(6)
        assert "    {\n        Context.Runtime.RequestExit();\n        Self.LookAt" in candidate(7)


def test_physics_package_blocks_read_in_both_levels() -> None:
    """com.saga.physics: everyday blocks, the low level under them, and questions as if blocks."""
    with tempfile.TemporaryDirectory(prefix="sagascript-physics-") as temporary:
        root = Path(temporary).resolve()
        payload, _ = _package_snapshot(root, extra_modules={
            "com.saga.physics": ["physics.highlevel", "physics.lowlevel"],
        })
        document = root / "Crate.cs"
        source = (
            "using SagaEngine.Scripting;\n"
            "public sealed class Crate : SagaBehavior\n"
            "{\n"
            "    private readonly BodyList near = new(128);\n"
            "    public override void OnUpdate(float deltaTime)\n"
            "    {\n"
            "        if (Physics.IsOnGround())\n"
            "        {\n"
            "            Physics.Jump(2);\n"
            "        }\n"
            "        Bodies.FindNear(5, near);\n"
            "        Bodies.AddImpulse(near, new Vector3(0, 1, 0));\n"
            "    }\n"
            "}\n"
        )
        identity = {"documentId": "crate", "documentVersion": 1}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        prefix = "api:M:SagaEngine.Scripting."
        jump = prefix + "ScriptPhysics.Jump(System.Single)"
        ground = prefix + "ScriptPhysics.IsOnGround"
        near = prefix + "ScriptBodies.FindNear(System.Single,SagaEngine.Scripting.BodyList)"
        impulse = prefix + "ScriptBodies.AddImpulse(SagaEngine.Scripting.BodyList,SagaEngine.Scripting.Vector3)"
        explode = prefix + "ScriptPhysics.Explode(System.Single,System.Single)"
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=payload),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(document), "text": source}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
            _request(5, "blocks/plan", root, **identity, payload={**exact, "operation": {
                "kind": "insert", "parentId": "Crate/OnUpdate", "templateId": ground}}),
            _request(6, "shutdown", root),
        ]
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses
                 if item["messageType"] != "notification"}
        projection = by_id[4]["payload"]
        assert projection["libraryDiagnostics"] == []
        palette = {item["templateId"]: item for item in projection["palette"]}
        for template in (jump, ground, near, impulse, explode):
            assert palette[template]["category"] == "Physics", (template, palette[template])
        assert palette[jump]["label"] == "jump {meters} meters high" and palette[jump]["level"] == "High"
        assert palette[jump]["code"] == "Physics.Jump({0});"
        # Only blocks with a low-level alternative name it in the projection.
        assert palette[jump]["faster"] == "Bodies.SetVelocity"
        assert "faster" not in palette[near]
        assert palette[near]["level"] == "Low" and palette[impulse]["level"] == "Low"
        # One block for one job: freeze and unfreeze, sleep and wake are one block each.
        freeze, unfreeze = prefix + "ScriptPhysics.Freeze", prefix + "ScriptPhysics.Unfreeze"
        sleep, wake = prefix + "ScriptBodies.Sleep", prefix + "ScriptBodies.Wake"
        assert (palette[freeze]["family"], palette[unfreeze]["family"]) == (freeze, freeze)
        assert [item["x"] for item in palette[unfreeze]["words"]] == ["unfreeze", "me"]
        assert (palette[wake]["family"], palette[wake]["choice"]) == (sleep, "wake up")
        # A question is an if block with a body.
        assert palette[ground]["container"] is True
        assert palette[ground]["code"] == "if (Physics.IsOnGround())\n{\n}"
        # Launching, pushing, pulling, spinning, braking and gravity are everyday blocks too.
        for name, label in (("Launch(System.Single)", "launch up with strength {strength}"),
                            ("Spin(System.Single)", "spin at {degreesPerSecond} degrees a second"),
                            ("Stop", "stop moving"),
                            ("SlowDown(System.Single)", "slow down by {percent} percent"),
                            ("SetGravity(System.Single)", "fall with {percent} percent gravity"),
                            ("PushAwayFrom(System.String,System.Single)",
                             "push away from {target} with strength {strength}"),
                            ("Pull(System.Single,System.Single)",
                             "pull bodies within {radius} meters toward me with strength {strength}")):
            item = palette[prefix + "ScriptPhysics." + name]
            assert item["label"] == label and item["level"] == "High" and item["category"] == "Physics"
            assert item["container"] is False, (name, item)
        # Pushing forward, back, left and right is one block with the way to pick.
        forward = prefix + "ScriptPhysics.PushForward(System.Single)"
        for name, way in (("PushForward", "forward"), ("PushBack", "back"),
                          ("PushLeft", "left"), ("PushRight", "right")):
            item = palette[prefix + "ScriptPhysics." + name + "(System.Single)"]
            assert (item["family"], item["choice"]) == (forward, way), (name, item)
            assert item["code"] == "Physics." + name + "({0});"
        for name, code in (("IsFasterThan(System.Single)", "Physics.IsFasterThan({0})"),
                           ("IsFalling", "Physics.IsFalling()"),
                           ("IsStill", "Physics.IsStill()"),
                           ("IsFrozen", "Physics.IsFrozen()")):
            item = palette[prefix + "ScriptPhysics." + name]
            assert item["container"] is True, (name, item)
            assert item["code"] == "if (" + code + ")\n{\n}", (name, item["code"])
        # A command that only reports whether it worked is a command, not an if block.
        for name in ("Sleep", "Wake", "SetLayers(System.UInt32)", "SetGravityScale(System.Single)",
                     "AddForceAtPoint(SagaEngine.Scripting.Vector3,SagaEngine.Scripting.Vector3)"):
            item = palette[prefix + "ScriptBodies." + name]
            assert item["container"] is False and not item["code"].startswith("if ("), (name, item)
        torque = palette[prefix + "ScriptBodies.AddTorque(SagaEngine.Scripting.BodyList,SagaEngine.Scripting.Vector3)"]
        # Its label names the torque before the bodies, and the call takes the bodies first.
        assert torque["level"] == "Low" and torque["code"] == "Bodies.AddTorque({1}, {0});"
        # The categories keep their order, with Physics after Variables.
        categories = [item["category"] for item in projection["palette"]]
        order = ["Events", "Control", "Motion", "Looks", "Detect", "Math", "Game", "Variables", "Lists", "Physics", "Code"]
        assert categories == sorted(categories, key=order.index)
        blocks = projection["behaviors"][0]["events"][0]["blocks"]
        assert [block["templateId"] for block in blocks] == [ground, near, impulse]
        assert blocks[0]["bodies"][0]["blocks"][0]["templateId"] == jump
        candidate = by_id[5]["payload"]
        assert candidate["accepted"] is True, candidate["diagnostics"]
        assert "        if (Physics.IsOnGround())\n        {\n        }\n" in candidate["candidateText"]


def test_multiplayer_package_asks_its_questions_as_blocks() -> None:
    """com.saga.net: where the code runs and who is playing, as if blocks."""
    with tempfile.TemporaryDirectory(prefix="sagascript-net-") as temporary:
        root = Path(temporary).resolve()
        payload, _ = _package_snapshot(root, extra_modules={"com.saga.net": ["net.highlevel"]})
        document = root / "Round.cs"
        source = (
            "using SagaEngine.Scripting;\n"
            "public sealed class Round : SagaBehavior\n"
            "{\n"
            "    public override void OnUpdate(float deltaTime)\n"
            "    {\n"
            "        if (Game.OnServer())\n"
            "        {\n"
            "        }\n"
            "    }\n"
            "}\n"
        )
        identity = {"documentId": "round", "documentVersion": 1}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=payload),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(document), "text": source}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
            _request(5, "shutdown", root),
        ]
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses
                 if item["messageType"] != "notification"}
        projection = by_id[4]["payload"]
        assert projection["libraryDiagnostics"] == []
        palette = {item["templateId"]: item for item in projection["palette"]}
        prefix = "api:M:SagaEngine.Scripting."
        for name, code in (("ScriptGame.OnServer", "Game.OnServer()"),
                           ("ScriptGame.OnPlayerScreen", "Game.OnPlayerScreen()"),
                           ("ScriptGame.Online", "Game.Online()"),
                           ("ScriptGame.HasPlayers(System.Int32)", "Game.HasPlayers({0})"),
                           ("ScriptGame.HasFewerPlayers(System.Int32)", "Game.HasFewerPlayers({0})"),
                           ("SagaScript.IsMine", "IsMine()"),
                           ("SagaScript.IsPlayerMoved", "IsPlayerMoved()")):
            item = palette[prefix + name]
            assert item["category"] == "Game" and item["container"] is True, (name, item)
            assert item["code"] == "if (" + code + ")\n{\n}", (name, item["code"])
        # Messages and words that cross the network, and handing an object back.
        for name, label, code in (
                ("SagaScript.SendToEveryone(System.String)", "send {message} to every player",
                 "SendToEveryone({0});"),
                ("SagaScript.SendToServer(System.String)", "send {message} to the server", "SendToServer({0});"),
                ("SagaScript.SayToEveryone(System.String,System.Single)", "say {message} on every screen",
                 "SayToEveryone({0});"),
                ("SagaScript.GiveBackToServer", "give this object back to the server", "GiveBackToServer();")):
            item = palette[prefix + name]
            assert item["category"] == "Game" and item["container"] is False, (name, item)
            assert (item["label"], item["code"]) == (label, code), (name, item)
        blocks = projection["behaviors"][0]["events"][0]["blocks"]
        assert [block["templateId"] for block in blocks] == [prefix + "ScriptGame.OnServer"]


def test_ui_package_shows_the_game_screen_as_blocks() -> None:
    """com.saga.ui: words, colors, bars, buttons, a menu, a countdown, a talk box and its low level."""
    with tempfile.TemporaryDirectory(prefix="sagascript-ui-") as temporary:
        root = Path(temporary).resolve()
        # The blocks for one player's screen take a Player, which com.saga.net brings.
        payload, _ = _package_snapshot(root, extra_modules={
            "com.saga.ui": ["ui.highlevel", "ui.lowlevel"], "com.saga.net": ["net.highlevel"]})
        document = root / "Hud.cs"
        source = (
            "using SagaEngine.Scripting;\n"
            "public sealed class Hud : SagaBehavior\n"
            "{\n"
            "    public override void OnUpdate(float deltaTime)\n"
            "    {\n"
            "        Ui.ShowValueTopLeft(\"Coins\", 5);\n"
            "        if (Ui.IsMenuOpen())\n"
            "        {\n"
            "            Ui.ShowButton(\"Jump\");\n"
            "        }\n"
            "    }\n"
            "}\n"
        )
        identity = {"documentId": "hud", "documentVersion": 1}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=payload),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(document), "text": source}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
            _request(5, "shutdown", root),
        ]
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses
                 if item["messageType"] != "notification"}
        projection = by_id[4]["payload"]
        assert projection["libraryDiagnostics"] == []
        palette = {item["templateId"]: item for item in projection["palette"]}
        prefix = "api:M:SagaEngine.Scripting.ScriptUi."
        for name, label, code in (
                ("Message(System.String,System.Single)", "show {text} on screen for {seconds} seconds",
                 "Ui.Message({0}, {1});"),
                ("ShowTitle(System.String)", "show the title {text}", "Ui.ShowTitle({0});"),
                ("HideTitle", "hide the title", "Ui.HideTitle();"),
                ("ShowBar(System.String,System.Single)", "show the bar {name} at {percent} percent",
                 "Ui.ShowBar({0}, {1});"),
                ("OpenMenu(System.String)", "open the menu {title}", "Ui.OpenMenu({0});"),
                ("Clear", "clear the screen", "Ui.Clear();")):
            item = palette[prefix + name]
            assert item["category"] == "Looks" and item["container"] is False, (name, item)
            assert (item["label"], item["code"]) == (label, code), (name, item)
        # A corner, a value in a corner and a button are one block each, with the place or the act to pick.
        corner = prefix + "ShowTopLeft(System.String)"
        for name, where in (("ShowTopLeft", "top left"), ("ShowTopRight", "top right"),
                            ("ShowBottomLeft", "bottom left"), ("ShowBottomRight", "bottom right")):
            assert (palette[prefix + name + "(System.String)"]["family"],
                    palette[prefix + name + "(System.String)"]["choice"]) == (corner, where)
        value = prefix + "ShowValueTopLeft(System.String,System.Single)"
        assert palette[prefix + "ShowValueBottomRight(System.String,System.Single)"]["family"] == value
        button, hide = prefix + "ShowButton(System.String)", prefix + "HideButton(System.String)"
        assert (palette[hide]["family"], palette[hide]["choice"]) == (button, "hide")
        menu = palette[prefix + "IsMenuOpen"]
        assert menu["container"] is True and menu["code"] == "if (Ui.IsMenuOpen())\n{\n}"
        # Colors and sizes are one block each, with the piece to pick.
        color = prefix + "SetTitleColor(SagaEngine.Scripting.Color)"
        for name, piece in (("SetTitleColor", "title"), ("SetSubtitleColor", "subtitle"),
                            ("SetCornerColor", "corner lines"), ("SetBarColor", "bars")):
            item = palette[prefix + name + "(SagaEngine.Scripting.Color)"]
            assert (item["family"], item["choice"]) == (color, piece), (name, item)
        size = prefix + "SetTitleSize(System.Single)"
        assert palette[prefix + "SetCornerSize(System.Single)"]["family"] == size
        # The countdown, the talk box and one player's screen.
        for name, label, container in (
                ("StartCountdown(System.Single)", "start a countdown from {seconds} seconds", False),
                ("IsCountingDown", "if the countdown is running", True),
                ("CountdownUnder(System.Single)", "if the countdown has less than {seconds} seconds left", True),
                ("Talk(System.String,System.String)", "{name} says {text}", False),
                ("NextLine", "go to the next line", False),
                ("IsTalking", "if someone is talking", True),
                ("MessageTo(System.String,SagaEngine.Scripting.Player,System.Single)",
                 "show {text} to {player} for {seconds} seconds", False),
                ("ShowBarTo(System.String,System.Single,SagaEngine.Scripting.Player)",
                 "show the bar {name} at {percent} percent to {player}", False)):
            item = palette[prefix + name]
            assert item["label"] == label and item["container"] is container, (name, item)
        # The low level opens and fills the project's own screens.
        low = "api:M:SagaEngine.Scripting.ScriptScreens."
        for name, code in (("Show(System.String)", "Screens.Show({0});"),
                           ("Fill(System.String,System.Double)", "Screens.Fill({0}, {1});")):
            item = palette[low + name]
            assert item["level"] == "Low" and item["code"] == code, (name, item)
        assert palette[low + "IsShown(System.String)"]["container"] is True
        # What the Screen object calls to draw them is no block.
        assert prefix + "ShowHere" not in palette
        blocks = projection["behaviors"][0]["events"][0]["blocks"]
        assert [block["templateId"] for block in blocks] == [value, prefix + "IsMenuOpen"]
        assert blocks[1]["bodies"][0]["blocks"][0]["templateId"] == button


def test_physics_blocks_follow_module_changes_without_reopening_source() -> None:
    """The same unsaved C# buffer sees the original, enabled and restored graphs."""
    with tempfile.TemporaryDirectory(prefix="sagascript-block-visibility-") as temporary:
        root = Path(temporary).resolve()
        original, _ = _package_snapshot(root)
        enabled, _ = _package_snapshot(root / "enabled", extra_modules={
            "com.saga.physics": ["physics.highlevel"],
        })
        enabled["canonicalRoot"] = str(root)
        assert enabled["packageGraphHash"] != original["packageGraphHash"]

        source = (
            "using SagaEngine.Scripting;\n"
            "public sealed class Crate : SagaBehavior\n"
            "{\n"
            "    public override void OnUpdate(float deltaTime)\n"
            "    {\n"
            "        Physics.Jump(2);\n"
            "    }\n"
            "}\n"
        )
        identity = {"documentId": "crate", "documentVersion": 7}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        jump = "api:M:SagaEngine.Scripting.ScriptPhysics.Jump(System.Single)"
        low = "api:M:SagaEngine.Scripting.ScriptBodies.FindNear(System.Single,SagaEngine.Scripting.BodyList)"
        insert = {"kind": "insert", "parentId": "Crate/OnUpdate", "templateId": jump}
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=original),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Crate.cs"), "text": source}),
        ]
        for step, snapshot in enumerate((original, enabled, original)):
            start = 4 + step * 4
            if step:
                messages.append(_request(
                    start - 1, "project/reconfigure", root,
                    projectSnapshotIdentity=f"snapshot-{step}",
                    payload={**snapshot, "candidateProjectSnapshotIdentity": f"snapshot-{step + 1}"}))
            current = {**identity, "projectSnapshotIdentity": f"snapshot-{step + 1}"}
            messages.extend([
                _request(start, "blocks/projection", root, **current, payload=exact),
                _request(start + 1, "blocks/plan", root, **current,
                         payload={**exact, "operation": insert}),
                _request(start + 2, "diagnostics", root, **current),
            ])
        messages.append(_request(15, "shutdown", root, projectSnapshotIdentity="snapshot-3"))
        replies = _run_in_order(messages)
        for step in range(3):
            start = 4 + step * 4
            active = step == 1
            projection = replies[start]["payload"]
            assert projection["documentVersion"] == 7
            assert projection["sourceHash"] == exact["sourceHash"]
            assert projection["projectSnapshotIdentity"] == f"snapshot-{step + 1}"
            palette = {item["templateId"] for item in projection["palette"]}
            assert (jump in palette) == active
            assert low not in palette
            plan = replies[start + 1]["payload"]
            if active:
                assert plan["accepted"] and plan["candidateText"].count("Physics.Jump(") == 2
            else:
                assert plan["code"] == "Blocks.UnknownTemplate", plan
            errors = replies[start + 2]["payload"]
            assert any(item["id"] == "Script.PackageVisibility.DisabledModule"
                       and "physics.highlevel" in item["message"] for item in errors) == (not active)


TESTS = (test_blocks_from_libraries_functions_and_structure_edits,
         test_runtime_bridge_blocks_come_from_the_package_reference,
         test_physics_package_blocks_read_in_both_levels,
         test_multiplayer_package_asks_its_questions_as_blocks,
         test_physics_blocks_follow_module_changes_without_reopening_source,
         test_ui_package_shows_the_game_screen_as_blocks)
