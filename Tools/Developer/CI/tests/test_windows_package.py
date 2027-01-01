# SPDX-License-Identifier: MPL-2.0
"""Tests for windows_libraries.py and the parts of windows_package_test.py
that need no Windows."""

from __future__ import annotations

import argparse
import contextlib
import io
import struct
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import windows_libraries as libraries  # noqa: E402
import windows_package_test as package  # noqa: E402


def program(*needs: str) -> bytes:
    """A 64-bit PE file with nothing in it but an import table."""
    address, raw = 0x1000, 0x200
    entries, names = b"", b""
    names_at = address + 20 * (len(needs) + 1)
    for name in needs:
        entries += struct.pack("<IIIII", 0, 0, 0, names_at + len(names), 0)
        names += name.encode() + b"\0"
    body = entries + bytes(20) + names
    dos = b"MZ" + bytes(58) + struct.pack("<I", 64)
    optional = struct.pack("<H", 0x20B) + bytes(106) + struct.pack("<I", 16)
    optional += bytes(8) + struct.pack("<II", address, len(body)) + bytes(14 * 8)
    coff = b"PE\0\0" + struct.pack("<HHIIIHH", 0x8664, 1, 0, 0, 0, len(optional), 0)
    section = b".idata\0\0" + struct.pack("<IIII", len(body), address, len(body), raw) + bytes(16)
    head = dos + coff + optional + section
    return head + bytes(raw - len(head)) + body


class LibraryTests(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.system = Path(folder.name) / "System32"
        self.bin = Path(folder.name) / "bin"
        self.system.mkdir()
        self.bin.mkdir()
        for name in ("kernel32.dll", "msvcp140.dll", "msvcp_win.dll"):
            (self.system / name).write_bytes(program())

    def missing(self) -> dict[str, list[str]]:
        return libraries.missing_libraries(self.bin, self.system)

    def test_reads_the_import_table(self) -> None:
        (self.bin / "a.exe").write_bytes(program("KERNEL32.dll", "Qt6Core.dll"))
        self.assertEqual(libraries.imports(self.bin / "a.exe"), ["KERNEL32.dll", "Qt6Core.dll"])

    def test_windows_libraries_are_not_missing(self) -> None:
        (self.bin / "a.exe").write_bytes(
            program("KERNEL32.dll", "msvcp_win.dll", "api-ms-win-crt-heap-l1-1-0.dll"))
        self.assertEqual(self.missing(), {})

    def test_a_library_nobody_has_is_missing(self) -> None:
        (self.bin / "a.exe").write_bytes(program("Qt6Core.dll"))
        self.assertEqual(self.missing(), {"Qt6Core.dll": ["a.exe"]})

    def test_the_build_machines_cpp_runtime_does_not_count(self) -> None:
        (self.bin / "a.exe").write_bytes(program("MSVCP140.dll"))
        self.assertEqual(self.missing(), {"MSVCP140.dll": ["a.exe"]})
        (self.bin / "msvcp140.dll").write_bytes(program())
        self.assertEqual(self.missing(), {})

    def test_game_launcher_does_not_depend_on_runtime_folder_dlls(self) -> None:
        game = self.bin / "Data" / "bin"
        game.mkdir(parents=True)
        (game / "msvcp140.dll").write_bytes(program())
        (game / "runtime.exe").write_bytes(program("Other.dll"))
        (self.bin / "Game.exe").write_bytes(program("msvcp140.dll"))
        self.assertEqual(libraries.missing_libraries(self.bin, self.system, recursive=False),
                         {"msvcp140.dll": ["Game.exe"]})

    def test_a_plugin_finds_libraries_beside_the_program(self) -> None:
        (self.bin / "platforms").mkdir()
        (self.bin / "platforms/qwindows.dll").write_bytes(program("Qt6Gui.dll"))
        (self.bin / "Qt6Gui.dll").write_bytes(program())
        self.assertEqual(self.missing(), {})

    def test_other_files_are_skipped(self) -> None:
        (self.bin / "notes.dll").write_text("not a library")
        self.assertEqual(self.missing(), {})


class PackageTests(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def test_bare_environment_hides_the_developer_tools(self) -> None:
        bare = package.bare_environment({
            "SystemRoot": r"C:\Windows", "PATH": r"C:\Program Files\dotnet", "DOTNET_ROOT": "x",
            "ProgramFiles": r"C:\Program Files", "VSINSTALLDIR": "x", "LOCALAPPDATA": "y"})
        self.assertEqual(bare["PATH"], r"C:\Windows\System32;C:\Windows")
        self.assertEqual(bare["LOCALAPPDATA"], "y")
        self.assertNotEqual(bare["ProgramFiles"], r"C:\Program Files")
        self.assertNotIn("DOTNET_ROOT", bare)
        self.assertNotIn("VSINSTALLDIR", bare)

    def make_package(self, *names: str) -> Path:
        with zipfile.ZipFile(self.root / "Saga.zip", "w") as archive:
            for name in names:
                archive.writestr(name, "")
        (self.root / "work").mkdir()
        return self.root / "work"

    def test_unpack_returns_the_folder_in_the_zip(self) -> None:
        work = self.make_package("Saga-1/bin/Saga.exe")
        self.assertEqual(package.unpack(self.root, work).name, "Saga-1")

    def test_package_exercises_both_export_profiles_with_separate_reports(self) -> None:
        work = self.make_package("Saga-1/bin/Saga.exe")
        exporter = self.root / "SagaStandaloneBuild.exe"
        exporter.touch()
        with patch.object(package.standalone_smoke, "main", return_value=0) as run:
            package.check_game_export(argparse.Namespace(package=self.root, exporter=exporter), work)
        calls = [call.args[0] for call in run.call_args_list]
        self.assertEqual([args[args.index("--export-mode") + 1] for args in calls],
                         ["Release", "Development"])
        self.assertEqual(len({args[args.index("--report") + 1] for args in calls}), 2)

    def test_unpack_rejects_a_zip_without_saga(self) -> None:
        work = self.make_package("Saga-1/readme.txt")
        with self.assertRaises(package.Failure):
            package.unpack(self.root, work)

    def test_annotation_stays_on_one_line(self) -> None:
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            package.annotate("Windows package: start", "first\n50% second")
        self.assertEqual(output.getvalue(),
                         "::error title=Windows package: start::first%0A50%25 second\n")


if __name__ == "__main__":
    unittest.main()
