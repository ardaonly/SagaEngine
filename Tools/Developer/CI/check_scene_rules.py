#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Checks that the editor, the packager and the game read the same scenes.

Each of the three has its own list of scene components and of the fields every
component may have. When one of them learns a new component or field and the
others do not, a scene opens in the editor but does not play, or plays in the
editor but cannot be exported. This script reads the three lists from the
source and compares them.

It compares component and field names. It does not compare the numbers a field
accepts.

The packager turns some components into others on the way, such as an asset's
name into its hash; COMPILED lists those changes.

    check_scene_rules.py [--github]
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
PLAY = "Engine/Source/Runtime/SagaRuntime/Private/SagaRuntime/Play/"
EDITING = "Engine/Source/Editor/EditorAuthoring/Private/SagaEditor/SceneEditing/"
EDITOR = (EDITING + "SceneDocumentValidation.cpp", EDITING + "Tilemap.cpp", PLAY + "RuntimePlayContractsDetail.h")
GAME = (PLAY + "RuntimePlayContractsScene.cpp", PLAY + "RuntimePlayContractsDetail.h")
PACKAGER = ("Tools/SagaPackager/src/ContentCompiler.cs", "Tools/SagaPackager/src/ContentCompiler.Sprites.cs",
            "Tools/SagaPackager/src/ContentCompiler.Tilemap.cs", "Tools/SagaPackager/src/CharacterCompiler.cs")

# What the packager adds to and takes from a component before the game reads it.
COMPILED: dict[str, tuple[set[str], set[str]]] = {
    "MeshRenderer": ({"meshHash", "materialHash"}, set()),
    "Sprite": (set(), {"spriteAssetId"}),
    "CharacterAnimation": ({"rigHash"}, set()),
    "BehaviorAttachment": ({"scriptArtifactLogicalId"}, set()),
    "ScriptBehavior": ({"scriptArtifactLogicalId"}, {"authoringSource"}),
}
# The packager turns a Tilemap's cells into objects, so the game never sees one.
NOT_IN_GAME = {"Tilemap"}

# The functions behind a name the editor calls.
CALLED_AS = {"ParseFoldlight": "ReadFoldlight"}
STRING_RE = re.compile(r'"(\w+)"')
SPREAD_RE = re.compile(r'string spread = \w+ \? "(\w+)" : "(\w+)"')
FIELD_RE = re.compile(r'(?:value\.contains\(|value\[|value, )"(\w+)"')
CPP_LIST_RE = re.compile(r"\{((?:[^{}();])*)\}")
CS_LIST_RE = re.compile(r"\[((?:\s*\"\w+\"\s*,?)+)\]")
CPP_CALL_RE = re.compile(r"\b((?:Read|Parse)[A-Z]\w+|\w+Problem)\(\s*component\b")
CS_CALL_RE = re.compile(r"\b((?:Check|Compile)[A-Z]\w+)\(\s*component\b")


def lists_with_type(text: str, pattern: re.Pattern[str]) -> set[str]:
    """Every name in the lists that hold "type": a component's own fields."""
    fields: set[str] = set()
    for body in pattern.findall(text):
        names = set(STRING_RE.findall(body))
        if "type" in names and len(names) > 1:
            fields |= names
    return fields


def function_body(text: str, name: str) -> str:
    """From a function's definition to the closing brace in its own column."""
    match = re.search(rf"^( *)(?![ /])[^\n;=]*\b{name}\((?:[^;{{}}])*\)\s*\n?\s*\{{", text, re.M)
    if not match:
        return ""
    end = re.search(rf"^{match.group(1)}\}}", text[match.end():], re.M)
    return text[match.start():match.end() + (end.start() if end else 0)]


def branches(text: str, pattern: re.Pattern[str]) -> dict[str, str]:
    """Each component's part of the code; names that share one get the same."""
    found = [(m.start(), m.group(1)) for m in pattern.finditer(text)]
    parts: dict[str, str] = {}
    waiting: list[str] = []
    for index, (start, name) in enumerate(found):
        end = found[index + 1][0] if index + 1 < len(found) else len(text)
        part = text[start:end]
        waiting.append(name)
        if "component" not in part:
            continue
        for shared in waiting:
            parts[shared] = parts.get(shared, "") + part
        waiting = []
    return parts


def component_fields(texts: list[str], start: str, end: str, branch: re.Pattern[str],
                     fields: re.Pattern[str], calls: re.Pattern[str]) -> dict[str, set[str]]:
    main = texts[0]
    first = main.index(start)
    main = main[first:main.index(end, first)]
    everything = "\n".join(texts)
    result = {}
    for name, part in branches(main, branch).items():
        code = part
        for called in calls.findall(part):
            code += function_body(everything, CALLED_AS.get(called, called))
        # A short reader takes its fields one by one and has no list.
        result[name] = lists_with_type(code, fields) or set(FIELD_RE.findall(code))
        # The editor names a camera's one changing field through a variable.
        if changing := SPREAD_RE.search(part):
            result[name] |= set(changing.groups())
    return result


def read_rules(root: Path) -> dict[str, dict[str, set[str]]]:
    def texts(paths: tuple[str, ...]) -> list[str]:
        return [(root / path).read_text(encoding="utf-8") for path in paths]

    cpp = re.compile(r'\btype == "(\w+)"(?! \?|;)')
    return {
        "editor": component_fields(texts(EDITOR), 'if (type == "Transform")', "Scene.ComponentUnknown",
                                   cpp, CPP_LIST_RE, CPP_CALL_RE),
        "packager": component_fields(texts(PACKAGER), 'case "Transform":', "Scene.Component.Unknown",
                                     re.compile(r'case "(\w+)"'), CS_LIST_RE, CS_CALL_RE),
        "game": component_fields(texts(GAME), 'if (type == "Transform")', "Runtime.Scene.ComponentUnknown",
                                 cpp, CPP_LIST_RE, CPP_CALL_RE),
    }


def compare(rules: dict[str, dict[str, set[str]]]) -> list[str]:
    problems = []
    for name in sorted(set().union(*rules.values())):
        unreadable = False
        for who, components in rules.items():
            if name not in components:
                if not (who == "game" and name in NOT_IN_GAME):
                    problems.append(f"{name}: the {who} does not know this component.")
                unreadable = True
            elif not components[name]:
                problems.append(f"{name}: this check cannot find its fields in the {who}; "
                                "update Tools/Developer/CI/check_scene_rules.py.")
                unreadable = True
        source, written = rules["editor"].get(name, set()), rules["packager"].get(name, set())
        if source and written and source != written:
            problems.append(f"{name}: only the editor or only the packager knows "
                            f"{', '.join(sorted(source ^ written))}.")
        if unreadable:
            continue
        added, removed = COMPILED.get(name, (set(), set()))
        expected = (written | added) - removed
        if expected != rules["game"][name]:
            problems.append(f"{name}: the packager and the game differ in "
                            f"{', '.join(sorted(expected ^ rules['game'][name]))}.")
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--github", action="store_true", help="print findings as GitHub annotations")
    args = parser.parse_args(argv)
    rules = read_rules(ROOT)
    problems = compare(rules)
    for problem in problems:
        print(f"::error title=Scene rules::{problem}" if args.github else problem)
    print(f"Scene rules: {len(rules['editor'])} components, {len(problems)} difference(s).")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
