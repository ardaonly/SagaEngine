# SPDX-License-Identifier: MPL-2.0
"""Tests for check_scene_rules.py, on the real sources with one change each."""

from __future__ import annotations

import copy
import importlib.util
import sys
import unittest
from pathlib import Path

MODULE_PATH = Path(__file__).resolve().parents[1] / "check_scene_rules.py"
SPEC = importlib.util.spec_from_file_location("check_scene_rules", MODULE_PATH)
assert SPEC is not None and SPEC.loader is not None
scene_rules = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = scene_rules
SPEC.loader.exec_module(scene_rules)


class SceneRulesTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.rules = scene_rules.read_rules(scene_rules.ROOT)

    def setUp(self) -> None:
        self.changed = copy.deepcopy(self.rules)

    def test_the_repository_agrees(self) -> None:
        self.assertEqual(scene_rules.compare(self.rules), [])

    def test_reads_lists_functions_and_shared_branches(self) -> None:
        for who in ("editor", "packager", "game"):
            with self.subTest(who=who):
                self.assertEqual(self.rules[who]["Parallax"], {"type", "factor"})
                self.assertEqual(self.rules[who]["Foldlight"], {"type", "depth", "upright"})
                self.assertIn("verticalFovDegrees", self.rules[who]["Camera"])
                self.assertIn("breakForce", self.rules[who]["Joint2D"])
                self.assertEqual(self.rules[who]["PointLight"], self.rules[who]["SpotLight"])

    def test_a_field_only_the_editor_knows(self) -> None:
        self.changed["editor"]["Collider"].add("bouncy")
        problems = scene_rules.compare(self.changed)
        self.assertEqual(len(problems), 1)
        self.assertIn("Collider: only the editor or only the packager knows bouncy", problems[0])

    def test_a_field_the_game_does_not_read(self) -> None:
        self.changed["game"]["RigidBody"].discard("gravityScale")
        self.assertEqual(scene_rules.compare(self.changed),
                         ["RigidBody: the packager and the game differ in gravityScale."])

    def test_a_component_the_packager_does_not_know(self) -> None:
        del self.changed["packager"]["SceneFade"]
        self.assertEqual(scene_rules.compare(self.changed),
                         ["SceneFade: the packager does not know this component."])

    def test_rules_it_cannot_read_are_a_problem(self) -> None:
        self.changed["game"]["Gravity2D"] = set()
        self.assertIn("cannot find its fields", scene_rules.compare(self.changed)[0])


if __name__ == "__main__":
    unittest.main()
