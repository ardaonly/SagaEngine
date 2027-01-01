# SPDX-License-Identifier: MPL-2.0
"""Cook the same model and animated character in both kinds of scene."""

import json
import shutil
import subprocess
import tempfile
from pathlib import Path

from .support.environment import PACKAGER_ASSEMBLY, REPO_ROOT, run_cli
from .support.worker import prepare_worker_request


def test_foldlight_mixed_scenes() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "TwoWorlds"
        shutil.copytree(REPO_ROOT / "Samples/TwoWorlds", project, ignore=shutil.ignore_patterns("Build", ".saga"))
        manifest = project / "TwoWorlds.sagaproj"
        paths = [project / "Scenes" / name for name in ("Meadow.sagascene", "House.sagascene")]
        meadow, house = [json.loads(path.read_text(encoding="utf-8")) for path in paths]

        def player(scene):
            return next(actor for actor in scene["entities"] if actor["entityId"] == "player")["components"]

        # Trade visuals only. Both characters keep their collider, transform and script.
        flat, room = player(meadow), player(house)
        sprite = next(c for c in flat if c["type"] == "Sprite")
        model = next(c for c in room if c["type"] == "MeshRenderer")
        flat[flat.index(sprite)] = model
        room[room.index(model)] = sprite
        flat.append({"type": "Foldlight", "depth": -1.25})
        room.append({"type": "Foldlight", "upright": True})
        room.append({"type": "SpriteAnimation", "playing": "idle", "followMotion": False, "faceMovement": True,
                     "clips": [{"name": "idle", "framesPerSecond": 6, "loop": True,
                                "frames": [sprite["spriteAssetId"], "saga.primitive.sprite-circle"]}]})
        for path, scene in zip(paths, (meadow, house)):
            path.write_text(json.dumps(scene), encoding="utf-8")

        def cook(name):
            scripts, output = root / (name + "-scripts"), root / name
            request, result, progress, _ = prepare_worker_request(root / "worker", project, scripts, name)
            worker = run_cli("worker", "--request", str(request), "--result", str(result), "--progress", str(progress))
            assert worker.returncode == 0, worker.stderr + worker.stdout
            compiled = subprocess.run(
                ["dotnet", str(PACKAGER_ASSEMBLY), "compile-scenes", "--project", str(manifest),
                 "--script-manifest", str(scripts / "manifests/current.json"), "--out", str(output)],
                cwd=REPO_ROOT, text=True, capture_output=True, check=False)
            return compiled, output

        disabled, output = cook("disabled")
        assert disabled.returncode != 0
        errors = json.loads((output / "compile-result.json").read_text(encoding="utf-8"))["diagnostics"]
        assert {d["code"] for d in errors if d["severity"] == "Error"} == {"Scene.Component.FoldlightDisabled"}

        source = json.loads(manifest.read_text(encoding="utf-8"))
        source["dependencies"].append({"packageId": "com.saga.foldlight", "version": "0.0.11",
                                       "modules": ["foldlight.scene"]})
        manifest.write_text(json.dumps(source), encoding="utf-8")
        enabled, output = cook("enabled")
        assert enabled.returncode == 0, enabled.stderr + enabled.stdout
        records = json.loads((output / "manifests/current.json").read_text(encoding="utf-8"))["artifacts"]
        scenes = [json.loads((output / r["path"]).read_text(encoding="utf-8"))["payload"]
                  for r in records if r["artifactType"] == "runtime.scene"]
        assert {s["dimension"] for s in scenes} == {"2D", "3D"}
        for scene in scenes:
            fields = {c["type"]: c for c in player(scene)}
            assert {"Collider", "MeshRenderer", "BehaviorAttachment", "Foldlight"} <= fields.keys()
            if scene["dimension"] == "2D":
                assert fields["Foldlight"]["depth"] == -1.25 and "Sprite" not in fields
                assert fields["MeshRenderer"]["meshAssetId"] == model["meshAssetId"]
            else:
                assert fields["Foldlight"]["upright"] and "Sprite" in fields
                assert len(fields["SpriteAnimation"]["clips"][0]["frames"]) == 2
