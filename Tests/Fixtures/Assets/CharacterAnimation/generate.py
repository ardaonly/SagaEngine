# SPDX-License-Identifier: MPL-2.0
"""Write small self-contained GLBs into a supplied directory using only Python 3."""

import argparse
import json
from pathlib import Path
import struct


def character(case):
    data = bytearray()
    views, accessors = [], []

    def add(shape, values, *, joints=False, vertex=False, **bounds):
        width = {"SCALAR": 1, "VEC3": 3, "VEC4": 4, "MAT4": 16}[shape]
        assert len(values) % width == 0 and len(data) % 4 == 0
        raw = bytes(values) if joints else struct.pack(f"<{len(values)}f", *values)
        view = dict(buffer=0, byteOffset=len(data), byteLength=len(raw))
        if vertex:
            view["target"] = 34962  # ARRAY_BUFFER
        views.append(view)
        data.extend(raw)
        accessors.append(dict(bufferView=len(views) - 1, componentType=5121 if joints else 5126,
                              type=shape, count=len(values) // width, **bounds))
        return len(accessors) - 1

    # The knee comes first in the skin, last in the node hierarchy. The foot
    # at (0,0,0) must follow the knee even after reordering joints for Saga.
    attrs = {
        "POSITION": add("VEC3", [-0.25, 2, 0, 0, 0, 0, 0.25, 2, 0], vertex=True,
                        min=[-0.25, 0, 0], max=[0.25, 2, 0]),
        "NORMAL": add("VEC3", [0, 0, 1] * 3, vertex=True),
        "JOINTS_0": add("VEC4", [1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0], joints=True, vertex=True),
        "WEIGHTS_0": add("VEC4", [1, 0, 0, 0] * 3, vertex=True),
    }
    inverse_bind = add("MAT4", [
        1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -1, 0, 1,
        1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -2, 0, 1,
    ])
    doc = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0, 1]}],
        "nodes": [
            {"mesh": 0, "skin": 0},
            {"name": "Hips", "translation": [0, 2, 0], "children": [2]},
            {"name": "Knee", "translation": [0, -1, 0]},
        ],
        "meshes": [{"primitives": [{"attributes": attrs}]}],
        "skins": [{"skeleton": 1, "joints": [2, 1], "inverseBindMatrices": inverse_bind}],
        "bufferViews": views, "accessors": accessors,
    }
    if case != "no-clips":
        doc["animations"] = []
        for name, duration, peak in (("Idle", 2, [0, 2.125, 0]),
                                     ("Walk", 1, [0.5, 0, 0, 0.8660254]),
                                     ("Run", 0.5, [0.7071068, 0, 0, 0.7071068])):
            idle = name == "Idle"
            rest = [0, 2, 0] if idle else [0, 0, 0, 1]
            times = [0, duration / 2, duration]
            target = {"node": 1 if idle else 2, "path": "translation" if idle else "rotation"}
            if name == "Walk" and case == "duplicate-time":
                times[1] = 0
            if name == "Walk" and case == "bad-target":
                target["node"] = 99
            keys = add("SCALAR", times, min=[0], max=[duration])
            poses = add("VEC3" if idle else "VEC4", rest + peak + rest)
            if name == "Walk" and case == "short-output":
                accessors[poses]["count"] = 2
            doc["animations"].append({
                "name": name, "samplers": [{"input": keys, "output": poses, "interpolation": "LINEAR"}],
                "channels": [{"sampler": 0, "target": target}],
            })

    doc["buffers"] = [{"byteLength": len(data)}]
    text = json.dumps(doc, separators=(",", ":")).encode()
    text += b" " * (-len(text) % 4)
    return (struct.pack("<4sII", b"glTF", 2, 28 + len(text) + len(data))
            + struct.pack("<I4s", len(text), b"JSON") + text
            + struct.pack("<I4s", len(data), b"BIN\0") + data)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    directory = parser.parse_args().output
    directory.mkdir(parents=True, exist_ok=True)
    for variant in ("locomotion", "no-clips", "duplicate-time", "bad-target", "short-output"):
        (directory / f"{variant}.glb").write_bytes(character(variant))
