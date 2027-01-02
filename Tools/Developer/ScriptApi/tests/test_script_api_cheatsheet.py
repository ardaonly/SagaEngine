# SPDX-License-Identifier: MPL-2.0

import importlib.util
import json
import pathlib
import sys
import tempfile
import textwrap
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[4]
TOOL = ROOT / "Tools/Developer/ScriptApi/script_api_cheatsheet.py"
SPEC = importlib.util.spec_from_file_location("script_api_cheatsheet", TOOL)
assert SPEC and SPEC.loader
CHEATSHEET = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = CHEATSHEET
SPEC.loader.exec_module(CHEATSHEET)


BASE = """
namespace SagaEngine.Scripting;

public abstract class SagaScript
{
    /// <summary>The object this behavior is attached to.</summary>
    protected GameObject Self => null!;

    /// <summary>Many things at once (com.saga.test low level).</summary>
    protected ScriptBatch Batch => null!;

    private int hidden;

    public virtual void OnUpdate(float deltaTime)
    {
        var text = $"{{not a brace}} {(deltaTime > 0 ? "}" : "{")}";
    }

    /// <summary>True once every <paramref name="seconds"/>: <c>if (Every(2)) { }</c>.</summary>
    protected bool Every(float seconds) => true;
}

public abstract class SagaBehavior : SagaScript
{
}

/// <summary>An object. The Try methods are the low-level form.</summary>
public sealed class GameObject
{
    internal GameObject() { }

    /// <summary>Local position.</summary>
    public Vector3 Position { get; set; }

    /// <summary>Pushes it.</summary>
    [SagaBlock(Level = BlockLevel.Low)]
    public void AddForce(Vector3 force) { }

    [SagaBlock("push me {x} {y} {z}")]
    public void AddForce(float x, float y, float z) { }

    public bool TrySetPosition(float x, float y, float z) => true;

    internal void Secret() { }
}

/// <summary>A point.</summary>
public readonly record struct Vector3(float X, float Y, float Z)
{
    public static Vector3 Up => new(0, 1, 0);
}

/// <summary>Keeps a field the same on every machine.</summary>
[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property)]
public sealed class SyncAttribute : Attribute
{
}

public unsafe struct HostTable
{
    public delegate* unmanaged<long, int> First;
    public delegate* unmanaged<long, int> Second;
}
"""

LOW_FILE = """
namespace SagaEngine.Scripting;

/// <summary>Batch calls.</summary>
public sealed class ScriptBatch
{
    internal ScriptBatch() { }

    public int Push(Vector3 force) => 0;
}
"""

SAMPLE = """
public sealed class Mover : SagaBehavior
{
    public override void OnUpdate(float deltaTime)
    {
        Self.AddForce(0, 10, 0);
        Self.Position = Vector3.Up;
    }
}
"""


class CheatsheetTests(unittest.TestCase):
    def build(self):
        folder = pathlib.Path(self.enterContext(tempfile.TemporaryDirectory()))
        source = folder / "Bridge"
        samples = folder / "Samples"
        source.mkdir()
        samples.mkdir()
        (source / "SagaScript.cs").write_text(textwrap.dedent(BASE), encoding="utf-8")
        (source / "BatchLowLevel.cs").write_text(textwrap.dedent(LOW_FILE), encoding="utf-8")
        (samples / "Mover.cs").write_text(textwrap.dedent(SAMPLE), encoding="utf-8")
        types = CHEATSHEET.build(source, [samples])
        return {info.full_name: info for info in types}, folder

    def member(self, types, type_name, name, level=None):
        matches = [m for m in types[type_name].members if m.name == name and (level is None or m.level == level)]
        self.assertTrue(matches, f"{type_name}.{name} not found")
        return matches[0]

    def test_reads_public_and_protected_surface_only(self):
        types, _ = self.build()
        names = {m.name for m in types["GameObject"].members}
        self.assertIn("Position", names)
        self.assertNotIn("Secret", names)
        self.assertNotIn("hidden", {m.name for m in types["SagaScript"].members})
        self.assertIn("OnUpdate", {m.name for m in types["SagaScript"].members})
        self.assertEqual(["X", "Y", "Z", "Up"], [m.name for m in types["Vector3"].members])

    def test_levels_follow_the_engine_markers(self):
        types, _ = self.build()
        self.assertEqual("[SagaBlock] Level", self.member(types, "GameObject", "AddForce", "low").level_reason)
        self.assertEqual("high", self.member(types, "GameObject", "Position").level)
        self.assertEqual("low", self.member(types, "GameObject", "TrySetPosition").level)
        self.assertEqual("low", self.member(types, "ScriptBatch", "Push").level)
        self.assertEqual("low", self.member(types, "SagaScript", "Batch").level)
        self.assertEqual("high", self.member(types, "SagaScript", "Every").level)
        levels = sorted(m.level for m in types["GameObject"].members if m.name == "AddForce")
        self.assertEqual(["high", "low"], levels)

    def test_receivers_and_examples(self):
        types, _ = self.build()
        self.assertEqual("Self", types["GameObject"].receiver)
        self.assertEqual("Batch", types["ScriptBatch"].receiver)
        # The sample's three-number call belongs to the high overload only.
        high = self.member(types, "GameObject", "AddForce", "high")
        low = self.member(types, "GameObject", "AddForce", "low")
        self.assertEqual("Self.AddForce(0, 10, 0);", high.example)
        self.assertTrue(high.example_source.endswith("Mover.cs:6"))
        self.assertEqual("Self.AddForce(Vector3.Up);", low.example)
        self.assertEqual("if (Every(2)) { }", self.member(types, "SagaScript", "Every").example)
        self.assertEqual("public override void OnUpdate(float deltaTime) { … }",
                         self.member(types, "SagaScript", "OnUpdate").example)

    def test_markdown_has_both_levels_and_leaves_out_the_host_table(self):
        types, _ = self.build()
        text = CHEATSHEET.markdown(list(types.values()), "Bridge", "")
        high, low = text.split("## Low level")
        self.assertIn("## High level", high)
        self.assertIn("Self.Position = Vector3.Up;", high)
        self.assertIn("Batch.Push(Vector3.Up)", low)
        self.assertIn("[Sync] public int Score;", text)
        self.assertNotIn("#### `HostTable`", text)
        self.assertIn("`HostTable`", text.split("## Left out")[1])

    def test_page_is_one_searchable_document(self):
        types, _ = self.build()
        page = CHEATSHEET.page(list(types.values()), "Bridge", "")
        self.assertTrue(page.startswith("<!DOCTYPE html>"))
        self.assertIn('id="q"', page)
        self.assertIn('<section data-level="high">', page)
        self.assertIn('<section data-level="low">', page)
        self.assertIn("Self.AddForce(0, 10, 0);", page)
        self.assertNotIn("<article class=\"type\" data-s=\"hosttable", page)

    def test_command_writes_markdown_and_json(self):
        _, folder = self.build()
        out = folder / "out"
        status = CHEATSHEET.main(["--source", str(folder / "Bridge"), "--samples", str(folder / "Samples"),
                                  "--out", str(out)])
        self.assertEqual(0, status)
        self.assertTrue((out / "cheatsheet.md").read_text(encoding="utf-8").startswith("# Saga C#"))
        self.assertTrue((out / "cheatsheet.html").is_file())
        data = json.loads((out / "cheatsheet.json").read_text(encoding="utf-8"))
        self.assertIn("GameObject", {t["name"] for t in data["types"]})

    def test_runs_on_the_engine_source(self):
        api = CHEATSHEET.build(CHEATSHEET.DEFAULT_SOURCE, CHEATSHEET.DEFAULT_SAMPLES)
        self.assertEqual(1, sum(info.full_name == "SagaScript" for info in api))
        types = {info.full_name: info for info in api}
        self.assertEqual("Self", types["GameObject"].receiver)
        self.assertEqual("Tween", types["ScriptTween"].receiver)
        self.assertIn("Tween.", self.member(types, "SagaScript", "Tween", "high").example)
        self.assertEqual("Bodies", types["ScriptBodies"].receiver)
        self.assertTrue(all(m.level == "low" for m in types["ScriptBodies"].members))
        self.assertTrue(any(m.level == "high" for m in types["ScriptPhysics"].members))
        self.assertTrue(types["NativeCallbackTable"].host_only)


if __name__ == "__main__":
    unittest.main()
