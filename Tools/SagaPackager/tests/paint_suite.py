# SPDX-License-Identifier: MPL-2.0
"""Editable marks are source data. Only the rendered sprite travels to the game."""

import base64
import shutil
import struct
import tempfile
from pathlib import Path


def check_paint(run_cli, load, write_json, repo_root):
    def mark(kind, points, color=0x112233, size=10):
        return {"type": kind, "color": color, "size": size, "points": points}

    shapes = [mark("rect", [[80, 120], [20, 40]]),
              mark("oval", [[40, 50], [100, 90]], 0xCC5500),
              mark("line", [[200, 80], [110, 80]]),
              mark("brush", [[85, 60], [125, 100], [125, 120]], 0x008811),
              mark("erase", [[30, 60], [30, 70]]), mark("brush", [[480, 360]])]
    model = {"schemaVersion": 2, "assetId": "drawing.art", "kind": "static-model",
             "geometry": {"paint": {"shapes": shapes}},
             "material": {"baseColor": [1, 1, 1, 1], "surface": "sprite", "shaderDependency": "renderer.solid"},
             "provenance": {"license": "LicenseRef-Project", "author": "Test", "origin": "Saga Studio drawing"}}
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp) / "project"
        shutil.copytree(repo_root / "Samples/EmptyProject", project, ignore=shutil.ignore_patterns("Build", ".saga"))
        manifest = project / "EmptyProject.sagaproj"
        info = load(manifest)
        file = "Content/Models/drawing.art/model.asset.json"
        info["assets"].append({"id": "drawing.art", "kind": "static-model", "path": file})
        write_json(manifest, info)
        output = Path(tmp) / "out"
        current = output / "manifests/current.json"

        def compile_art():
            write_json(project / file, model)
            before = (project / file).read_bytes()
            result = run_cli("compile-assets", "--project", str(manifest), "--out", str(output))
            assert before == (project / file).read_bytes()
            return result

        result = compile_art()
        assert result.returncode == 0, result.stdout + result.stderr
        stable = current.read_bytes()
        docs = {e["artifactId"]: load(output / e["path"])["payload"] for e in load(current)["artifacts"]}
        mesh = docs["drawing.art.mesh"]
        vertices = list(struct.iter_unpack("<8f", base64.b64decode(mesh["verticesF32"])))
        assert [v[:2] for v in vertices] == [(-2, -1.5), (2, -1.5), (2, 1.5), (-2, 1.5)]
        assert [v[6:] for v in vertices] == [(0, 1), (1, 1), (1, 0), (0, 0)]
        material = docs["drawing.art.material"]
        assert material["surface"] == "sprite" and "shapes" not in material
        tex = material["albedo"]
        assert (tex["width"], tex["height"]) == (960, 720)
        pixels = base64.b64decode(tex["rgba8"])
        assert len(pixels) == 960 * 720 * 4

        def sample(x, y):
            start = 4 * (int(y * 2) * 960 + int(x * 2))
            return pixels[start:start+4].hex()

        for xy in [(2, 2), (30, 65), (105, 70), (89, 50), (125, 127)]:
            assert sample(*xy) == "00000000", xy
        for xy in [(21, 41), (41, 51), (155, 80), (204, 80), (479, 359)]:
            assert sample(*xy) == "112233ff", xy
        assert sample(60, 72) == "cc5500ff"
        for xy in [(105, 80), (125, 110), (125, 124)]:
            assert sample(*xy) == "008811ff", xy

        for bad in [[], shapes * 86, [mark("brush", [[1, 2]] * 16385)], [mark("arc", [[1, 2]])],
                    [mark("rect", [[1, 1], [1, 8]])], [mark("brush", [[0, 361]])], [mark("line", [[1, 2]])],
                    [mark("erase", [[0, 0]], size=0)], [mark("brush", [[1, 2]], color=-1)],
                    [{**shapes[0], "extra": True}], [mark("oval", [[1.5, 4], [9, 8]])]]:
            model["geometry"]["paint"]["shapes"] = bad
            result = compile_art()
            assert result.returncode != 0 and "Asset.Source.PaintInvalid" in result.stdout + result.stderr
            assert current.read_bytes() == stable
