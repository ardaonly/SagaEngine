# SPDX-License-Identifier: MPL-2.0
"""The Math package: visible only when added, and the same numbers everywhere."""
from __future__ import annotations

import json
import shutil
import subprocess
import tempfile
from pathlib import Path

from .support.environment import RUNTIME_BRIDGE_ASSEMBLY, STARTER_ROOT, run_cli
from .support.worker import prepare_worker_request

MASK64 = (1 << 64) - 1
MASK32 = (1 << 32) - 1


def _split_mix(state: int) -> int:
    z = (state ^ (state >> 30)) * 0xBF58476D1CE4E5B9 & MASK64
    z = (z ^ (z >> 27)) * 0x94D049BB133111EB & MASK64
    return z ^ (z >> 31)


def _stream(seed: int, count: int) -> list[int]:
    """What RandomStream.Value gives, times 2^24, as the C# should."""
    values = []
    for _ in range(count):
        seed = (seed + 0x9E3779B97F4A7C15) & MASK64
        values.append(_split_mix(seed) >> 40)
    return values


def _mix32(value: int) -> int:
    value ^= value >> 16
    value = value * 0x7FEB352D & MASK32
    value ^= value >> 15
    value = value * 0x846CA68B & MASK32
    return value ^ (value >> 16)


def _hash(x: int) -> int:
    return _mix32((x & MASK32) * 0x27D4EB2D & MASK32 ^ _mix32(0x165667B1))


HOST = r"""
using System;
using System.Collections.Generic;
using SagaEngine.Scripting;

static void Check(bool ok, string what) { if (!ok) throw new Exception("Math check failed: " + what); }
static bool Near(float a, float b, float tolerance = 1e-4f) => MathF.Abs(a - b) <= tolerance;

// The same seed gives the same numbers, exactly, on every machine.
var stream = new RandomStream(42);
for (var index = 1; index <= 3; ++index)
    Check((long)(stream.Value * (1 << 24)) == long.Parse(args[index]), "stream value " + index);
Check(Hash.Of(7) == uint.Parse(args[4]), "hash of 7");
var a = new RandomStream("forest-3");
var b = new RandomStream("forest-3");
for (var index = 0; index < 50; ++index) Check(a.Range(0, 100) == b.Range(0, 100), "same text seed");
// A fork depends on the seed and its name, not on what was drawn before.
var early = new RandomStream(9).Fork("loot").Value;
var busy = new RandomStream(9);
for (var index = 0; index < 10; ++index) _ = busy.Value;
Check(busy.Fork("loot").Value == early, "fork is stable");
Check(new RandomStream(9).Fork("rooms").Value != early, "forks differ");
var saved = stream.State;
var next = stream.Value;
stream.State = saved;
Check(stream.Value == next, "state restores");
for (var index = 0; index < 1000; ++index)
{
    var whole = stream.Range(-3, 4);
    Check(whole >= -3 && whole < 4, "whole range");
    var number = stream.Range(2f, 5f);
    Check(number >= 2f && number <= 5f, "number range");
    Check(stream.InsideCircle(2f).Length <= 2.0001f, "inside circle");
    Check(Near(stream.OnSphere(3f).Length, 3f, 1e-3f), "on sphere");
}
var never = 0;
for (var index = 0; index < 500; ++index)
    if (stream.PickWeighted(new[] { "common", "never" }, new[] { 1f, 0f }) == "never") ++never;
Check(never == 0, "zero weight never comes");
var deck = new List<int> { 1, 2, 3, 4, 5, 6 };
stream.Shuffle(deck);
deck.Sort();
Check(string.Join(",", deck) == "1,2,3,4,5,6", "shuffle keeps items");

// Easing curves start at 0 and end at 1.
foreach (var ease in new Func<float, float>[] { Ease.Linear, Ease.InQuad, Ease.OutQuad, Ease.InOutQuad,
             Ease.InCubic, Ease.OutCubic, Ease.InOutCubic, Ease.InSine, Ease.OutSine, Ease.InOutSine,
             Ease.InBack, Ease.OutBack, Ease.InOutBack, Ease.OutElastic, Ease.OutBounce, Ease.SmoothStep })
{
    Check(Near(ease(0f), 0f) && Near(ease(1f), 1f), "ease ends");
    Check(Near(ease(-5f), 0f) && Near(ease(7f), 1f), "ease clamps");
}
Check(Near(Ease.InOutQuad(0.5f), 0.5f), "ease middle");

Check(Near(Numbers.Remap(50f, 0f, 100f, 0f, 1f), 0.5f), "remap");
Check(Near(Numbers.Remap(500f, 0f, 100f, 0f, 1f), 1f), "remap stays inside");
Check(Numbers.MoveTowards(0f, 10f, 3f) == 3f && Numbers.MoveTowards(9f, 10f, 3f) == 10f, "move towards");
Check(Near(Numbers.Wrap(-1f, 0f, 10f), 9f) && Near(Numbers.Wrap(23f, 0f, 10f), 3f), "wrap");
Check(Near(Numbers.PingPong(13f, 10f), 7f), "ping pong");
Check(Near(Numbers.Snap(7.4f, 2.5f), 7.5f), "snap");
Check(Near(Numbers.Approach(0f, 10f, 10f, 1f), 10f, 1e-3f), "approach");
Check(Near(Angles.Delta(350f, 10f), 20f) && Near(Angles.Delta(10f, 350f), -20f), "angle delta");
Check(Near(Angles.Wrap(540f), 180f) && Near(Angles.Wrap(-180f), 180f), "angle wrap");
Check(Near(Angles.MoveTowards(350f, 10f, 5f), 355f), "angle move towards");
var forward = Angles.ToDirection(0f);
Check(Near(forward.X, 0f) && Near(forward.Z, -1f), "yaw 0 faces forward");
Check(Near(Angles.FromDirection(Angles.ToDirection(90f)), 90f), "yaw round trip");

// Gradient noise is zero on its grid and stays between -1 and 1.
Check(Noise.Perlin(3f, 4f) == 0f && Noise.Perlin(2f) == 0f, "noise on the grid");
Check(Noise.Perlin(1.3f, 2.7f) == Noise.Perlin(1.3f, 2.7f), "noise repeats");
var field = new NoiseField(5);
Check(field.Perlin(1.3f, 2.7f) != Noise.Perlin(1.3f, 2.7f), "seeds differ");
for (var x = -20f; x < 20f; x += 0.37f)
    for (var y = -5f; y < 5f; y += 0.53f)
    {
        var value = Noise.Fractal(x, y);
        Check(value >= -1f && value <= 1f, "fractal range");
        Check(MathF.Abs(field.Perlin(x, y, x * 0.5f)) <= 1f, "3D range");
    }

// Paths pass through their points.
var points = new[] { new Vector3(0, 0, 0), new Vector3(4, 0, 0), new Vector3(4, 0, 3) };
var path = new Spline(points);
Check(Near((path.Point(0f) - points[0]).Length, 0f) && Near((path.Point(0.5f) - points[1]).Length, 0f) &&
      Near((path.Point(1f) - points[2]).Length, 0f), "spline points");
var line = new Spline(new[] { new Vector3(0, 0, 0), new Vector3(10, 0, 0) });
Check(Near(line.Length, 10f, 1e-3f), "line length");
Check(Near(line.PointAtDistance(2.5f).X, 2.5f, 1e-2f), "point at distance");
Check(Near(line.DirectionAtDistance(5f).X, 1f, 1e-3f), "direction");
var loop = new Spline(points, closed: true);
Check(Near((loop.PointAtDistance(loop.Length + 0.01f) - loop.PointAtDistance(0.01f)).Length, 0f, 1e-2f), "loop");
Check(Near((Bezier.Point(points[0], points[1], points[2], 1f) - points[2]).Length, 0f), "bezier end");
try { _ = new Spline(new[] { Vector3.Zero }); Check(false, "one point is refused"); }
catch (ArgumentException) { }
Console.WriteLine("math ok");
"""


def test_math_is_visible_only_when_added() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        script = project / "Scripts/Shapes.cs"
        manifest = project / "StarterArena.sagaproj"
        base = json.loads(manifest.read_text(encoding="utf-8"))

        def compile_game(name: str, modules: list[str], body: str, missing: str = "") -> None:
            intent = json.loads(json.dumps(base))
            if modules:
                intent["dependencies"].append({"packageId": "com.saga.math", "modules": modules,
                                               "version": intent["dependencies"][0]["version"]})
            manifest.write_text(json.dumps(intent, indent=2) + "\n", encoding="utf-8")
            script.write_text("using SagaEngine.Scripting; namespace StarterArena; "
                              "public sealed class Probe : SagaBehavior { public override void OnUpdate(float dt) { "
                              + body + " } }", encoding="utf-8")
            request, result, progress, _ = prepare_worker_request(root / "work", project, root / "output", name)
            process = run_cli("worker", "--request", str(request), "--result", str(result),
                              "--progress", str(progress))
            diagnostics = json.loads(result.read_text(encoding="utf-8"))["diagnostics"]
            if missing:
                assert process.returncode == 1 and any(
                    item["code"] == "Script.PackageVisibility.DisabledModule" and missing in item["message"]
                    for item in diagnostics), diagnostics
            else:
                assert process.returncode == 0, diagnostics

        glide = "var t = Ease.OutBack(0.5f); var hill = Noise.Fractal(1f, 2f); var dice = new RandomStream(7);"
        compile_game("off", [], glide, "math.highlevel")
        compile_game("high", ["math.highlevel"], glide + " Log.Info(Angles.Delta(t, hill).ToString());")
        path = "var path = new Spline(new[] { Vector3.Zero, Vector3.One });"
        compile_game("low-off", ["math.highlevel"], path, "math.lowlevel")
        compile_game("state-off", ["math.highlevel"], "var dice = new RandomStream(7); var s = dice.State;",
                     "math.lowlevel")
        compile_game("low", ["math.highlevel", "math.lowlevel"],
                     path + " var here = path.PointAtDistance(dt); var cell = Hash.Of(1, 2);")


def test_math_gives_the_same_numbers_everywhere() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        host = Path(tmp) / "host"
        host.mkdir()
        shutil.copy2(RUNTIME_BRIDGE_ASSEMBLY, host)
        (host / "Program.cs").write_text(HOST, encoding="utf-8")
        (host / "Host.csproj").write_text("""<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <OutputType>Exe</OutputType>
    <TargetFramework>net10.0</TargetFramework>
    <Nullable>enable</Nullable>
  </PropertyGroup>
  <ItemGroup>
    <Reference Include="SagaScript.RuntimeBridge" HintPath="SagaScript.RuntimeBridge.dll" />
  </ItemGroup>
</Project>
""", encoding="utf-8")
        subprocess.run(["dotnet", "build", "-c", "Release", "-v:q"], cwd=host, check=True)
        expected = [str(value) for value in _stream(42, 3)] + [str(_hash(7))]
        run = subprocess.run(["dotnet", str(host / "bin/Release/net10.0/Host.dll"), "unused", *expected],
                             cwd=host, text=True, capture_output=True, check=False)
        assert run.returncode == 0 and "math ok" in run.stdout, run.stdout + run.stderr


TESTS = (test_math_is_visible_only_when_added, test_math_gives_the_same_numbers_everywhere)
