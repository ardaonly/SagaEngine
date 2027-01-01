# SPDX-License-Identifier: MPL-2.0
"""The Audio package through the worker and the Blocks palette."""
from __future__ import annotations

from .support.environment import *
from .support.worker import *
from .test_language_service import _package_snapshot, _request, _run, _sha256_text

JUKEBOX = """// SPDX-License-Identifier: MIT
using SagaEngine.Scripting;
namespace StarterArena;
public sealed class Jukebox : SagaBehavior
{
    private int engine;

    public override void OnStart()
    {
        Audio.PlayMusic("saga.music", 2);
        Audio.SetMusicVolume(60);
        engine = Mixer.Play("saga.step", new SoundOptions { Loop = true, From = Self, Range = 20 });
    }
    public override void OnUpdate(float dt)
    {
        Mixer.SetPitch(engine, 1.5f);
    }
}
"""


def test_audio_package_asks_for_what_it_uses() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        (project / "Scripts" / "Jukebox.cs").write_text(JUKEBOX, encoding="utf-8")
        manifest_path = project / "StarterArena.sagaproj"
        base = json.loads(manifest_path.read_text(encoding="utf-8"))

        def work(name: str, modules: list[str]) -> tuple[int, dict]:
            intent = json.loads(json.dumps(base))
            intent["dependencies"].append({"modules": modules, "packageId": "com.saga.audio",
                                           "version": "0.0.11"})
            manifest_path.write_text(json.dumps(intent, indent=2) + "\n", encoding="utf-8")
            request = prepare_worker_request(root / "work", project, root / "output", name)
            result = run_cli("worker", "--request", str(request[0]), "--result", str(request[1]),
                             "--progress", str(request[2]))
            return result.returncode, json.loads(request[1].read_text(encoding="utf-8"))

        # Without the low level its exact control stays out of reach.
        code, report = work("audio-high", ["audio.highlevel"])
        disabled = [item["message"] for item in report["diagnostics"]
                    if item["code"] == "Script.PackageVisibility.DisabledModule"]
        assert code == 1 and disabled and all("audio.lowlevel" in message for message in disabled), report

        code, report = work("audio-both", ["audio.highlevel", "audio.lowlevel"])
        assert code == 0, report
        _, artifacts = read_current_artifacts(root / "output")
        jukebox, = (item for item in json.loads(artifacts["scripts.behaviors"])["behaviors"]
                    if item["declaringType"] == "StarterArena.Jukebox")
        assert "World.Audio.Mix" in jukebox["capabilities"], jukebox
        assert "World.Audio.Play" not in jukebox["capabilities"], jukebox


def test_audio_package_blocks_read_in_both_levels() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-audio-") as temporary:
        root = Path(temporary).resolve()
        payload, _ = _package_snapshot(root, extra_modules={
            "com.saga.audio": ["audio.highlevel", "audio.lowlevel"]})
        source = ("using SagaEngine.Scripting;\n"
                  "public sealed class Hero : SagaBehavior\n{\n"
                  "    public override void OnStart()\n    {\n"
                  "        Audio.PlayMusic(\"saga.music\", 1f);\n        Audio.SetMusicVolume(50);\n"
                  "        if (Audio.IsMusicPlaying(\"saga.music\")) Audio.PauseAll();\n"
                  "        Mixer.FadeOut(1, 1f);\n    }\n}\n")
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
                  if "ScriptAudio." in item["templateId"] or "ScriptMixer." in item["templateId"]}
        assert set(blocks) == {
            "ScriptAudio.PlayMusic", "ScriptAudio.StopMusic", "ScriptAudio.PauseMusic", "ScriptAudio.ResumeMusic",
            "ScriptAudio.IsMusicPlaying", "ScriptAudio.PlayHere", "ScriptAudio.PlayVaried", "ScriptAudio.PlaySpeech",
            "ScriptAudio.PauseAll", "ScriptAudio.ResumeAll", "ScriptAudio.SetVolume", "ScriptAudio.SetMusicVolume",
            "ScriptAudio.SetEffectsVolume", "ScriptAudio.SetSpeechVolume", "ScriptMixer.SetVolume",
            "ScriptMixer.SetPitch", "ScriptMixer.FadeOut", "ScriptMixer.Pause", "ScriptMixer.Resume",
            "ScriptMixer.SetMusicUnderSpeech"}, sorted(blocks)
        assert all(item["category"] == "Looks" for item in blocks.values())
        assert all((item["level"] == "Low") == name.startswith("ScriptMixer.")
                   for name, item in blocks.items())
        # Only the question holds other blocks; starting a sound is a command.
        assert [name for name, item in blocks.items() if item["container"]] == ["ScriptAudio.IsMusicPlaying"]


TESTS = (test_audio_package_asks_for_what_it_uses, test_audio_package_blocks_read_in_both_levels)
