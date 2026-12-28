# SPDX-License-Identifier: MPL-2.0
"""Find DLLs a Windows program needs that a clean Windows does not have.

    python windows_libraries.py <folder with the programs>

Reads the import table of every .exe and .dll in the folder and looks each
library up where Windows would: beside the file, beside the programs, then in
System32. Build machines have the Visual C++ runtime and similar add-ons in
System32, so starting a program there proves nothing about them: those must
come with the program. Exit code 0 means nothing is missing.
"""

from __future__ import annotations

import argparse
import os
import re
import struct
import sys
from pathlib import Path

# In System32 on many machines, but put there by an installer or a driver.
NOT_PART_OF_WINDOWS = re.compile(
    r"^(msvcp\d{3}|vcruntime\d{3}|concrt\d{3}|vccorlib\d{3}|vcomp\d{3}|vcamp\d{3}|msvcr\d{3}|"
    r"mfc\d{2,3}|atl\d{3}|ucrtbased|vulkan-1|openal32|d3dx\d|x3daudio1|xaudio2_[0-7]\.|"
    r"xinput1_[123]\.|nethost|hostfxr)", re.IGNORECASE)
# Names Windows resolves itself; there is no file to look for.
API_SETS = ("api-ms-win-", "ext-ms-win-")


def imports(path: Path) -> list[str]:
    """The DLL names in a PE file's import table; empty for other files."""
    data = path.read_bytes()
    if data[:2] != b"MZ" or len(data) < 64:
        return []
    header = struct.unpack_from("<I", data, 60)[0]
    if data[header:header + 4] != b"PE\0\0":
        return []
    section_count, optional_size = struct.unpack_from("<H12xH", data, header + 6)
    optional = header + 24
    wide = struct.unpack_from("<H", data, optional)[0] == 0x20B
    directories = optional + (112 if wide else 96)
    if struct.unpack_from("<I", data, directories - 4)[0] < 2:
        return []
    table = struct.unpack_from("<I", data, directories + 8)[0]
    if table == 0:
        return []
    sections = [struct.unpack_from("<IIII", data, optional + optional_size + 40 * index + 8)
                for index in range(section_count)]

    def offset(address: int) -> int:
        for virtual_size, start, raw_size, raw in sections:
            if start <= address < start + max(virtual_size, raw_size):
                return raw + address - start
        raise ValueError(f"{path}: damaged import table")

    names = []
    entry = offset(table)
    while name_address := struct.unpack_from("<I", data, entry + 12)[0]:
        begin = offset(name_address)
        names.append(data[begin:data.index(b"\0", begin)].decode("ascii"))
        entry += 20
    return names


def missing_libraries(folder: Path, system: Path, *, recursive: bool = True) -> dict[str, list[str]]:
    """Missing DLL name -> the files in the folder that need it."""
    in_system = {entry.name.lower() for entry in system.iterdir()}
    beside_programs = {entry.name.lower() for entry in folder.iterdir()}
    missing: dict[str, list[str]] = {}
    for path in sorted(folder.rglob("*") if recursive else folder.iterdir()):
        if path.suffix.lower() not in (".exe", ".dll") or not path.is_file():
            continue
        beside = {entry.name.lower() for entry in path.parent.iterdir()} | beside_programs
        for name in imports(path):
            lower = name.lower()
            if lower in beside or lower.startswith(API_SETS):
                continue
            if lower in in_system and not NOT_PART_OF_WINDOWS.match(lower):
                continue
            missing.setdefault(name, []).append(path.relative_to(folder).as_posix())
    return missing


def system_folder() -> Path:
    return Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", type=Path)
    args = parser.parse_args(argv)
    missing = missing_libraries(args.folder, system_folder())
    for name, users in sorted(missing.items()):
        print(f"{name} is missing; needed by {', '.join(users)}")
    if not missing:
        print("Every library is in the folder or part of Windows.")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
