# SPDX-License-Identifier: MPL-2.0
"""Tests for check_module_boundaries.py, on a small made-up engine tree."""

from __future__ import annotations

import json
import sys
import tempfile
import tomllib
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import check_module_boundaries as cmb  # noqa: E402

RULES = """
[[layers]]
name = "foundation"
modules = ["Runtime/Core", "Runtime/Math"]
[[layers]]
name = "rendering"
modules = ["Runtime/Render"]
[[layers]]
name = "simulation"
modules = ["Runtime/Simulation"]
[[layers]]
name = "editor"
modules = ["Editor/EditorCore"]

[[contracts]]
name = "Runtime never uses the editor"
from = ["Runtime/*"]
to = ["Editor/*"]
indirect = true

[[contracts]]
name = "Simulation runs headless"
from = ["Runtime/Simulation"]
to = ["Runtime/Render"]

[capabilities.wall-clock]
why = "deterministic"
patterns = ['\\bstd::chrono::steady_clock\\b']
banned_in = ["Runtime/Math", "Runtime/Simulation"]

[capabilities.qt]
why = "Qt stays in the editor"
patterns = ['#include\\s*<Q[A-Z]\\w*>']
allowed_in = ["Editor/*"]

[namespaces]
roots = ["SagaEngine"]
"""

CLEAN = {
    "Runtime/Core/Public/SagaEngine/Core/Log.h": "#pragma once\nnamespace SagaEngine::Core { void Log(); }\n",
    "Runtime/Math/Public/SagaEngine/Math/Vec.h": "#pragma once\n#include \"SagaEngine/Core/Log.h\"\nnamespace SagaEngine::Math { struct Vec {}; }\n",
    "Runtime/Render/Public/SagaEngine/Render/Draw.h": "#pragma once\n#include \"SagaEngine/Math/Vec.h\"\nnamespace SagaEngine::Render { void Draw(); }\n",
    "Runtime/Render/Private/SagaEngine/Render/Detail.h": "#pragma once\nnamespace SagaEngine::Render { void Detail(); }\n",
    "Runtime/Simulation/Private/Sim.cpp": (
        "#include \"SagaEngine/Math/Vec.h\"\n"
        "// std::chrono::steady_clock in a comment does not count\n"
        "namespace SagaEngine::Render { class Draw; }  // forward declaration only\n"
        "namespace SagaEngine::Simulation { void Tick() {} }\n"),
    "Runtime/Simulation/Public/SagaEngine/Simulation/Sim.h": "#pragma once\nnamespace SagaEngine::Simulation { void Tick(); }\n",
    "Runtime/Simulation/Tests/SimTests.cpp": "#include \"SagaEngine/Render/Draw.h\"\n",
    "Editor/EditorCore/Private/Panel.cpp": "#include <QWidget>\n#include \"SagaEngine/Render/Draw.h\"\n",
}


class TreeTest(unittest.TestCase):
    def make_tree(self, extra: dict[str, str] | None = None) -> Path:
        folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        for rel, text in {**CLEAN, **(extra or {})}.items():
            path = folder / "Engine" / "Source" / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8")
        (folder / "Config" / "architecture").mkdir(parents=True)
        (folder / "Config" / "architecture" / "modules.toml").write_text(RULES, encoding="utf-8")
        return folder

    def violations(self, extra: dict[str, str] | None = None) -> list[cmb.Violation]:
        root = self.make_tree(extra)
        with mock.patch.object(cmb.subprocess, "run", side_effect=OSError("no git")):
            _, found = cmb.run_checks(root, tomllib.loads(RULES))
        return found

    def keys(self, extra: dict[str, str] | None = None) -> set[str]:
        return {v.key for v in self.violations(extra)}


class CleanTreeTests(TreeTest):
    def test_clean_tree_has_no_violations(self) -> None:
        self.assertEqual(self.keys(), set())

    def test_graph_follows_includes_but_skips_tests(self) -> None:
        root = self.make_tree()
        with mock.patch.object(cmb.subprocess, "run", side_effect=OSError("no git")):
            graph, _ = cmb.run_checks(root, tomllib.loads(RULES))
        self.assertEqual(set(graph.edges["Runtime/Render"]), {"Runtime/Math"})
        self.assertEqual(set(graph.edges["Runtime/Simulation"]), {"Runtime/Math"})
        self.assertEqual(set(graph.edges["Editor/EditorCore"]), {"Runtime/Render"})


class RuleTests(TreeTest):
    def test_lower_layer_using_higher_layer(self) -> None:
        keys = self.keys({"Runtime/Core/Private/Boot.cpp": "#include \"SagaEngine/Render/Draw.h\"\n"})
        self.assertIn("layers|Runtime/Core|Runtime/Render", keys)

    def test_cycle_is_reported_per_edge(self) -> None:
        keys = self.keys({"Runtime/Core/Private/Boot.cpp": "#include \"SagaEngine/Math/Vec.h\"\n"})
        self.assertIn("cycles|Runtime/Core|Runtime/Math", keys)
        self.assertIn("cycles|Runtime/Math|Runtime/Core", keys)

    def test_direct_contract(self) -> None:
        keys = self.keys({"Runtime/Simulation/Private/Draw.cpp": "#include \"SagaEngine/Render/Draw.h\"\n"})
        self.assertIn("contracts|Simulation runs headless|Runtime/Simulation|Runtime/Render", keys)

    def test_indirect_contract_reports_the_path(self) -> None:
        found = self.violations({
            "Editor/EditorCore/Public/SagaEditor/Core/Panel.h": "#pragma once\n",
            "Runtime/Render/Private/Inspect.cpp": "#include \"SagaEditor/Core/Panel.h\"\n",
            "Runtime/Simulation/Private/Draw.cpp": "#include \"SagaEngine/Render/Draw.h\"\n",
        })
        messages = [v.message for v in found if v.rule == "contracts"]
        self.assertIn("Runtime never uses the editor: "
                      "Runtime/Simulation -> Runtime/Render -> Editor/EditorCore", messages)
        self.assertIn("Runtime never uses the editor: Runtime/Render -> Editor/EditorCore", messages)

    def test_private_header_of_another_module(self) -> None:
        keys = self.keys({"Runtime/Simulation/Private/Peek.cpp": "#include \"SagaEngine/Render/Detail.h\"\n"})
        self.assertIn("private|Runtime/Simulation|SagaEngine/Render/Detail.h", keys)

    def test_banned_capability(self) -> None:
        found = self.violations({"Runtime/Math/Private/Timer.cpp": "auto t = std::chrono::steady_clock::now();\n"})
        hit = [v for v in found if v.rule == "capabilities"]
        self.assertEqual([v.key for v in hit], ["capabilities|wall-clock|Engine/Source/Runtime/Math/Private/Timer.cpp"])
        self.assertEqual(hit[0].where, "Engine/Source/Runtime/Math/Private/Timer.cpp:1")

    def test_capability_outside_allowed_modules(self) -> None:
        keys = self.keys({"Runtime/Render/Private/Window.cpp": "#include <QWindow>\n"})
        self.assertIn("capabilities|qt|Engine/Source/Runtime/Render/Private/Window.cpp", keys)

    def test_code_in_another_modules_namespace(self) -> None:
        keys = self.keys({"Runtime/Simulation/Private/Fake.cpp":
                          "namespace SagaEngine {\nnamespace Render {\nvoid Draw() {}\n}\n}\n"})
        self.assertIn("namespaces|SagaEngine::Render|Engine/Source/Runtime/Simulation/Private/Fake.cpp", keys)

    def test_using_directive_is_not_a_namespace_definition(self) -> None:
        keys = self.keys({"Runtime/Simulation/Private/Use.cpp":
                          "void F() { using namespace SagaEngine::Render; }\n"})
        self.assertFalse(any(k.startswith("namespaces|") for k in keys))

    def test_module_without_layer(self) -> None:
        keys = self.keys({"Runtime/Audio/Private/Mixer.cpp": "void Mix() {}\n"})
        self.assertIn("unlisted|Runtime/Audio", keys)


class BaselineTests(TreeTest):
    def run_main(self, root: Path, *args: str) -> int:
        with mock.patch.object(cmb.subprocess, "run", side_effect=OSError("no git")), \
                mock.patch("builtins.print"):
            return cmb.main(["--root", str(root), *args])

    def test_known_violations_pass_and_new_ones_warn_or_fail_when_strict(self) -> None:
        root = self.make_tree({"Runtime/Core/Private/Boot.cpp": "#include \"SagaEngine/Render/Draw.h\"\n"})
        self.assertEqual(self.run_main(root), 0)
        self.assertEqual(self.run_main(root, "--strict"), 1)
        self.assertEqual(self.run_main(root, "--update-baseline"), 0)
        baseline = json.loads((root / cmb.BASELINE).read_text(encoding="utf-8"))
        self.assertIn("layers|Runtime/Core|Runtime/Render", baseline["violations"])
        self.assertEqual(self.run_main(root, "--strict"), 0)
        (root / "Engine/Source/Runtime/Math/Private/Timer.cpp").parent.mkdir(parents=True, exist_ok=True)
        (root / "Engine/Source/Runtime/Math/Private/Timer.cpp").write_text(
            "auto t = std::chrono::steady_clock::now();\n", encoding="utf-8")
        self.assertEqual(self.run_main(root), 0)
        self.assertEqual(self.run_main(root, "--strict"), 1)

    def test_summary_has_table_and_graph(self) -> None:
        root = self.make_tree({"Runtime/Core/Private/Boot.cpp": "#include \"SagaEngine/Render/Draw.h\"\n"})
        summary = root / "summary.md"
        with mock.patch.dict("os.environ", {"GITHUB_STEP_SUMMARY": str(summary)}):
            self.run_main(root, "--summary")
        text = summary.read_text(encoding="utf-8")
        self.assertIn("## Module boundaries", text)
        self.assertIn("```mermaid", text)
        self.assertIn("linkStyle", text)  # the new violation is drawn red


if __name__ == "__main__":
    unittest.main()
