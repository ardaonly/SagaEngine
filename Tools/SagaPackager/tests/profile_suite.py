# SPDX-License-Identifier: MPL-2.0
"""Black-box checks for a single editable contour in a static model."""

import base64
import copy
import math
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


def check_solid(mesh, flat, depth, rect=(0, 0, 1, 1), body_uv=None):
    raw = base64.b64decode(mesh["verticesF32"])
    indices = base64.b64decode(mesh["indicesU32"])
    # The front stays byte-identical, including pivot, winding and atlas coordinates.
    assert raw.startswith(base64.b64decode(flat["verticesF32"]))
    assert indices.startswith(base64.b64decode(flat["indicesU32"]))
    vertices = list(struct.iter_unpack("<8f", raw))
    triangles = list(struct.iter_unpack("<3I", indices))
    n = len(base64.b64decode(flat["verticesF32"])) // 32
    assert len(vertices) == 6 * n and len(triangles) == 4 * n - 4
    back_z = struct.unpack("<f", struct.pack("<f", -depth))[0]
    for front, back in zip(vertices[:n], vertices[n:2*n]):
        assert back == (*front[:2], back_z, 0, 0, -1, *(body_uv or front[6:]))

    left, top, right, bottom = rect
    lengths = [math.dist(vertices[i][:2], vertices[(i+1) % n][:2]) for i in range(n)]
    perimeter = sum(lengths)
    distance = 0
    for i, length in enumerate(lengths):
        a, b = vertices[i], vertices[(i+1) % n]
        start = 2*n + 4*i
        wall = vertices[start:start+4]
        assert [v[:3] for v in wall] == [a[:3], (*a[:2], back_z), (*b[:2], back_z), b[:3]]
        outward = ((b[1]-a[1])/length, (a[0]-b[0])/length, 0)
        for v in wall:
            assert math.dist(v[3:6], outward) < 1e-6
            u = left + (distance if v[:2] == a[:2] else distance + length) / perimeter * (right-left)
            assert math.dist(v[6:], body_uv or (u, top if v[2] == 0 else bottom)) < 1e-6
        distance += length

    # Weld by position for this check: normals split the shared seams in the buffer.
    edges = set()
    for tri in triangles:
        a, b, c = (vertices[k] for k in tri)
        ab = [b[k] - a[k] for k in range(3)]
        ac = [c[k] - a[k] for k in range(3)]
        cross = [ab[j]*ac[k] - ab[k]*ac[j] for j, k in ((1, 2), (2, 0), (0, 1))]
        assert a[3:6] == b[3:6] == c[3:6]
        assert sum(x*y for x, y in zip(cross, a[3:6])) > 0
        for edge in ((a[:3], b[:3]), (b[:3], c[:3]), (c[:3], a[:3])):
            assert edge not in edges
            edges.add(edge)
    assert all((b, a) in edges for a, b in edges)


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

        def cook(**changes):
            return compile_model({**source, "geometry": {"profile": {**profile, **changes}}})

        body = (0.875, 0.5)
        solid = cook(thickness=0.22, uvRect=rect, bodyUv=body)
        check_solid(solid["sign.mesh"], atlas["sign.mesh"], 0.22, rect, body)
        assert solid["sign.material"] == first["sign.material"]
        assert cook(thickness=0, uvRect=rect, bodyUv=body) == atlas
        deeper = cook(thickness=0.4, uvRect=rect)
        check_solid(deeper["sign.mesh"], atlas["sign.mesh"], 0.4, rect)
        assert cook(thickness=0) == first
        # Cubic handles are absolute source coordinates. The pivot is applied
        # once, after sampling. Only the lower edge of this panel is curved.
        panel = points([(1, 3), (5, 3), (5, 5), (1, 5)])
        panel[0]["outHandle"] = [2, 1]
        panel[1]["inHandle"] = [4, 1]
        bent = cook(points=panel, uvRect=rect)
        curved = bent["sign.mesh"]
        xyz = [v[:3] for v in struct.iter_unpack("<8f", base64.b64decode(curved["verticesF32"]))]
        assert len(xyz) == 19 and (0.0, -2.5, 0.0) in xyz
        assert (-2.0, -1.0, 0.0) in xyz and (2.0, 1.0, 0.0) in xyz
        assert cook(points=panel[1:] + panel[:1], uvRect=rect) == bent
        reverse = list(reversed(copy.deepcopy(panel)))
        for node in reverse:
            if "outHandle" in node:
                node["inHandle"] = node.pop("outHandle")
            elif "inHandle" in node:
                node["outHandle"] = node.pop("inHandle")
        assert cook(points=reverse, uvRect=rect) == bent
        body_mesh = cook(points=panel, uvRect=rect, thickness=0.25)["sign.mesh"]
        check_solid(body_mesh, curved, 0.25, rect)
        # The closing edge may also have just one handle.
        closing = points([(1, 3), (5, 3), (5, 5), (1, 5)])
        closing[0]["inHandle"] = [0, 4]
        assert len(base64.b64decode(cook(points=closing)["sign.mesh"]["verticesF32"])) == 19 * 32

        # Retain collinear boundary points, even at the point limit.
        edge = [i / 16 - 2 for i in range(64)]
        box = ([(x, -2) for x in edge] + [(2, y) for y in edge] +
               [(-x, 2) for x in edge] + [(-2, -y) for y in edge])
        for contour, depth in ((box, 16384), ([(-2, -2), (2, -2), (2, 2)], 0.00001)):
            shape = {"pivot": [0, 0], "points": points(contour)}
            flat = cook(**shape)["sign.mesh"]
            check_surface(flat, contour)
            check_solid(cook(**shape, thickness=depth)["sign.mesh"], flat, depth)
        edited = copy.deepcopy(source)
        edited["geometry"]["profile"]["points"][3]["position"][0] += 1
        assert {k for k, v in compile_model(edited).items() if v != first[k]} == {"sign.mesh"}
        reversed_points = list(reversed(profile["points"]))
        rotated = reversed_points[2:] + reversed_points[:2]
        assert cook(points=rotated) == first
        assert cook(points=rotated, thickness=0.4, uvRect=rect) == deeper
        compile_model(source)
        assert current.read_bytes() == stable

        crossing = copy.deepcopy(panel)
        crossing[0]["outHandle"] = [2, 7]
        crossing[1]["inHandle"] = [4, 7]
        compile_model({**source, "geometry": {"profile": {**profile, "points": crossing}}},
                      "Asset.Source.ProfileIntersection")
        full = [{**p, "outHandle": [1, 1]} for p in points(box[:65])]
        for change, code in (
            ({"points": full}, "ProfilePointCount"),
            ({"points": [{**panel[0], "inHandle": None}, *panel[1:]]}, "ProfileInvalid"),
            ({"points": [{**panel[0], "outHandle": [0]}, *panel[1:]]}, "ProfileInvalid"),
            ({"points": [{**panel[0], "outHandle": [0, 16385]}, *panel[1:]]}, "ProfileInvalid"),
            ({"points": [{**panel[0], "inHandle": [True, 0]}, *panel[1:]]}, "ProfileInvalid"),
            ({"thickness": -1}, "ProfileThickness"),
            ({"thickness": 0.000001}, "ProfileThickness"),
            ({"thickness": 16385}, "ProfileThickness"),
            ({"thickness": "0.22"}, "ProfileThickness"),
            ({"thickness": False}, "ProfileThickness"),
            ({"thickness": None}, "ProfileThickness"),
            ({"bodyUv": [0, 2]}, "ProfileInvalid"),
            ({"bodyUv": [0]}, "ProfileInvalid"),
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
