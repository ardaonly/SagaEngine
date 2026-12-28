# SPDX-License-Identifier: MPL-2.0

from __future__ import annotations

import importlib.util
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch


MODULE_PATH = Path(__file__).resolve().parents[1] / "run_suite.py"
SPEC = importlib.util.spec_from_file_location("run_suite", MODULE_PATH)
runner = importlib.util.module_from_spec(SPEC)
assert SPEC.loader
SPEC.loader.exec_module(runner)


class RunSuiteTests(unittest.TestCase):
    def test_native_preset_and_directory_are_selected_together(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "VERSION").write_text("1.2.3\n", encoding="utf-8")
            for system, machine, preset, directory in (
                ("Windows", "AMD64", "windows-msvc-14.38", "Build/windows-msvc-14.38"),
                ("Linux", "x86_64", "linux-gcc", "build/RelWithDebInfo-1.2.3"),
            ):
                with self.subTest(system=system), patch.object(runner.platform, "system", return_value=system), \
                     patch.object(runner.platform, "machine", return_value=machine):
                    args = runner.parse_args(["quick"], root)
                    self.assertEqual((args.preset, args.build_dir), (preset, root / directory))

    def test_unsupported_hosts_and_mismatched_presets_stop_before_configure(self) -> None:
        for system, machine, flags in (
            ("Darwin", "arm64", []), ("Darwin", "x86_64", []), ("FreeBSD", "amd64", []),
            ("Linux", "aarch64", []), ("Windows", "ARM64", ["--preset", runner.WINDOWS_PRESET]),
            ("Windows", "AMD64", ["--preset", runner.LINUX_PRESET]),
        ):
            with self.subTest(system=system, machine=machine), \
                 patch.object(runner.platform, "system", return_value=system), \
                 patch.object(runner.platform, "machine", return_value=machine), \
                 patch.object(runner.subprocess, "run") as run, patch("sys.stderr", new_callable=io.StringIO) as err:
                with self.assertRaises(SystemExit) as failure:
                    runner.main(["quick", *flags])
                self.assertEqual(failure.exception.code, 2)
                self.assertIn(f"{system}/{machine}", err.getvalue())
                run.assert_not_called()

    def test_explicit_paths_do_not_need_default_host_or_version(self) -> None:
        with tempfile.TemporaryDirectory() as tmp, patch.object(runner.platform, "system", return_value="Darwin"):
            root = Path(tmp)
            args = runner.parse_args(["quick", "--preset", "local", "--build-dir", tmp], root)
            self.assertEqual((args.preset, args.build_dir), ("local", root))
            catalog = root / runner.CATALOG_RELATIVE_PATH
            catalog.parent.mkdir()
            catalog.write_text("{}", encoding="utf-8")
            self.assertIsNone(runner.parse_args(["--list", "--build-dir", tmp], root).preset)
            with patch("sys.stderr", new_callable=io.StringIO), self.assertRaises(SystemExit):
                runner.parse_args(["quick", "--preset", "local"], root)

    def test_catalog_is_cmake_owned_and_contains_no_python_inventory(self) -> None:
        source = MODULE_PATH.read_text(encoding="utf-8")
        self.assertNotIn("SagaLauncherUiTests", source)
        self.assertNotIn("CoreModuleTests", source)
        self.assertEqual(runner.CATALOG_RELATIVE_PATH.name, "SagaTestSuites.json")

    def test_suite_map_preserves_catalog_names(self) -> None:
        catalog = {"suites": [{"name": "quick"}, {"name": "headless"}]}
        self.assertEqual(list(runner.suite_map(catalog)), ["quick", "headless"])

    def test_junit_counts_are_reported_only_from_a_real_document(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.assertIsNone(runner.junit_counts(root / "missing.xml"))
            report = root / "report.xml"
            report.write_text(
                '<testsuites><testsuite tests="5" failures="1" errors="1" skipped="1"/></testsuites>',
                encoding="utf-8")
            self.assertEqual(
                runner.junit_counts(report),
                {"passed": 2, "failed": 2, "skipped": 1})

    def test_manifest_is_preserved_with_failure_state(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "manifest.json"
            manifest = {"status": "FAIL", "exitCode": 7}
            runner.write_manifest(path, manifest, runner.time.monotonic())
            loaded = json.loads(path.read_text(encoding="utf-8"))
            self.assertEqual(loaded["exitCode"], 7)
            self.assertIn("endedAt", loaded)

    def test_product_evidence_is_owned_beside_the_manifest(self) -> None:
        manifest = Path("reports/product-xcb.json")
        self.assertEqual(
            runner.evidence_directory(manifest),
            Path("reports/product-xcb.artifacts"))


if __name__ == "__main__":
    unittest.main()
