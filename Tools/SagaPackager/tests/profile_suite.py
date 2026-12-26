# SPDX-License-Identifier: MPL-2.0
"""Black-box checks for a single editable contour in a static model."""

import base64
import copy
import shutil
import struct
import tempfile
from pathlib import Path


def points(positions):
    return [{"id": f"p{i}", "position": xy} for i, xy in enumerate(positions)]


def check_surface(mesh, outline, rect=(0, 0, 1, 1)):
    assert set(mesh) == {"primitive", "verticesF32", "indicesU32"}
    assert mesh["primitive"] == "triangles"
    vertices = list(struct.iter_unpack("<8f", base64.b64decode(mesh["verticesF32"])))
    triangles = list(struct.iter_unpack("<3I", base64.b64decode(mesh["indicesU32"])))
    assert len(vertices) == len(outline) and len(triangles) == len(outline) - 2
    assert {v[:2] for v in vertices} == set(outline)
    left, top, right, bottom = rect
    for x, y, z, nx, ny, nz, u, v in vertices:
        assert (z, nx, ny, nz) == (0, 0, 0, 1)
        assert u == left + (x + 2) / 4 * (right - left)
        assert v == top + (2 - y) / 4 * (bottom - top)

    # Interior edges cancel. The remaining boundary must be the original
    # concave contour, not the convex hull or a fan across the notches.
    boundary = set()
    for i, j, k in triangles:
        a, b, c = (vertices[n] for n in (i, j, k))
        assert (b[0] - a[0]) * (c[1] - a[1]) > (b[1] - a[1]) * (c[0] - a[0])
        for edge in ((a[:2], b[:2]), (b[:2], c[:2]), (c[:2], a[:2])):
            assert edge not in boundary
            if edge[::-1] in boundary:
                boundary.remove(edge[::-1])
            else:
                boundary.add(edge)
    assert boundary == set(zip(outline, outline[1:] + outline[:1]))


def check_profiles(run_cli, load, write_json, repo_root: Path) -> None:
    outline = [(-2, -1), (0, -1), (0, -2), (2, 0), (0, 2), (0, 1), (-2, 1)]
    profile = {"layerId": "sign", "pivot": [3, 4], "closed": True,
               "points": points([[x + 3, y + 4] for x, y in outline])}
    source = {"schemaVersion": 2, "kind": "static-model", "assetId": "sign",
              "geometry": {"profile": profile},
              "material": {"baseColor": [0.25, 0.5, 1, 1], "shaderDependency": "renderer.solid",
                           "albedo": {"width": 1, "height": 1, "rgba8": "/wAA/w=="}},
              "provenance": {"license": "CC0-1.0", "author": "Fixture", "origin": "drawing"}}
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp) / "project"
        shutil.copytree(repo_root / "Samples/EmptyProject", project, ignore=shutil.ignore_patterns("Build", ".saga"))
        manifest = project / "EmptyProject.sagaproj"
        info = load(manifest)
        relative = "Content/Models/sign/model.asset.json"
        info["assets"].append({"id": "sign", "kind": "static-model", "path": relative})
        write_json(manifest, info)
        output = Path(tmp) / "compiled"
        current = output / "manifests/current.json"

        def compile_model(model, error=None):
            write_json(project / relative, model)
            before = (project / relative).read_bytes()
            result = run_cli("compile-assets", "--project", str(manifest), "--out", str(output))
            assert (project / relative).read_bytes() == before
            if error:
                assert result.returncode == 1, result.stderr + result.stdout
                diagnostics = load(output / "compile-result.json")["diagnostics"]
                codes = [item["code"] for item in diagnostics]
                assert error in codes and "Content.Compiler.InternalFailure" not in codes, diagnostics
                assert current.read_bytes() == stable
                return diagnostics
            assert result.returncode == 0, result.stderr + result.stdout
            return {e["artifactId"]: load(output / e["path"])["payload"] for e in load(current)["artifacts"]}

        first = compile_model(source)
        check_surface(first["sign.mesh"], outline)
        assert first["sign.material"]["baseColor"] == source["material"]["baseColor"]
        assert first["sign.material"]["albedo"] == source["material"]["albedo"]
        stable = current.read_bytes()
        rect = [0.0625, 0.125, 0.6875, 0.875]
        atlas = compile_model({**source, "geometry": {"profile": {**profile, "uvRect": rect}}})
        check_surface(atlas["sign.mesh"], outline, rect)
        assert atlas["sign.material"] == first["sign.material"]
        # Retain collinear boundary points, even at the point limit.
        edge = [i / 16 - 2 for i in range(64)]
        box = ([(x, -2) for x in edge] + [(2, y) for y in edge] +
               [(-x, 2) for x in edge] + [(-2, -y) for y in edge])
        for contour in (box, [(-2, -2), (2, -2), (2, 2)]):
            shape = {**profile, "pivot": [0, 0], "points": points(contour)}
            check_surface(compile_model({**source, "geometry": {"profile": shape}})["sign.mesh"], contour)
        edited = copy.deepcopy(source)
        edited["geometry"]["profile"]["points"][3]["position"][0] += 1
        assert {k for k, v in compile_model(edited).items() if v != first[k]} == {"sign.mesh"}
        reversed_points = list(reversed(profile["points"]))
        rotated = reversed_points[2:] + reversed_points[:2]
        assert compile_model({**source, "geometry": {"profile": {**profile, "points": rotated}}}) == first
        compile_model(source)
        assert current.read_bytes() == stable

        for change, code in (
            ({"closed": False}, "ProfileOpen"),
            ({"pivot": [0]}, "ProfileInvalid"),
            ({"uvRect": [0, 0, 1, 1.1]}, "ProfileInvalid"),
            ({"uvRect": [1, 0, 0, 1]}, "ProfileInvalid"),
            ({"points": points([(0, 0), (1, 1)])}, "ProfilePointCount"),
            ({"points": [None] * 257}, "ProfilePointCount"),
            ({"points": points([(0, 0), (2, 2), (0, 2), (2, 0)])}, "ProfileIntersection"),
            ({"points": points([(0, 0), (2, 0), (2, 2), (1, 0), (0, 2)])}, "ProfileIntersection"),
            ({"points": points([(0, 0), (3, 0), (1, 0)])}, "ProfileDegenerate"),
            ({"points": points([(0, 0), (1, 0), (0, 0)])}, "ProfileDuplicatePoint"),
            ({"points": points([(0, 0), (0.000001, 0), (1, 2)])}, "ProfileShortEdge"),
            ({"points": points([(0, 0), (1, 2), (1e20, 1)])}, "ProfileInvalid"),
            ({"points": [{**p, "id": "same"} for p in profile["points"]]}, "ProfileInvalid"),
            ({"points": [None] * 3}, "ProfileInvalid"),
        ):
            errors = compile_model({**source, "geometry": {"profile": {**profile, **change}}}, "Asset.Source." + code)
            if code == "ProfileIntersection":
                assert all(f"p{i}" in errors[0]["message"] for i in range(4))
        for version in (3, "2", None):
            compile_model({**source, "schemaVersion": version}, "Content.Schema.VersionUnsupported")
        for geometry in ({"profile": {**profile, "holes": []}}, {**source["geometry"], "indicesU32": "AAAA"}):
            compile_model({**source, "geometry": geometry}, "Content.Schema.UnknownField")
        compile_model({**source, "geometry": {}}, "Asset.Source.ProfileInvalid")
        compile_model({**source, "schemaVersion": 1}, "Asset.Source.ModelGeometryInvalid")
        assert compile_model(source) == first
        assert current.read_bytes() == stable
