# SPDX-License-Identifier: MPL-2.0

"""Fast repository hygiene checks that run on every push.

Six checks, each cheap enough to run in seconds:

conflict-markers
    A merge left ``<<<<<<<`` / ``>>>>>>>`` lines in a tracked file.
duplicate-types
    The same class or struct name is defined in two different modules, a
    common sign of a system that was rewritten next to the old one.
orphan-sources
    A ``.cpp`` file that no CMake file lists, or a header that nothing
    includes and no CMake file lists. Half-finished copies tend to end here.
duplicate-code
    Blocks of at least ``--min-lines`` meaningful lines that appear in more
    than one place, found the way copy-paste detectors such as PMD CPD do it:
    normalise the code, hash every window of lines and report windows whose
    hash occurs more than once.
long-literals
    A C++ raw string literal longer than MSVC accepts: 16380 bytes for one
    literal, 65535 bytes for literals written next to each other (C2026).
    Shader text kept in ``R"(...)"`` grows past this unnoticed on Linux and
    then breaks the Windows build.
utf8-paths
    Engine code that turns a path into UTF-8 text, or UTF-8 text into a
    path, by hand (``u8string()``, ``std::u8string(...)``) instead of through
    SagaEngine::Core::PathToUtf8, GenericPathToUtf8 and PathFromUtf8
    (Core/Platform/ProcessPaths.h). Hand-written copies drifted apart, and
    the places that skipped the conversion broke projects under a Windows
    user folder with a Turkish letter. Tests may use these directly.

Findings that already exist are recorded in a baseline file and only new ones
are reported, so the baseline can only shrink. ``--update-baseline`` rewrites
it. Conflict markers, long literals and hand-written UTF-8 path conversions
break the build or a user's machine, so they fail the run and are never
baselined. The
other findings are upkeep: the run warns about them and still passes, unless
``--strict`` is given.
"""

from __future__ import annotations

import argparse
from collections import defaultdict
from dataclasses import dataclass
import hashlib
from fnmatch import fnmatchcase
import json
from pathlib import Path
import re
import subprocess
import sys


REPO_ROOT = Path(__file__).resolve().parents[3]
DEFAULT_BASELINE = Path(__file__).with_name("repository_hygiene_baseline.json")

# Third-party or generated trees are not ours to police.
EXCLUDED_PREFIXES = (
    "Vendor/",
    "ThirdParty/",
    "Build/",
    "build/",
    "SagaWiki/",
    ".saga-private/",
)
CODE_SUFFIXES = {".cpp", ".cc", ".h", ".hpp", ".inl", ".cs"}
CPP_SOURCE_SUFFIXES = {".cpp", ".cc"}
HEADER_SUFFIXES = {".h", ".hpp", ".inl"}
# Text files worth scanning for conflict markers.
TEXT_SUFFIXES = CODE_SUFFIXES | {
    ".cmake", ".txt", ".json", ".lock", ".py", ".ps1", ".sh", ".yml",
    ".yaml", ".md", ".xml", ".csproj", ".props", ".targets", ".toml",
    ".ini", ".cfg", ".sagaproj", ".scene", ".qss", ".qml", ".hlsl",
    ".glsl", ".fx", ".psh", ".vsh", ".html", ".css", ".js", ".nix",
}

CONFLICT_RE = re.compile(r"^(<{7}|>{7})( |$)")
TYPE_RE = re.compile(
    r"^\s*(?:template\s*<[^;{]*>\s*)?(?:class|struct)\s+"
    r"(?:\[\[[^\]]*\]\]\s*)?(?:alignas\([^)]*\)\s*)?"
    r"(?:[A-Z_][A-Z0-9_]*\s+)?"  # export macro such as SAGA_API
    r"([A-Za-z_]\w*)\s*(?:final\s*)?(?::[^;{]*)?\{",
    re.MULTILINE,
)
CS_TYPE_RE = re.compile(
    r"^\s*(?:(?:public|internal|private|protected|sealed|static|abstract|"
    r"partial|readonly|unsafe|record)\s+)*(?:class|struct|record|interface|enum)\s+"
    r"([A-Za-z_]\w*)",
    re.MULTILINE,
)
ROOT_VAR_RE = re.compile(r"\$\{(?:SAGA_ROOT|CMAKE_SOURCE_DIR|PROJECT_SOURCE_DIR)\}/")
GLOB_ARG_RE = re.compile(r'"\$\{(?:SAGA_ROOT|CMAKE_SOURCE_DIR|PROJECT_SOURCE_DIR)\}/([^"$]*\*[^"$]*)"')
COLLECT_CALL_RE = re.compile(r"saga_collect_sources\(\s*\w+\s+([^\s)]+)\s*\)")
INCLUDE_RE = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.MULTILINE)
BLOCK_COMMENT_RE = re.compile(r"/\*.*?\*/", re.DOTALL)
LINE_COMMENT_RE = re.compile(r"//.*$")
STRING_RE = re.compile(r'"(?:\\.|[^"\\])*"')
TRIVIAL_LINE_RE = re.compile(
    r"^(?:[{}();,\[\]]*|#\s*(?:include|pragma|if|ifdef|ifndef|endif|else|elif|define)\b.*"
    r"|using\s+[\w:.]+\s*;|namespace\s+[\w:.]*\s*\{?|(?:public|private|protected)\s*:"
    r"|return\s*;|break\s*;|continue\s*;|default\s*:|else|\}\s*else\s*\{?)$"
)
# Generic names that legitimately exist once per module.
TYPE_NAME_ALLOWLIST = {
    "Impl", "State", "Options", "Config", "Settings", "Result", "Entry",
    "Context", "Data", "Info", "Desc", "Params", "Handle", "Node", "Item",
    "Hasher", "Hash", "Visitor", "Builder", "Fixture", "Program", "Payload",
    "Header", "Request", "Response", "Error", "Event", "Callbacks",
}


@dataclass(frozen=True)
class Finding:
    check: str
    key: str
    message: str


def tracked_files(root: Path) -> list[str]:
    output = subprocess.run(
        ["git", "-C", str(root), "ls-files", "-z"],
        check=True, capture_output=True,
    ).stdout.decode("utf-8", errors="replace")
    return [
        path for path in output.split("\0")
        if path and not path.startswith(EXCLUDED_PREFIXES)
    ]


def read_text(path: Path) -> str | None:
    try:
        data = path.read_bytes()
    except OSError:
        return None
    if b"\0" in data[:4096]:
        return None
    return data.decode("utf-8", errors="replace")


def module_of(path: str) -> str:
    """Name the module a file belongs to, e.g. Engine/Source/Runtime/Physics."""
    parts = path.split("/")
    if parts[:2] == ["Engine", "Source"] and len(parts) > 3:
        return "/".join(parts[:4])
    if parts[0] in {"Tools", "Samples", "Tests"} and len(parts) > 2:
        return "/".join(parts[:2])
    return parts[0]


# ── conflict markers ────────────────────────────────────────────────────────


def check_conflict_markers(root: Path, files: list[str]) -> list[Finding]:
    findings = []
    for rel in files:
        if Path(rel).suffix.lower() not in TEXT_SUFFIXES and Path(rel).name != "CMakeLists.txt":
            continue
        text = read_text(root / rel)
        if text is None:
            continue
        for number, line in enumerate(text.splitlines(), 1):
            if CONFLICT_RE.match(line):
                findings.append(Finding(
                    "conflict-markers", f"{rel}:{number}",
                    f"{rel}:{number}: leftover merge conflict marker"))
    return findings


# ── duplicate type names ────────────────────────────────────────────────────


def check_duplicate_types(root: Path, files: list[str]) -> list[Finding]:
    definitions: dict[tuple[str, str], set[str]] = defaultdict(set)
    for rel in files:
        suffix = Path(rel).suffix.lower()
        if suffix not in CODE_SUFFIXES or "/Tests/" in f"/{rel}" or rel.startswith("Tests/"):
            continue
        # A type defined in a .cpp file is local to that file; only headers
        # put a name where two modules can collide.
        if suffix in CPP_SOURCE_SUFFIXES:
            continue
        text = read_text(root / rel)
        if text is None:
            continue
        text = BLOCK_COMMENT_RE.sub("", text)
        pattern = CS_TYPE_RE if suffix == ".cs" else TYPE_RE
        language = "cs" if suffix == ".cs" else "cpp"
        for match in pattern.finditer(text):
            name = match.group(1)
            if name in TYPE_NAME_ALLOWLIST or len(name) < 4:
                continue
            definitions[(language, name)].add(module_of(rel))
    findings = []
    for (language, name), modules in sorted(definitions.items()):
        if len(modules) > 1:
            listed = ", ".join(sorted(modules))
            findings.append(Finding(
                "duplicate-types", f"{language}:{name}",
                f"{name} is defined in {len(modules)} modules: {listed}"))
    return findings


# ── orphan sources ──────────────────────────────────────────────────────────


def check_orphan_sources(root: Path, files: list[str]) -> list[Finding]:
    cmake_text = []
    for rel in files:
        if Path(rel).name == "CMakeLists.txt" or rel.endswith(".cmake"):
            text = read_text(root / rel)
            if text:
                cmake_text.append(text.replace("\\", "/"))
    cmake_blob = ROOT_VAR_RE.sub("", "\n".join(cmake_text))

    # Sources picked up by file(GLOB...) or saga_collect_sources(dir).
    globs = [pattern for text in cmake_text for pattern in GLOB_ARG_RE.findall(text)]
    globs += [f"{d.strip('/')}/*.cpp" for text in cmake_text for d in COLLECT_CALL_RE.findall(text)]

    def globbed(rel: str) -> bool:
        # CMake's GLOB_RECURSE "*" also crosses directories, like fnmatch's.
        return any(fnmatchcase(rel, pattern) for pattern in globs)

    included: set[str] = set()
    for rel in files:
        if Path(rel).suffix.lower() in CODE_SUFFIXES - {".cs"}:
            text = read_text(root / rel)
            if text:
                included.update(m.replace("\\", "/") for m in INCLUDE_RE.findall(text))
    included_names = {Path(item).name for item in included}

    findings = []
    for rel in files:
        suffix = Path(rel).suffix.lower()
        if not rel.startswith(("Engine/", "Tests/", "Samples/", "Tools/")):
            continue
        if suffix in CPP_SOURCE_SUFFIXES:
            parts = rel.split("/")
            # Listed relative to any ancestor directory, or by file name.
            candidates = {"/".join(parts[i:]) for i in range(len(parts))}
            if not globbed(rel) and not any(candidate in cmake_blob for candidate in candidates):
                findings.append(Finding(
                    "orphan-sources", rel, f"{rel}: no CMake file builds it"))
        elif suffix in HEADER_SUFFIXES:
            name = Path(rel).name
            if name in included_names or name in cmake_blob:
                continue
            findings.append(Finding(
                "orphan-sources", rel, f"{rel}: nothing includes it"))
    return findings


# ── duplicate code ──────────────────────────────────────────────────────────


def normalised_lines(text: str) -> list[tuple[int, str]]:
    """Meaningful lines with comments, literals and spacing folded away."""
    text = BLOCK_COMMENT_RE.sub(lambda m: "\n" * m.group(0).count("\n"), text)
    lines = []
    for number, raw in enumerate(text.splitlines(), 1):
        line = LINE_COMMENT_RE.sub("", raw)
        line = STRING_RE.sub('""', line)
        line = re.sub(r"\s+", " ", line).strip()
        if not line or TRIVIAL_LINE_RE.match(line):
            continue
        lines.append((number, line))
    return lines


def check_duplicate_code(root: Path, files: list[str], min_lines: int) -> list[Finding]:
    windows: dict[str, list[tuple[str, int, int]]] = defaultdict(list)
    for rel in files:
        if Path(rel).suffix.lower() not in CODE_SUFFIXES:
            continue
        text = read_text(root / rel)
        if text is None:
            continue
        lines = normalised_lines(text)
        for start in range(0, len(lines) - min_lines + 1):
            chunk = lines[start:start + min_lines]
            digest = hashlib.sha1("\n".join(line for _, line in chunk).encode()).hexdigest()[:16]
            windows[digest].append((rel, chunk[0][0], chunk[-1][0]))

    # One finding per clone group: overlapping windows of the same pair of
    # places collapse into the first one, so a 40-line copy is one finding.
    findings = []
    reported: dict[tuple[str, ...], int] = {}
    for _digest, places in windows.items():
        # Overlapping windows in one file are a repeated pattern such as a
        # table, not a copy: keep places at least a window apart.
        distinct: list[tuple[str, int]] = []
        for rel, first, _ in sorted(places):
            if distinct and distinct[-1][0] == rel and first - distinct[-1][1] < min_lines:
                continue
            distinct.append((rel, first))
        if len(distinct) < 2:
            continue
        files_key = tuple(sorted({rel for rel, _ in distinct}))
        first_line = min(first for _, first in distinct)
        previous = reported.get(files_key)
        if previous is not None and abs(previous - first_line) < min_lines * 4:
            continue
        reported[files_key] = first_line
        where = ", ".join(f"{rel}:{line}" for rel, line in distinct[:4])
        more = f" and {len(distinct) - 4} more" if len(distinct) > 4 else ""
        # Keyed by the files involved, not the code itself, so editing a known
        # copy does not count as a new one; a copy between new files does.
        findings.append(Finding(
            "duplicate-code", " | ".join(files_key),
            f"{min_lines}+ identical lines at {where}{more}"))
    return findings


# ── long string literals ────────────────────────────────────────────────────

# MSVC's limits, in bytes after any prefix widens the characters.
MAX_LITERAL_BYTES = 16380
MAX_JOINED_LITERAL_BYTES = 65535
RAW_START_RE = re.compile(r'(?<![\w"\'])(u8|u|U|L)?R"([^\s()\\"]{0,16})\(')
LITERAL_WIDTH = {None: 1, "u8": 1, "u": 2, "L": 2, "U": 4}


def raw_literals(text: str) -> list[tuple[int, int, int]]:
    """(start, end, bytes) of every raw string literal in `text`."""
    found = []
    position = 0
    while match := RAW_START_RE.search(text, position):
        closing = ")" + match.group(2) + '"'
        end = text.find(closing, match.end())
        if end < 0:
            break
        body = text[match.end():end]
        width = LITERAL_WIDTH[match.group(1)]
        size = len(body.encode("utf-8")) if width == 1 else len(body) * width
        found.append((match.start(), end + len(closing), size))
        position = end + len(closing)
    return found


def check_long_literals(root: Path, files: list[str]) -> list[Finding]:
    findings = []
    for rel in files:
        if Path(rel).suffix.lower() not in CODE_SUFFIXES - {".cs"}:
            continue
        text = read_text(root / rel)
        if text is None or 'R"' not in text:
            continue
        literals = raw_literals(text)
        line = lambda offset: text.count("\n", 0, offset) + 1
        joined_start, joined = None, 0
        for index, (start, end, size) in enumerate(literals):
            if size > MAX_LITERAL_BYTES:
                findings.append(Finding(
                    "long-literals", f"{rel}:{line(start)}",
                    f"{rel}:{line(start)}: raw string literal of {size} bytes; MSVC takes "
                    f"{MAX_LITERAL_BYTES} at most, so split it into )\" R\"( pieces"))
            follows = index > 0 and not text[literals[index - 1][1]:start].strip()
            if not follows:
                joined_start, joined = start, 0
            joined += size
            ends = index + 1 == len(literals) or text[end:literals[index + 1][0]].strip()
            if ends and joined > MAX_JOINED_LITERAL_BYTES:
                findings.append(Finding(
                    "long-literals", f"{rel}:{line(joined_start)}",
                    f"{rel}:{line(joined_start)}: joined string literals of {joined} bytes; "
                    f"MSVC takes {MAX_JOINED_LITERAL_BYTES} at most"))
    return findings


# ── UTF-8 path conversions ──────────────────────────────────────────────────


UTF8_PATH_RE = re.compile(r"\bu8string\(\)|\bstd::u8string\b")
# The one place that may write the conversion out.
UTF8_PATH_HOME = ("Engine/Source/Runtime/Core/Private/SagaEngine/Core/Platform/ProcessPaths.cpp",)


def check_utf8_paths(root: Path, files: list[str]) -> list[Finding]:
    findings = []
    for rel in files:
        if (Path(rel).suffix.lower() not in CODE_SUFFIXES - {".cs"} or
                not rel.startswith("Engine/") or "/Tests/" in rel or rel in UTF8_PATH_HOME):
            continue
        text = read_text(root / rel)
        if text is None or "u8string" not in text:
            continue
        for number, line in enumerate(text.splitlines(), 1):
            if UTF8_PATH_RE.search(line.split("//", 1)[0]):
                findings.append(Finding(
                    "utf8-paths", f"{rel}:{number}",
                    f"{rel}:{number}: write this with SagaEngine::Core::PathToUtf8, "
                    "GenericPathToUtf8 or PathFromUtf8 (Core/Platform/ProcessPaths.h)"))
    return findings


# ── driver ──────────────────────────────────────────────────────────────────


CHECKS = ("conflict-markers", "duplicate-types", "orphan-sources", "duplicate-code",
          "long-literals", "utf8-paths")
# Findings that break a build: they fail the run and are never baselined.
BREAKING_CHECKS = ("conflict-markers", "long-literals", "utf8-paths")


def run_checks(root: Path, selected: list[str], min_lines: int) -> list[Finding]:
    files = tracked_files(root)
    findings: list[Finding] = []
    if "conflict-markers" in selected:
        findings += check_conflict_markers(root, files)
    if "duplicate-types" in selected:
        findings += check_duplicate_types(root, files)
    if "orphan-sources" in selected:
        findings += check_orphan_sources(root, files)
    if "duplicate-code" in selected:
        findings += check_duplicate_code(root, files, min_lines)
    if "long-literals" in selected:
        findings += check_long_literals(root, files)
    if "utf8-paths" in selected:
        findings += check_utf8_paths(root, files)
    return findings


def load_baseline(path: Path) -> dict[str, set[str]]:
    if not path.is_file() or not path.read_text(encoding="utf-8").strip():
        return {}
    data = json.loads(path.read_text(encoding="utf-8"))
    return {check: set(keys) for check, keys in data.items()}


def write_baseline(path: Path, findings: list[Finding], checks: list[str]) -> None:
    data: dict[str, list[str]] = {check: [] for check in checks if check not in BREAKING_CHECKS}
    for finding in findings:
        if finding.check in data:
            data[finding.check].append(finding.key)
    payload = {check: sorted(set(keys)) for check, keys in data.items()}
    path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=Path, default=REPO_ROOT)
    parser.add_argument("--baseline", type=Path, default=DEFAULT_BASELINE)
    parser.add_argument("--check", action="append", choices=CHECKS,
                        help="run only this check (repeatable)")
    parser.add_argument("--min-lines", type=int, default=12)
    parser.add_argument("--update-baseline", action="store_true")
    parser.add_argument("--github", action="store_true",
                        help="print findings as GitHub annotations")
    parser.add_argument("--strict", action="store_true",
                        help="fail on every new finding, not only on conflict markers")
    args = parser.parse_args(argv)
    selected = args.check or list(CHECKS)

    findings = run_checks(args.root, selected, args.min_lines)
    if args.update_baseline:
        write_baseline(args.baseline, findings, selected)
        print(f"Baseline written: {len(findings)} existing findings.")
        return 0

    # Findings that break a build are never acceptable, so never baselined.
    baseline = load_baseline(args.baseline)
    new = [f for f in findings
           if f.check in BREAKING_CHECKS or f.key not in baseline.get(f.check, set())]
    known = len(findings) - len(new)
    failing = 0
    for finding in new:
        fails = args.strict or finding.check in BREAKING_CHECKS
        failing += fails
        level = "error" if fails else "warning"
        prefix = f"::{level}::" if args.github else f"{level}: "
        print(f"{prefix}[{finding.check}] {finding.message}")
    print(f"Repository hygiene: {failing} error(s), {len(new) - failing} warning(s), "
          f"{known} known in baseline.")
    return 1 if failing else 0


if __name__ == "__main__":
    sys.exit(main())
