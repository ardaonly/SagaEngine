# SPDX-License-Identifier: MPL-2.0
"""An animated character through the asset and scene compilers."""
import base64
import copy
import json
import shutil
import struct
import tempfile
from pathlib import Path

TRANSFORM = {"type": "Transform", "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]}


def floats(*values):
    return base64.b64encode(struct.pack(f"<{len(values)}f", *values)).decode("ascii")


def check_character(run_cli, load, write_json, repo_root):
    geometry = {
        "verticesF32": floats(0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1),
        "indicesU32": base64.b64encode(struct.pack("<3I", 0, 1, 2)).decode("ascii"),
        "jointsU8": base64.b64encode(bytes([0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0])).decode("ascii"),
        "weightsF32": floats(1, 0, 0, 0, 0.5, 0.5, 0, 0, 1, 0, 0, 0)}
    rig = {"joints": [{"name": "Hip", "parent": -1}, {"name": "Kopf \u00fc", "parent": 0}],
           "restF32": floats(0, 1, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0.5, 0, 0, 0, 0, 1, 1, 1, 1),
           "inverseBindF32": floats(1, 0, 0, 0, 1, 0, 0, 0, 1, 0, -1, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, -1.5, 0),
           "clips": [{"name": "Idle", "loop": True, "durationMicros": 1000000, "channels": []},
                     {"name": "Attack", "loop": False, "durationMicros": 2000000, "channels": [
                         {"joint": 1, "target": "rotation", "timesF32": floats(0, 2),
                          "valuesF32": floats(0, 0, 0, 1, 0, 0, 1, 0)}]}]}
    model = {"schemaVersion": 1, "assetId": "glb.hero", "kind": "static-model", "geometry": geometry, "rig": rig,
             "material": {"baseColor": [1, 1, 1, 1], "shaderDependency": "renderer.solid"},
             "provenance": {"license": "CC0-1.0", "author": "Fixture", "origin": "triangle"}}
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "project"
        shutil.copytree(repo_root / "Samples/EmptyProject", project, ignore=shutil.ignore_patterns("Build", ".saga"))
        manifest = project / "EmptyProject.sagaproj"
        info = load(manifest)
        relative = "Content/Models/glb.hero/model.asset.json"
        info["assets"].append({"id": "glb.hero", "kind": "static-model", "path": relative})
        write_json(manifest, info)
        out = root / "out"

        def codes(command, output):
            run_cli(command, "--project", str(manifest), "--out", str(output))
            return [item["code"] for item in load(output / "compile-result.json")["diagnostics"]]

        write_json(project / relative, model)
        result = run_cli("compile-assets", "--project", str(manifest), "--out", str(out))
        assert result.returncode == 0, result.stdout + result.stderr
        entries = {entry["artifactId"]: entry for entry in load(out / "manifests/current.json")["artifacts"]}
        assert load(out / entries["glb.hero.mesh"]["path"])["payload"] == {"primitive": "triangles", **geometry}
        compiled = load(out / entries["glb.hero.rig"]["path"])
        assert compiled["artifactType"] == "animation.rig" and compiled["payload"] == rig

        def broken(change):
            bad = copy.deepcopy(model)
            change(bad)
            write_json(project / relative, bad)
            return codes("compile-assets", root / "broken")

        def skin(change):
            return lambda bad: change(bad["geometry"])

        for change in (lambda g: g.pop("jointsU8"), lambda g: g.update(jointsU8="AAAA"),
                       lambda g: g.update(weightsF32=floats(*[0.5, 0, 0, 0] * 3)),
                       lambda g: g.update(jointsU8=base64.b64encode(bytes([200] + [0] * 11)).decode("ascii"))):
            assert "Asset.Source.ModelSkinInvalid" in broken(skin(change))
        for change in (lambda r: r["joints"][1].update(parent=1), lambda r: r.update(restF32=floats(1)),
                       lambda r: r["clips"][1].update(name="Idle"), lambda r: r.update(clips=[]),
                       lambda r: r["clips"][1]["channels"][0].update(joint=2),
                       lambda r: r["clips"][1]["channels"][0].update(timesF32=floats(2, 0)),
                       lambda r: r["clips"][1]["channels"][0].update(timesF32=floats(0, 3)),
                       lambda r: r["clips"][1]["channels"][0].update(target="color")):
            assert "Asset.Source.RigInvalid" in broken(lambda bad, change=change: change(bad["rig"]))
        write_json(project / relative, model)

        scene_path = project / "Scenes/Main.sagascene"
        original = load(scene_path)
        animation = {"type": "CharacterAnimation", "rigAssetId": "glb.hero.rig", "playing": "Idle", "speed": 1.0,
                     "transition": 0.2, "clips": [{"name": "Idle", "loop": True}, {"name": "Attack", "loop": False}]}

        def scene(dimension="3D", **changes):
            document = json.loads(json.dumps(original))
            document["dimension"] = dimension
            document["entities"].append({"entityId": "hero", "name": "Hero", "kind": "Part", "place": "World",
                                         "components": [
                TRANSFORM, {**animation, **changes},
                {"type": "MeshRenderer", "meshAssetId": "glb.hero.mesh", "materialAssetId": "glb.hero.material"}]})
            write_json(scene_path, document)
            return codes("compile-scenes", root / "scenes")

        # Without a script manifest the scene build still fails, but not for the character.
        own = {"Scene.Component.CharacterAnimationInvalid", "Scene.Component.CharacterClipMissing",
               "Scene.Asset.Unresolved", "Content.Schema.UnknownField"}
        assert not own & set(scene())
        assert "Scene.Component.CharacterAnimationInvalid" in scene(playing="Swim")
        assert "Scene.Component.CharacterAnimationInvalid" in scene(speed=0)
        assert "Scene.Component.CharacterAnimationInvalid" in scene(transition=9)
        assert "Scene.Component.CharacterClipMissing" in scene(
            clips=[{"name": "Idle", "loop": True}, {"name": "Swim", "loop": True}])
        assert "Scene.Asset.Unresolved" in scene(rigAssetId="glb.other.rig")
        assert "Scene.Component.Unknown" in scene(dimension="2D"), "a character is for 3D scenes"
        assert "Scene.Component.Unknown" not in scene()
