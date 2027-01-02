# SPDX-License-Identifier: MPL-2.0
from __future__ import annotations

import shutil
import tempfile
from pathlib import Path
from typing import Callable


def run_tests(run_cli: Callable[..., object], load: Callable[[Path], dict],
              repo_root: Path, arena_root: Path, runtime_bridge: Path) -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        canonical = root / "ArenaRush"
        shutil.copytree(arena_root, canonical)
        staged = root / "transaction" / "staged.sagaproj"
        staged.parent.mkdir(parents=True)
        shutil.copy2(canonical / "ArenaRush.sagaproj", staged)
        manifest_before = (canonical / "ArenaRush.sagaproj").read_bytes()
        lock_before = (canonical / "SagaPackage.lock").read_bytes()
        canonical_current = canonical / "Build/Packages/manifests/current.json"
        current_before = canonical_current.read_bytes() if canonical_current.exists() else None
        candidate_lock = staged.parent / "SagaPackage.lock"
        candidate_packages = staged.parent / "Packages"
        report = staged.parent / "report.json"
        result = run_cli(
            "resolve-candidate", "--project", str(staged),
            "--project-root", str(canonical), "--engine-root", str(repo_root),
            "--lock", str(candidate_lock), "--generated-out", str(candidate_packages),
            "--runtime-bridge", str(runtime_bridge), "--out", str(report))
        assert result.returncode == 0, result.stderr + result.stdout
        assert load(report)["status"] == "Passed"
        candidate_inspection_path = staged.parent / "candidate-inspection.json"
        candidate_inspection = run_cli(
            "inspect", "--project", str(staged),
            "--project-root", str(canonical), "--engine-root", str(repo_root),
            "--lock", str(candidate_lock), "--generated-out", str(candidate_packages),
            "--runtime-bridge", str(runtime_bridge),
            "--out", str(candidate_inspection_path))
        assert candidate_inspection.returncode == 0, (
            candidate_inspection.stderr + candidate_inspection.stdout)
        assert load(candidate_inspection_path)["status"] == "Passed"
        ownership_paths = list((candidate_packages / "generations").glob(
            "*/api_ownership_v1.json"))
        assert len(ownership_paths) == 1
        ownership = load(ownership_paths[0])
        net = [symbol for symbol in ownership["symbols"]
               if symbol["module"] == "net.lowlevel"]
        assert len(net) == 17
        assert all(symbol["documentationId"] and not symbol["enabled"]
                   for symbol in net)
        lowlevel = [symbol for symbol in ownership["symbols"]
                    if symbol["module"] == "physics.lowlevel"]
        assert len(lowlevel) == 52
        assert any(symbol["apiId"] == "ScriptBodies.AddForce"
                   for symbol in lowlevel)
        assert all(symbol["documentationId"] and not symbol["enabled"]
                   for symbol in lowlevel)
        assert (canonical / "ArenaRush.sagaproj").read_bytes() == manifest_before
        assert (canonical / "SagaPackage.lock").read_bytes() == lock_before
        assert (canonical_current.read_bytes() if canonical_current.exists() else None) == current_before

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        canonical = root / "ArenaRush"
        shutil.copytree(arena_root, canonical)
        packages = canonical / "Build/Packages"
        lock_path = canonical / "SagaPackage.lock"
        lock_before = lock_path.read_bytes()
        report = root / "refresh.json"
        result = run_cli(
            "generation-refresh", "--project", str(canonical / "ArenaRush.sagaproj"),
            "--engine-root", str(repo_root), "--lock", str(lock_path),
            "--generated-out", str(packages), "--runtime-bridge", str(runtime_bridge),
            "--out", str(report))
        assert result.returncode == 0, result.stderr + result.stdout
        assert lock_path.read_bytes() == lock_before
        inspection_path = root / "inspection.json"
        inspected = run_cli(
            "inspect", "--project", str(canonical / "ArenaRush.sagaproj"),
            "--engine-root", str(repo_root), "--lock", str(lock_path),
            "--generated-out", str(packages), "--runtime-bridge", str(runtime_bridge),
            "--out", str(inspection_path))
        assert inspected.returncode == 0, inspected.stderr + inspected.stdout
        inspection = load(inspection_path)
        assert inspection["status"] == "Passed" and inspection["offline"] is True
        rows = {row["module"]: row for row in inspection["modules"]}
        assert rows["gameplay.highlevel"]["enabled"] is True
        assert not rows["foldlight.scene"]["enabled"]
        assert set(rows) == {"audio.highlevel", "audio.lowlevel", "camera.highlevel", "camera.lowlevel",
                             "microphone.highlevel", "webcam.highlevel", "windows.highlevel",
                             "foldlight.scene", "animation.highlevel", "graphics.highlevel", "graphics.lowlevel", "gameplay.highlevel",
                             "net.highlevel", "net.lowlevel", "physics.highlevel", "physics.lowlevel",
                             "http.highlevel", "http.lowlevel", "json.highlevel", "json.lowlevel", "save.highlevel", "save.lowlevel",
                             "clone.highlevel", "clone.lowlevel", "math.highlevel", "math.lowlevel",
                             "subscene.highlevel", "time.highlevel", "tween.highlevel", "ui.highlevel", "ui.lowlevel"}
        clones = rows["clone.highlevel"]
        assert not clones["enabled"] and not rows["clone.lowlevel"]["enabled"]
        assert {"ScriptClone.Create", "ScriptClone.Loop", "ScriptClone.AmClone"} <= set(clones["previewBlockApiIds"])
        assert "ScriptCloneData.Select" in rows["clone.lowlevel"]["previewBlockApiIds"]
        animation = rows["animation.highlevel"]
        assert not animation["enabled"] and animation["capabilities"] == ["World.Appearance.ReadWrite"]
        assert {"ScriptAnimation.Play", "ScriptAnimation.Ended"} <= set(animation["previewBlockApiIds"])
        subscene = rows["subscene.highlevel"]
        assert not subscene["enabled"] and subscene["capabilities"] == ["World.Subscene.Control"]
        assert {"ScriptSubscene.Open", "ScriptSubscene.Heard"} <= set(subscene["previewBlockApiIds"])
        clock = rows["time.highlevel"]
        assert not clock["enabled"] and clock["capabilities"] == ["Runtime.Time"]
        assert {"ScriptClock.Pause", "ScriptClock.Freeze", "ScriptClock.SetSpeed"} <= set(clock["previewBlockApiIds"])
        for module in ("math.highlevel", "math.lowlevel"):
            assert not rows[module]["enabled"]
            assert rows[module]["runtimeReadiness"] == "RuntimeBacked"
            assert rows[module]["capabilities"] == ["Gameplay.Math"]
            # A library for C#: no blocks of its own.
            assert rows[module]["previewBlockApiIds"] == []
        assert rows["math.highlevel"]["commands"] > 40
        tween = rows["tween.highlevel"]
        assert not tween["enabled"]
        assert set(tween["capabilities"]) == {"World.Transform.ReadWrite", "World.Appearance.ReadWrite"}
        assert {"ScriptTween.MoveTo", "ScriptTween.FadeOut", "ScriptTween.LoopLast"} <= set(tween["previewBlockApiIds"])
        http = rows["http.highlevel"]
        assert not http["enabled"] and http["capabilities"] == ["Net.Http"]
        assert {"ScriptHttp.Get", "ScriptHttp.Post", "ScriptHttp.Finished"} <= set(http["previewBlockApiIds"])
        assert {"ScriptHttp.GetNamed", "ScriptHttp.Download", "ScriptHttp.Upload"} <= set(http["previewBlockApiIds"])
        advanced = rows["http.lowlevel"]
        assert not advanced["enabled"] and advanced["capabilities"] == ["Net.Http"]
        assert advanced["runtimeReadiness"] == "RuntimeBacked" and not advanced["previewBlockApiIds"]
        for module in ("json.highlevel", "json.lowlevel"):
            assert not rows[module]["enabled"]
            assert rows[module]["runtimeReadiness"] == "RuntimeBacked"
            assert rows[module]["capabilities"] == ["Gameplay.Json"]
        assert "ScriptJson.SetNumber" in rows["json.highlevel"]["previewBlockApiIds"]
        assert "ScriptJsonCodec.IsValid" in rows["json.lowlevel"]["previewBlockApiIds"]
        for module in ("save.highlevel", "save.lowlevel"):
            assert not rows[module]["enabled"]
            assert rows[module]["runtimeReadiness"] == "RuntimeBacked"
            assert rows[module]["capabilities"] == ["Gameplay.SaveFiles"]
        assert "ScriptSave.Commit" in rows["save.highlevel"]["previewBlockApiIds"]
        assert "ScriptSaveData.SetVersion" in rows["save.lowlevel"]["previewBlockApiIds"]
        for module in ("graphics.highlevel", "graphics.lowlevel"):
            assert not rows[module]["enabled"]
            assert rows[module]["capabilities"] == ["World.Graphics.Control"]
        assert "ScriptGraphics.SetFog" in rows["graphics.highlevel"]["previewBlockApiIds"]
        for module in ("audio.highlevel", "audio.lowlevel"):
            assert not rows[module]["enabled"]
            assert rows[module]["capabilities"] == ["World.Audio.Mix"]
        assert "ScriptAudio.PlayMusic" in rows["audio.highlevel"]["previewBlockApiIds"]
        windows = rows["windows.highlevel"]
        assert not windows["enabled"] and windows["capabilities"] == ["Runtime.Windows"]
        assert {"ScriptWindows.Open", "ScriptWindows.SetCamera", "ScriptWindows.HasPosition"} <= set(
            windows["previewBlockApiIds"])
        webcam = rows["webcam.highlevel"]
        assert not webcam["enabled"] and webcam["capabilities"] == ["Device.Webcam"]
        assert {"ScriptWebcam.Enable", "ScriptWebcam.Show", "ScriptWebcam.MotionOnLeft"} <= set(
            webcam["previewBlockApiIds"])
        microphone = rows["microphone.highlevel"]
        assert not microphone["enabled"]
        assert microphone["capabilities"] == ["World.Audio.Microphone"]
        assert {"ScriptMicrophone.Enable", "ScriptMicrophone.KeepLast", "ScriptMicrophone.PlayFrom"} <= set(
            microphone["previewBlockApiIds"])
        for module in ("camera.highlevel", "camera.lowlevel"):
            assert not rows[module]["enabled"]
            assert rows[module]["capabilities"] == ["World.Camera.Control"]
        assert "ScriptCamera.Follow" in rows["camera.highlevel"]["previewBlockApiIds"]
        assert rows["physics.lowlevel"]["enabled"] is False
        assert rows["physics.lowlevel"]["license"] == "MPL-2.0"
        assert rows["physics.lowlevel"]["trust"] == "TrustedEngineDistribution"
        assert rows["physics.lowlevel"]["blocksSurfaces"] == []
        assert rows["net.lowlevel"]["enabled"] is False
        assert rows["net.lowlevel"]["runtimeReadiness"] == "RuntimeBacked"
        assert rows["net.lowlevel"]["blocksSurfaces"] == []
        assert rows["net.lowlevel"]["previewBlockApiIds"] == []
        physics = rows["physics.highlevel"]
        assert not physics["enabled"] and not physics["blocksSurfaces"]
        preview = physics["previewBlockApiIds"]
        assert preview == sorted(set(preview))
        assert "ScriptPhysics.Jump" in preview
        assert "ScriptPhysics.SceneGravity" not in preview
        assert "ScriptBodies.AddForce" in (
            rows["physics.lowlevel"]["previewBlockApiIds"])
        assert rows["gameplay.highlevel"]["blocksSurfaces"]
        assert "GameObject.TrySetPosition" in (
            rows["gameplay.highlevel"]["previewBlockApiIds"])

    # A lock that no longer matches the engine distribution must fail closed and
    # explain itself on stderr, not only inside the report file.
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        canonical = root / "ArenaRush"
        shutil.copytree(arena_root, canonical, ignore=shutil.ignore_patterns("Build", ".saga"))
        lock_path = canonical / "SagaPackage.lock"
        surface_id = "com.saga.gameplay.foundation.api-surface"
        text = lock_path.read_text(encoding="utf-8")
        marker = text.index(f'"artifactId": "{surface_id}"')
        hash_start = text.rindex('"artifactHash": "sha256:', 0, marker) + len('"artifactHash": "sha256:')
        stale = text[:hash_start] + ("0" * 64) + text[hash_start + 64:]
        assert stale != text
        lock_path.write_text(stale, encoding="utf-8")
        report = root / "refresh.json"
        result = run_cli(
            "generation-refresh", "--project", str(canonical / "ArenaRush.sagaproj"),
            "--engine-root", str(repo_root), "--lock", str(lock_path),
            "--generated-out", str(canonical / "Build/Packages"),
            "--runtime-bridge", str(runtime_bridge), "--out", str(report))
        assert result.returncode == 1, result.stderr + result.stdout
        assert load(report)["status"] == "Failed"
        assert "Package.Lock.ArtifactHashMismatch" in result.stderr, result.stderr
        assert surface_id in result.stderr, result.stderr
        assert lock_path.read_text(encoding="utf-8") == stale
        assert not (canonical / "Build/Packages/manifests/current.json").exists()
