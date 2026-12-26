# SPDX-License-Identifier: MPL-2.0
"""Round-trip an editable cube with an inset and a tapered top through the asset CLI."""

import base64
import copy
import math
import shutil
import struct
import tempfile
from pathlib import Path


def check_quad_mesh(run_cli, load, write_json, repo_root):
    vertices = [[-1,-1,-1], [1,-1,-1], [1,1,-1], [-1,1,-1],
                [-1,-1,1], [1,-1,1], [1,1,1], [-1,1,1]]
    faces = [[4,5,6,7], [1,0,3,2], [5,1,2,6], [0,4,7,3], [7,6,2,3], [0,1,5,4]]
    for y, radius in [(1, 0.75), (2, 0.5)]:
        cap = list(range(len(vertices), len(vertices)+4))
        for i in faces[4]:
            x, _, z = vertices[i]
            vertices.append([math.copysign(radius, x), y, math.copysign(radius, z)])
        for i, a in enumerate(faces[4]):
            j = (i+1) % 4
            faces.append([a, faces[4][j], cap[j], cap[i]])
        faces[4] = cap
    mesh = {"vertices": vertices, "faces": faces}
    model = {"schemaVersion": 2, "kind": "static-model", "assetId": "drawing.tower",
             "geometry": {"quadMesh": mesh},
             "material": {"baseColor": [0.2, 0.7, 1, 1], "shaderDependency": "renderer.solid"},
             "provenance": {"license": "LicenseRef-Project", "author": "Test", "origin": "Saga Studio drawing"}}
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp) / "project"
        shutil.copytree(repo_root / "Samples/EmptyProject", project, ignore=shutil.ignore_patterns("Build", ".saga"))
        manifest = project / "EmptyProject.sagaproj"
        info = load(manifest)
        file = "Content/Models/drawing.tower/model.asset.json"
        info["assets"].append({"id": "drawing.tower", "kind": "static-model", "path": file})
        write_json(manifest, info)
        output = Path(tmp) / "out"
        current = output / "manifests/current.json"

        def compile_mesh(data):
            write_json(project / file, {**model, "geometry": {"quadMesh": data}})
            before = (project / file).read_bytes()
            result = run_cli("compile-assets", "--project", str(manifest), "--out", str(output))
            assert (project / file).read_bytes() == before
            return result

        result = compile_mesh(mesh)
        assert result.returncode == 0, result.stdout + result.stderr
        stable = current.read_bytes()
        docs = {e["artifactId"]: load(output / e["path"])["payload"] for e in load(current)["artifacts"]}
        data = docs["drawing.tower.mesh"]
        points = list(struct.iter_unpack("<8f", base64.b64decode(data["verticesF32"])))
        indices = list(struct.iter_unpack("<3I", base64.b64decode(data["indicesU32"])))
        assert len(points) == 4*len(faces) and len(indices) == 2*len(faces)
        assert docs["drawing.tower.material"]["baseColor"] == model["material"]["baseColor"]
        for i, f in enumerate(faces):
            quad = points[i*4:i*4+4]
            assert [list(v[:3]) for v in quad] == [vertices[k] for k in f]
            assert [v[6:] for v in quad] == [(0,1), (1,1), (1,0), (0,0)]
            assert len({v[3:6] for v in quad}) == 1
        for a, b, c in indices:
            p, q, r = points[a], points[b], points[c]
            ab = [q[k]-p[k] for k in range(3)]
            ac = [r[k]-p[k] for k in range(3)]
            normal = [ab[(k+1)%3]*ac[(k+2)%3]-ab[(k+2)%3]*ac[(k+1)%3] for k in range(3)]
            assert math.dist([x/math.hypot(*normal) for x in normal], p[3:6]) < 1e-6

        for mutate in [lambda m: m["faces"].pop(),
                       lambda m: m["faces"][1].reverse(),
                       lambda m: m["faces"][0].__setitem__(0, 900),
                       lambda m: m["vertices"][0].__setitem__(0, 1e20),
                       lambda m: m["vertices"][8].__setitem__(1, 1.2),
                       lambda m: m["faces"].extend(m["faces"]*40)]:
            broken = copy.deepcopy(mesh)
            mutate(broken)
            assert compile_mesh(broken).returncode == 1
            diagnostics = load(output / "compile-result.json")["diagnostics"]
            assert "Asset.Source.QuadMeshInvalid" in [d["code"] for d in diagnostics]
            assert current.read_bytes() == stable

        # Move the same cap below the rim. The bottom faces out while the
        # four side normals now face into the recess, including off-center cuts.
        pocket = copy.deepcopy(mesh)
        for i in range(8, 16):
            x, _, z = vertices[i]
            pocket["vertices"][i] = [math.copysign(0.5, x) - 0.25,
                                     1.0 if i < 12 else 0.25, math.copysign(0.25, z)]
        result = compile_mesh(pocket)
        assert result.returncode == 0, result.stdout + result.stderr
        entry = next(e for e in load(current)["artifacts"] if e["artifactId"] == "drawing.tower.mesh")
        payload = load(output / entry["path"])["payload"]
        points = list(struct.iter_unpack("<8f", base64.b64decode(payload["verticesF32"])))
        assert len(points) == 56
        assert all(p[1] == 0.25 and p[3:6] == (0, 1, 0) for p in points[16:20])
        for i in range(10, 14):
            p = points[4*i]
            toward_center = (-0.25 - p[0], 0, -p[2])
            assert sum(a*b for a, b in zip(p[3:6], toward_center)) > 0
        assert load(project / file)["geometry"]["quadMesh"] == pocket
