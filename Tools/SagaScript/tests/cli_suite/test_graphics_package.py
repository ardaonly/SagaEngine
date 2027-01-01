# SPDX-License-Identifier: MPL-2.0
"""The Graphics package through the worker and the Blocks palette."""
from __future__ import annotations

from .support.environment import *
from .support.worker import *
from .test_language_service import _package_snapshot, _request, _run, _sha256_text

ATMOSPHERE = """// SPDX-License-Identifier: MIT
using SagaEngine.Scripting;
namespace StarterArena;
public sealed class Atmosphere : SagaBehavior
{
    private static readonly GraphicsProfile Day = new()
    {
        Sky = { Top = new Color(0.1f, 0.3f, 0.8f), SunSize = 3 },
        Exposure = { Automatic = true, Compensation = 0.5f },
    };
    private static readonly GraphicsProfile Night = new()
    {
        Fog = { Color = Color.Blue, Density = 0.03f, StartDistance = null },
        Color = { Temperature = 5000, Saturation = 0.7f, Shadows = new Color(0, 0, 0.02f) },
        Focus = { Distance = 10, FStop = 2.8f },
    };
    private int cave;

    public override void OnStart()
    {
        Graphics.Apply(Day, 2);
        cave = Graphics.AddVolume(Self, Night, blendDistance: 5, priority: 1);
        Graphics.FocusOn(Self, fStop: 1.8f, seconds: 0.5f);
        Graphics.SetEmission(Self, Color.Red, 4);
        Graphics.SetSurface(Self, metallic: 1, roughness: 0.2f);
        Graphics.SetClearCoat(Self, 1);
        Graphics.SetShadows(Self, true);
        Graphics.AddReflections(Self);
        Graphics.RemoveLightArea(Graphics.AddIndirectLight(Self, blendDistance: 2));
        var fire = Graphics.Emit(Self, new ParticleEmitter { Color = Color.Orange, Additive = true });
        Graphics.StopEmitting(fire);
        Graphics.PlaceDecal(Vector3.Zero, Vector3.Up, new Decal { Color = Color.Black, Seconds = 5 });
    }
    public override void OnUpdate(float dt)
    {
        Graphics.Apply(GraphicsProfile.Lerp(Day, Night, 0.5f));
        Renderer.SetVolumeWeight(cave, 0.5f);
    }
}
"""
# Reads and writes the player's settings without a single call.
SETTINGS = """// SPDX-License-Identifier: MIT
using SagaEngine.Scripting;
namespace StarterArena;
public sealed class SettingsMenu : SagaBehavior
{
    public override void OnStart()
    {
        if (Graphics.Quality > GraphicsQuality.Medium) Graphics.Quality = GraphicsQuality.Medium;
        Graphics.RenderScale = 0.85f;
        Graphics.VSync = !Graphics.Fullscreen;
    }
}
"""


def test_graphics_package_asks_for_what_it_uses() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        (project / "Scripts" / "Atmosphere.cs").write_text(ATMOSPHERE, encoding="utf-8")
        (project / "Scripts" / "SettingsMenu.cs").write_text(SETTINGS, encoding="utf-8")
        manifest_path = project / "StarterArena.sagaproj"
        base = json.loads(manifest_path.read_text(encoding="utf-8"))

        def work(name: str, modules: list[str]) -> tuple[int, dict]:
            intent = json.loads(json.dumps(base))
            intent["dependencies"].append({"modules": modules, "packageId": "com.saga.graphics",
                                           "version": "0.0.11"})
            manifest_path.write_text(json.dumps(intent, indent=2) + "\n", encoding="utf-8")
            request = prepare_worker_request(root / "work", project, root / "output", name)
            result = run_cli("worker", "--request", str(request[0]), "--result", str(request[1]),
                             "--progress", str(request[2]))
            return result.returncode, json.loads(request[1].read_text(encoding="utf-8"))

        # Without the low level its exact control stays out of reach.
        code, report = work("graphics-high", ["graphics.highlevel"])
        disabled = [item["message"] for item in report["diagnostics"]
                    if item["code"] == "Script.PackageVisibility.DisabledModule"]
        assert code == 1 and disabled and all("graphics.lowlevel" in message for message in disabled), report

        code, report = work("graphics-both", ["graphics.highlevel", "graphics.lowlevel"])
        assert code == 0, report
        _, artifacts = read_current_artifacts(root / "output")
        behaviors = {item["declaringType"]: item
                     for item in json.loads(artifacts["scripts.behaviors"])["behaviors"]}
        for name in ("Atmosphere", "SettingsMenu"):
            assert "World.Graphics.Control" in behaviors[f"StarterArena.{name}"]["capabilities"], behaviors


def test_graphics_package_blocks_read_in_both_levels() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-graphics-") as temporary:
        root = Path(temporary).resolve()
        payload, _ = _package_snapshot(root, extra_modules={
            "com.saga.graphics": ["graphics.highlevel", "graphics.lowlevel"]})
        source = ("using SagaEngine.Scripting;\n"
                  "public sealed class Hero : SagaBehavior\n{\n"
                  "    public override void OnStart()\n    {\n"
                  "        Graphics.SetFog(Color.Gray, 40f, 1f);\n        Graphics.FocusOn(\"boss\", 2.8f, 0.5f);\n"
                  "        Graphics.LightMyPlace();\n        Renderer.SetLightRefresh(5f);\n"
                  "        Graphics.BurstParticles(Color.Gold, 40f, 0.15f, 4f);\n        Graphics.LeaveMark(Color.Black, 1f, 10f);\n"
                  "        Graphics.Glow(Color.Red, 4f, 0.3f);\n        Graphics.CastShadows(true);\n"
                  "        Graphics.UseHighQuality();\n        Graphics.SetVSync(true);\n"
                  "        Renderer.FocusAt(5f, 2f, 0.5f);\n    }\n}\n")
        identity = {"documentId": "hero", "documentVersion": 1}
        responses, stderr, code = _run([
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=payload),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Hero.cs"), "text": source}),
            _request(4, "blocks/projection", root, **identity,
                     payload={"sourceText": source, "sourceHash": _sha256_text(source)}),
            _request(5, "shutdown", root)])
        assert code == 0, stderr
        projection, = (item["payload"] for item in responses if item.get("requestId") == 4)
        assert projection["libraryDiagnostics"] == []
        blocks = {".".join(item["templateId"].split("(")[0].rsplit(".", 2)[-2:]): item
                  for item in projection["palette"]
                  if "ScriptGraphics." in item["templateId"] or "ScriptRenderer." in item["templateId"]}
        assert {name.split(".")[1] for name in blocks if name.startswith("ScriptGraphics.")} == {
            "RefreshLight", "ReflectMyPlace", "LightMyPlace", "ClearMyPlace",
            "StartParticles", "StopParticles", "BurstParticles", "LeaveMark", "ClearDecals",
            "Glow", "StopGlowing", "SetMetal", "SetRoughness", "SetVarnish", "ResetSurface", "CastShadows",
            "SetFog", "RemoveFog", "SetSky", "SetAmbientLight", "SetExposure", "SetTemperature",
            "SetSaturation", "SetContrast", "SetBloom", "SetVignette", "SetMotionBlur", "FocusOn",
            "StopFocus", "Clear", "UseLowQuality", "UseMediumQuality", "UseHighQuality",
            "UseUltraQuality", "UseRecommendedQuality", "SetRenderScale", "SetVSync",
            "SetFullscreen"}, sorted(blocks)
        assert {name.split(".")[1] for name in blocks if name.startswith("ScriptRenderer.")} == {
            "SetVolumeWeight", "SetFog", "SetSunDisk", "SetExposureRange", "FocusAt", "SetFilm",
            "SetLightRefresh"}, sorted(blocks)
        assert all(item["category"] == "Looks" for item in blocks.values())
        assert all((item["level"] == "Low") == name.startswith("ScriptRenderer.")
                   for name, item in blocks.items())
        assert not [name for name, item in blocks.items() if item["container"]]


TESTS = (test_graphics_package_asks_for_what_it_uses, test_graphics_package_blocks_read_in_both_levels)
