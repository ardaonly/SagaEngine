# SPDX-License-Identifier: MPL-2.0

from __future__ import annotations

import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock


MODULE_PATH = Path(__file__).resolve().parents[1] / "check_repository_hygiene.py"
SPEC = importlib.util.spec_from_file_location("check_repository_hygiene", MODULE_PATH)
assert SPEC is not None and SPEC.loader is not None
hygiene = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = hygiene
SPEC.loader.exec_module(hygiene)


def block(name: str) -> str:
    """Fourteen meaningful lines, identical for the same name."""
    body = "\n".join(f"    total += values[{i}] * weights[{i}] + {name}Bias;" for i in range(14))
    return f"int {name}(const int* values, const int* weights)\n{{\n    int total = 0;\n{body}\n    return total;\n}}\n"


class RepositoryHygieneTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)
        subprocess.run(["git", "init", "-q", str(self.root)], check=True)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def write(self, rel: str, text: str) -> None:
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        subprocess.run(["git", "-C", str(self.root), "add", rel], check=True)

    def run_check(self, *extra: str) -> int:
        baseline = self.root / "baseline.json"
        return hygiene.main(["--root", str(self.root), "--baseline", str(baseline), *extra])

    def findings(self, check: str) -> list:
        return [f for f in hygiene.run_checks(self.root, [check], 12) if f.check == check]

    def test_conflict_marker_is_found(self) -> None:
        self.write("Engine/Source/Runtime/Physics/World.h",
                   "<<<<<<< ours\nint a;\n=======\nint b;\n>>>>>>> theirs\n")
        found = self.findings("conflict-markers")
        self.assertEqual([f.key for f in found],
                         ["Engine/Source/Runtime/Physics/World.h:1",
                          "Engine/Source/Runtime/Physics/World.h:5"])

    def test_markdown_rule_lines_are_not_conflicts(self) -> None:
        self.write("Docs/Guide.md", "Title\n=======\n\ntext\n")
        self.assertEqual(self.findings("conflict-markers"), [])

    def test_same_type_in_two_modules_is_found(self) -> None:
        self.write("Engine/Source/Runtime/Physics/Public/RigidBody.h", "struct RigidBody {\n};\n")
        self.write("Engine/Source/Runtime/Simulation/Public/Body.h",
                   "class SAGA_API RigidBody final : public Base {\n};\n")
        found = self.findings("duplicate-types")
        self.assertEqual([f.key for f in found], ["cpp:RigidBody"])

    def test_forward_declaration_is_not_a_definition(self) -> None:
        self.write("Engine/Source/Runtime/Physics/Public/RigidBody.h", "struct RigidBody {\n};\n")
        self.write("Engine/Source/Runtime/Simulation/Public/Body.h", "struct RigidBody;\n")
        self.assertEqual(self.findings("duplicate-types"), [])

    def test_unlisted_source_and_unused_header_are_orphans(self) -> None:
        self.write("CMakeLists.txt", "add_library(Core Engine/Core/Used.cpp)\n")
        self.write("Engine/Core/Used.cpp", '#include "Core/Used.h"\n')
        self.write("Engine/Core/Used.h", "int used();\n")
        self.write("Engine/Core/Forgotten.cpp", "int forgotten();\n")
        self.write("Engine/Core/Lonely.h", "int lonely();\n")
        keys = sorted(f.key for f in self.findings("orphan-sources"))
        self.assertEqual(keys, ["Engine/Core/Forgotten.cpp", "Engine/Core/Lonely.h"])

    def test_globbed_sources_are_not_orphans(self) -> None:
        self.write("cmake/Targets.cmake",
                   'file(GLOB_RECURSE S CONFIGURE_DEPENDS "${SAGA_ROOT}/Tests/Unit/*.cpp")\n'
                   "saga_collect_sources(TOOL_SOURCES Tools/Pipeline/src)\n")
        self.write("Tests/Unit/Deep/AnyTests.cpp", "int t();\n")
        self.write("Tools/Pipeline/src/Main.cpp", "int main();\n")
        self.assertEqual(self.findings("orphan-sources"), [])

    def test_copied_block_is_found_once(self) -> None:
        self.write("Engine/A.cpp", block("Sum"))
        self.write("Engine/B.cpp", "// copy\n" + block("Sum"))
        found = self.findings("duplicate-code")
        self.assertEqual(len(found), 1)
        self.assertEqual(found[0].key, "Engine/A.cpp | Engine/B.cpp")

    def test_comments_and_spacing_do_not_hide_a_copy(self) -> None:
        self.write("Engine/A.cpp", block("Sum"))
        noisy = block("Sum").replace("    total", "\ttotal   /* moved */")
        self.write("Engine/B.cpp", noisy)
        self.assertEqual(len(self.findings("duplicate-code")), 1)

    def test_different_code_is_not_a_copy(self) -> None:
        self.write("Engine/A.cpp", block("Sum"))
        self.write("Engine/B.cpp", block("Product"))
        self.assertEqual(self.findings("duplicate-code"), [])

    def test_raw_literal_longer_than_msvc_takes_is_found(self) -> None:
        body = "float4 main() : SV_Target { return 0; }\n" * 420
        self.write("Engine/Source/Runtime/Render/Shaders.inl",
                   f'static constexpr char kShort[] = R"(x)";\n'
                   f'static constexpr char kLong[] = R"(\n{body})";\n')
        found = self.findings("long-literals")
        self.assertEqual([f.key for f in found], ["Engine/Source/Runtime/Render/Shaders.inl:2"])

    def test_raw_literal_split_into_pieces_is_accepted(self) -> None:
        piece = "float4 main() : SV_Target { return 0; }\n" * 300
        self.write("Engine/Source/Runtime/Render/Shaders.inl",
                   f'static constexpr char kBody[] = R"({piece})"\nR"({piece})";\n')
        self.assertEqual(self.findings("long-literals"), [])

    def test_joined_raw_literals_past_the_total_limit_are_found(self) -> None:
        piece = "x" * 16000
        pieces = "\n".join(f'R"tag({piece})tag"' for _ in range(5))
        self.write("Engine/Source/Runtime/Render/Shaders.inl",
                   f'// header\nstatic constexpr char kBody[] =\n{pieces};\n'
                   f'static constexpr char kOther[] = R"({piece})";\n')
        found = self.findings("long-literals")
        self.assertEqual([f.key for f in found], ["Engine/Source/Runtime/Render/Shaders.inl:3"])

    def test_wide_raw_literal_counts_its_wider_characters(self) -> None:
        self.write("Engine/Source/Runtime/Core/Text.cpp",
                   f'const wchar_t* kText = LR"({"a" * 9000})";\n')
        self.assertEqual(len(self.findings("long-literals")), 1)

    def test_long_literals_fail_the_run_and_are_never_baselined(self) -> None:
        self.write("Engine/Source/Runtime/Render/Shaders.inl",
                   f'const char* kText = R"({"a" * 17000})";\n')
        self.assertEqual(self.run_check("--check", "long-literals", "--update-baseline"), 0)
        self.assertEqual(self.run_check("--check", "long-literals"), 1)

    def test_new_upkeep_findings_warn_and_fail_only_when_strict(self) -> None:
        self.write("Engine/A.cpp", block("Sum"))
        self.write("Engine/B.cpp", block("Sum"))
        self.assertEqual(self.run_check("--update-baseline"), 0)
        self.assertEqual(self.run_check("--strict"), 0)
        self.write("Engine/C.cpp", block("Sum"))
        with mock.patch("builtins.print") as printed:
            self.assertEqual(self.run_check("--github"), 0)
        self.assertTrue(any(call.args[0].startswith("::warning::[duplicate-code]")
                            for call in printed.call_args_list))
        with mock.patch("builtins.print") as printed:
            self.assertEqual(self.run_check("--github", "--strict"), 1)
        self.assertTrue(any(call.args[0].startswith("::error::[duplicate-code]")
                            for call in printed.call_args_list))

    def test_hand_written_utf8_path_conversion_is_found(self) -> None:
        self.write("Engine/Source/Editor/EditorCore/Private/Report.cpp",
                   "auto a = path.u8string();\n"
                   "auto b = std::filesystem::path(std::u8string(t.begin(), t.end()));\n"
                   "// path.u8string() in a comment is fine\n")
        self.assertEqual([f.key for f in self.findings("utf8-paths")],
                         ["Engine/Source/Editor/EditorCore/Private/Report.cpp:1",
                          "Engine/Source/Editor/EditorCore/Private/Report.cpp:2"])

    def test_utf8_helpers_and_tests_may_convert_by_hand(self) -> None:
        self.write("Engine/Source/Runtime/Core/Private/SagaEngine/Core/Platform/ProcessPaths.cpp",
                   "auto a = path.u8string();\n")
        self.write("Engine/Source/Runtime/Core/Tests/ProcessPathsTests.cpp",
                   "const std::u8string folder = u8\"x\";\n")
        self.assertEqual(self.findings("utf8-paths"), [])

    def test_utf8_path_conversions_fail_the_run(self) -> None:
        self.write("Engine/Source/Runtime/Audio/Private/Bank.cpp", "auto a = p.u8string();\n")
        self.assertEqual(self.run_check("--check", "utf8-paths"), 1)

    def test_conflict_markers_are_never_baselined(self) -> None:
        self.write("Engine/A.h", ">>>>>>> theirs\n")
        self.assertEqual(self.run_check("--update-baseline"), 0)
        self.assertEqual(self.run_check(), 1)


if __name__ == "__main__":
    unittest.main()
