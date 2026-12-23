# SPDX-License-Identifier: MPL-2.0
"""Everyday blocks for motion, looks, what an object can detect, math and
lists. Each one inserts C# that compiles against the engine's own scripting
library and reads back from that C# as the same block, with its values in
its boxes."""

from __future__ import annotations

import tempfile
from pathlib import Path

from .test_language_service import (
    _package_snapshot,
    _request,
    _run,
    _sha256_text,
)


LAB_SOURCE = (
    "using SagaEngine.Scripting;\n"
    "public sealed class Lab : SagaBehavior\n"
    "{\n"
    "    private float score = 0;\n"
    "    private readonly List<float> items = new();\n"
    "\n"
    "    public override void OnUpdate(float deltaTime)\n"
    "    {\n"
    "        Log.Info(\"start\");\n"
    "    }\n"
    "}\n"
)

# Each block with the C# it writes when added from the palette.
EXPECTED = {
    "motion.step": "Self.Position += Self.Forward * 1;",
    "motion.step-each-second": "Self.Position += 2 * Time.Delta * Self.Forward;",
    "motion.step-back-each-second": "Self.Position -= 2 * Time.Delta * Self.Forward;",
    "motion.rise-each-second": "Self.Position += 2 * Time.Delta * Vector3.Up;",
    "motion.lower-each-second": "Self.Position += 2 * Time.Delta * Vector3.Down;",
    "motion.shift-each-second": "Self.Position += 2 * Time.Delta * Vector3.Right;",
    "motion.shift-left-each-second": "Self.Position += 2 * Time.Delta * Vector3.Left;",
    "motion.rise": "Self.Position += Vector3.Up * 1;",
    "motion.shift": "Self.Position += Vector3.Right * 1;",
    "motion.step-back": "Self.Position -= Self.Forward * 1;",
    "motion.lower": "Self.Position += Vector3.Down * 1;",
    "motion.shift-left": "Self.Position += Vector3.Left * 1;",
    "motion.slide-to": "Self.MoveTowards(0, 0, 0, 2 * Time.Delta);",
    "motion.go-to-object": "Self.Position = World.Find(\"Player\").Position;",
    "motion.set-x": "Self.Position = Self.Position with { X = 0 };",
    "motion.set-y": "Self.Position = Self.Position with { Y = 0 };",
    "motion.set-z": "Self.Position = Self.Position with { Z = 0 };",
    "motion.face-direction": "Self.Rotation = Self.Rotation with { Y = 90 };",
    "motion.rotation": "Self.Rotation = new Vector3(0, 0, 0);",
    "looks.toggle": "Self.Visible = !Self.Visible;",
    "looks.grow": "Self.Scale += Vector3.One * 0.1f;",
    "looks.size-percent": "Self.Scale = Vector3.One * (100 / 100f);",
    "looks.multiply-size": "Self.Scale *= 2;",
    "looks.opacity": "Self.Color = Self.Color with { A = 0.5f };",
    "looks.blend": "Self.Color = Color.Lerp(Self.Color, Color.Red, 0.1f);",
    "looks.hex": "Self.Color = Color.FromHex(\"#1F5EFF\");",
    "looks.light-brightness": "Self.LightIntensity = 1;",
    "looks.light-color": "Self.LightColor = Color.Yellow;",
    "looks.light-range": "Self.LightRange = 10;",
    "detect.if-exists": "if (World.Find(\"Coin\").Exists)",
    "detect.if-shown": "if (Self.Visible)",
    "detect.if-pushed": "if (Input.Value(\"Throttle\") > 0.5f)",
    "detect.if-ahead": "if (Self.Raycast(Self.Forward, 5, out var hit))",
    "detect.distance": "score = DistanceTo(\"Player\");",
    "detect.game-time": "score = Time.Elapsed;",
    "detect.my-x": "score = Self.Position.X;",
    "detect.my-y": "score = Self.Position.Y;",
    "detect.my-z": "score = Self.Position.Z;",
    "detect.input-value": "score = Input.Value(\"Throttle\");",
    "detect.frame": "score = Time.Frame;",
    "math.random": "score = Random.Range(1, 10);",
    "math.round": "score = MathF.Round(2.5f);",
    "math.floor": "score = MathF.Floor(2.5f);",
    "math.ceiling": "score = MathF.Ceiling(2.5f);",
    "math.absolute": "score = MathF.Abs(-3);",
    "math.square-root": "score = MathF.Sqrt(16);",
    "math.sine": "score = MathF.Sin(90 * MathF.PI / 180f);",
    "math.cosine": "score = MathF.Cos(0 * MathF.PI / 180f);",
    "math.remainder": "score = 7 % 3;",
    "math.clamp": "score = Math.Clamp(5, 0, 10);",
    "math.smaller": "score = MathF.Min(1, 2);",
    "math.larger": "score = MathF.Max(1, 2);",
    "math.multiply": "score *= 2;",
    "math.divide": "score /= 2;",
    "math.length": "score = \"hello\".Length;",
    "math.if-chance": "if (Random.Chance(50 / 100f))",
    "list.add": "items.Add(1);",
    "list.insert": "items.Insert(1 - 1, 1);",
    "list.replace": "items[1 - 1] = 1;",
    "list.remove-at": "items.RemoveAt(1 - 1);",
    "list.remove": "items.Remove(1);",
    "list.clear": "items.Clear();",
    "list.item": "score = items[1 - 1];",
    "list.position": "score = items.IndexOf(1) + 1;",
    "list.count": "score = items.Count;",
    "list.if-has": "if (items.Contains(1))",
    "control.for-each": "foreach (var item in items)",
    "game.object-active": "World.Find(\"Door\").Active = true;",
    "game.object-shown": "World.Find(\"Door\").Visible = true;",
    "game.object-color": "World.Find(\"Door\").Color = Color.Green;",
    "game.object-position": "World.Find(\"Coin\").Position = new Vector3(0, 1, 0);",
    "game.object-remove": "World.Find(\"Coin\").Destroy();",
    "variable.shared-get": "score = Shared.Get(\"score\");",
    "control.while": "while (false)",
    "control.if-not": "if (!Self.Visible)",
    "control.if-and": "if (true && true)",
    "control.if-or": "if (true || false)",
    "control.if-more": "if (Time.Elapsed > 10)",
    "control.if-less": "if (Time.Elapsed < 10)",
    "control.if-equals": "if (Shared.Get(\"score\") == 10)",
}

# Blocks for a text variable, tried in a behavior that has one.
TEXT_EXPECTED = {
    "math.join": "word = string.Concat(\"Score: \", \"10\");",
    "math.letter": "word = \"hello\"[1 - 1].ToString();",
}


def _open_and_project(root: Path, payload: dict, sources: dict[str, str]) -> dict[str, dict]:
    messages = [_request(1, "initialize", root), _request(2, "project/open", root, payload=payload)]
    request_id = 10
    ids: dict[str, int] = {}
    for name, source in sources.items():
        identity = {"documentId": name, "documentVersion": 1}
        messages.append(_request(request_id, "document/open", root, **identity,
                                 payload={"path": str(root / (name + ".cs")), "text": source}))
        messages.append(_request(request_id + 1, "blocks/projection", root, **identity,
                                 payload={"sourceText": source, "sourceHash": _sha256_text(source)}))
        ids[name] = request_id + 1
        request_id += 2
    messages.append(_request(request_id, "shutdown", root))
    responses, stderr, code = _run(messages)
    assert code == 0, stderr
    by_id = {item["requestId"]: item for item in responses if item["messageType"] != "notification"}
    return {name: by_id[request]["payload"] for name, request in ids.items()}


def _last_block(projection: dict) -> dict:
    assert "behaviors" in projection, projection
    return projection["behaviors"][0]["events"][0]["blocks"][-1]


def test_everyday_blocks_compile_and_read_back() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-everyday-") as temporary:
        root = Path(temporary).resolve()
        payload, _ = _package_snapshot(root)
        # Each document has its own behavior, as they share one project.
        text_source = LAB_SOURCE.replace("    private float score = 0;\n", "    private string word = \"\";\n") \
            .replace("class Lab ", "class TextLab ")
        plans: list[tuple[str, str, str, str]] = [
            *((template, "lab", LAB_SOURCE, "Lab") for template in EXPECTED),
            *((template, "text-lab", text_source, "TextLab") for template in TEXT_EXPECTED),
        ]
        messages = [_request(1, "initialize", root), _request(2, "project/open", root, payload=payload)]
        for name, source in (("lab", LAB_SOURCE), ("text-lab", text_source)):
            messages.append(_request(3 if name == "lab" else 4, "document/open", root,
                                     documentId=name, documentVersion=1,
                                     payload={"path": str(root / (name + ".cs")), "text": source}))
        messages.append(_request(5, "blocks/projection", root, documentId="lab", documentVersion=1,
                                 payload={"sourceText": LAB_SOURCE, "sourceHash": _sha256_text(LAB_SOURCE)}))
        for offset, (template, name, source, behavior) in enumerate(plans):
            messages.append(_request(100 + offset, "blocks/plan", root, documentId=name, documentVersion=1, payload={
                "sourceText": source, "sourceHash": _sha256_text(source),
                "operation": {"kind": "insert", "parentId": behavior + "/OnUpdate", "templateId": template}}))
        # A value typed into a box inside a bigger value keeps its meaning.
        size = LAB_SOURCE.replace("        Log.Info(\"start\");\n",
                                  "        Self.Scale = Vector3.One * (100 / 100f);\n").replace("class Lab ", "class Sizer ")
        messages.append(_request(1000, "document/open", root, documentId="size", documentVersion=1,
                                 payload={"path": str(root / "size.cs"), "text": size}))
        messages.append(_request(1001, "blocks/plan", root, documentId="size", documentVersion=1, payload={
            "sourceText": size, "sourceHash": _sha256_text(size),
            "operation": {"kind": "setSlot", "blockId": "Sizer/OnUpdate/0", "slot": 0, "value": "score + 50"}}))
        messages.append(_request(1002, "blocks/plan", root, documentId="lab", documentVersion=1, payload={
            "sourceText": LAB_SOURCE, "sourceHash": _sha256_text(LAB_SOURCE),
            "operation": {"kind": "addVariable", "typeName": "Lab", "name": "names", "valueKind": "TextList"}}))
        messages.append(_request(1003, "shutdown", root))
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses if item["messageType"] != "notification"}

        palette = {item["templateId"]: item for item in by_id[5]["payload"]["palette"]}
        assert set(EXPECTED) | set(TEXT_EXPECTED) <= set(palette)
        assert palette["list.add"]["category"] == "Lists"
        assert palette["math.random"]["category"] == "Math"
        assert palette["detect.if-ahead"]["category"] == "Detect"
        assert palette["detect.if-ahead"]["level"] == "Low" and palette["detect.if-ahead"]["container"] is True
        assert palette["motion.step"]["level"] == "High"
        assert [item["x"] for item in palette["list.add"]["words"]] == ["add", "1", "to", "score"]

        candidates: dict[str, str] = {}
        for offset, (template, _, _, _) in enumerate(plans):
            result = by_id[100 + offset]["payload"]
            assert result.get("accepted") is True, (template, result)
            code_line = {**EXPECTED, **TEXT_EXPECTED}[template]
            assert "        " + code_line + "\n" in result["candidateText"], (template, result["candidateText"])
            candidates[template] = result["candidateText"]
        sized = by_id[1001]["payload"]
        assert sized["accepted"] is True, sized
        assert "Self.Scale = Vector3.One * ((score + 50) / 100f);" in sized["candidateText"]
        listed = by_id[1002]["payload"]
        assert listed["accepted"] is True, listed
        assert "    private readonly List<string> names = new();\n" in listed["candidateText"]

        # Read each candidate back: its last block is the one added.
        projections = _open_and_project(root, payload, {
            template.replace(".", "-"): text.replace("class Lab ", f"class Lab{index} ")
                .replace("class TextLab ", f"class TextLab{index} ")
            for index, (template, text) in enumerate(candidates.items())})
        for template in candidates:
            block = _last_block(projections[template.replace(".", "-")])
            assert block["templateId"] == template, (template, block["templateId"], block["words"])
        slide = _last_block(projections["motion-slide-to"])
        assert [slot["value"] for slot in slide["slots"]] == ["0", "0", "0", "2"]
        step = _last_block(projections["motion-step-each-second"])
        # Which way and how often are two words picked on one block.
        assert [item["x"] for item in step["words"]] == ["move", "forward", "2", "meters", "each second"]
        assert [(item.get("mark", 0), item["choice"]) for item in step["choices"]] == [
            (0, "forward"), (0, "back"), (0, "up"), (0, "down"), (0, "right"), (0, "left"),
            (1, "once"), (1, "each second")]
        blend = _last_block(projections["looks-blend"])
        assert [(slot["kind"], slot["value"]) for slot in blend["slots"]] == [("Color", "Red"), ("Number", "0.1")]
        added = _last_block(projections["list-add"])
        assert [(slot["kind"], slot["value"]) for slot in added["slots"]] == [("Number", "1"), ("Variable", "items")]


TESTS = (test_everyday_blocks_compile_and_read_back,)
