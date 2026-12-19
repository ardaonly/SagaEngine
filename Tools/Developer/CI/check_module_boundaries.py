#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Checks that engine modules keep to their boundaries.

The rules live in Config/architecture/modules.toml. This script reads every
module's #include lines to build the module dependency graph, then checks:

  layers        a module uses only modules in its own or a lower layer
  contracts     named "must not depend on" rules, direct or through others
  cycles        no two modules depend on each other, at any distance
  private       no module includes another module's Private headers
  capabilities  what a module's code may do (wall clock, network, Qt, ...)
  namespaces    code in SagaEngine::Render lives in the Render module
  unlisted      every module has a place in the layer table

Ideas borrowed from Chromium's checkdeps (DEPS include rules, "allowed for
now" entries that only flag new uses), Clang's layering check (private
headers), import-linter (layers, independence and forbidden contracts,
including indirect paths) and Chromium's banned-function presubmit
(capabilities).

Violations that already existed are listed in modules-baseline.json and only new
ones are reported, so the baseline can only shrink; --update-baseline rewrites
it. A new violation does not stop a game from working, so it is a warning and
the run still passes; --strict makes it fail.

    check_module_boundaries.py [--github] [--summary] [--strict] [--update-baseline]
"""

from __future__ import annotations

import argparse
import fnmatch
import json
import os
import re
import subprocess
import sys
import tomllib
from collections import defaultdict, deque
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
RULES = Path("Config/architecture/modules.toml")
BASELINE = Path("Config/architecture/modules-baseline.json")
SOURCE_ROOT = Path("Engine/Source")
MODULE_KINDS = ("Runtime", "Editor", "Programs")
CODE_SUFFIXES = {".cpp", ".cc", ".h", ".hpp", ".inl"}
HEADER_SUFFIXES = {".h", ".hpp", ".inl"}
# Folders a module's own sources include from (see the include dirs CMake
# passes): Public/, Private/, and for programs Private/include, Private/src.
PRIVATE_DIRS = ("Private", "Private/include", "Private/src")

INCLUDE_RE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')
BLOCK_COMMENT_RE = re.compile(r"/\*.*?\*/", re.S)
LINE_COMMENT_RE = re.compile(r"//.*")
STRING_RE = re.compile(r'"(?:\\.|[^"\\\n])*"')
FORWARD_DECL_RE = re.compile(
    r"^(?:template\s*<[^;{}]*>\s*)?(?:class|struct|union|enum(?:\s+class|\s+struct)?)\s+\w+"
    r"(?:\s*:\s*[\w:]+)?\s*;$")
NAMESPACE_RE = re.compile(
    r"(?<!using )\bnamespace\s+(\w+)\s*(?:::\s*(\w+)|\{\s*namespace\s+(\w+))")


@dataclass(frozen=True)
class Violation:
    rule: str
    key: str
    message: str
    where: str = ""  # path:line, when there is one place to point at


@dataclass
class Module:
    name: str  # Runtime/Core
    path: Path  # Engine/Source/Runtime/Core


@dataclass
class Graph:
    modules: dict[str, Module]
    edges: dict[str, dict[str, str]] = field(default_factory=dict)  # a -> b -> first path:line
    private_includes: list[tuple[str, str, str, str]] = field(default_factory=list)
    sources: dict[str, list[str]] = field(default_factory=dict)  # module -> files


# ── reading the tree ────────────────────────────────────────────────────────


def tracked_files(root: Path) -> list[str]:
    try:
        out = subprocess.run(["git", "ls-files", "-z", "--", str(SOURCE_ROOT)], cwd=root,
                             capture_output=True, check=True).stdout
        return sorted(p for p in out.decode("utf-8", "replace").split("\0") if p)
    except (OSError, subprocess.CalledProcessError):
        base = root / SOURCE_ROOT
        return sorted(p.relative_to(root).as_posix() for p in base.rglob("*") if p.is_file())


def discover_modules(files: list[str]) -> dict[str, Module]:
    modules = {}
    for rel in files:
        parts = rel.split("/")
        if len(parts) > 4 and parts[2] in MODULE_KINDS:
            name = f"{parts[2]}/{parts[3]}"
            modules.setdefault(name, Module(name, Path(*parts[:4])))
    return modules


def module_of(rel: str) -> str | None:
    parts = rel.split("/")
    if len(parts) > 4 and parts[:2] == ["Engine", "Source"] and parts[2] in MODULE_KINDS:
        return f"{parts[2]}/{parts[3]}"
    return None


def is_test_file(rel: str) -> bool:
    return any(part in rel for part in ("/Tests/", "/Testing/", "/Benchmarks/"))


def header_index(files: list[str], modules: dict[str, Module]):
    """Maps an include spelling to (module, is_private) for every header."""
    public: dict[str, str] = {}
    private: dict[str, list[str]] = defaultdict(list)
    for rel in files:
        if Path(rel).suffix not in HEADER_SUFFIXES:
            continue
        owner = module_of(rel)
        if owner is None:
            continue
        inside = rel[len(modules[owner].path.as_posix()) + 1:]
        if inside.startswith("Public/"):
            public[inside[len("Public/"):]] = owner
            continue
        for folder in PRIVATE_DIRS:
            if inside.startswith(folder + "/"):
                private[inside[len(folder) + 1:]].append(owner)
    return public, private


def strip_code(text: str) -> str:
    """Source with comments and string contents removed, line numbers kept."""
    text = BLOCK_COMMENT_RE.sub(lambda m: "\n" * m.group(0).count("\n"), text)
    lines = []
    for line in text.splitlines():
        line = LINE_COMMENT_RE.sub("", line)
        if not line.lstrip().startswith("#"):
            line = STRING_RE.sub('""', line)
        lines.append(line)
    return "\n".join(lines)


def build_graph(root: Path, files: list[str]) -> tuple[Graph, dict[str, str]]:
    modules = discover_modules(files)
    public, private = header_index(files, modules)
    file_set = set(files)
    graph = Graph(modules)
    texts: dict[str, str] = {}
    for rel in files:
        owner = module_of(rel)
        if owner is None or Path(rel).suffix not in CODE_SUFFIXES or is_test_file(rel):
            continue
        try:
            raw = (root / rel).read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        code = strip_code(raw)
        texts[rel] = code
        graph.sources.setdefault(owner, []).append(rel)
        for number, line in enumerate(code.splitlines(), 1):
            match = INCLUDE_RE.match(line)
            if not match:
                continue
            spelled = match.group(2)
            # A quoted include next to the file belongs to whoever owns that file.
            if match.group(1) == '"':
                beside = os.path.normpath(str(Path(rel).parent / spelled)).replace("\\", "/")
                if beside in file_set:
                    target = module_of(beside)
                    if target and target != owner:
                        graph.edges.setdefault(owner, {}).setdefault(target, f"{rel}:{number}")
                    continue
            target = public.get(spelled)
            if target is None:
                owners = private.get(spelled, [])
                if not owners or owner in owners:
                    continue
                target = owners[0]
                graph.private_includes.append((owner, target, spelled, f"{rel}:{number}"))
            if target != owner:
                graph.edges.setdefault(owner, {}).setdefault(target, f"{rel}:{number}")
    return graph, texts


def namespace_owners(files: list[str], modules: dict[str, Module], roots: list[str]):
    """<Root>::<Part> -> modules that publish headers under <Root>/<Part>/."""
    owners: dict[str, set[str]] = defaultdict(set)
    for rel in files:
        owner = module_of(rel)
        if owner is None:
            continue
        inside = rel[len(modules[owner].path.as_posix()) + 1:]
        parts = inside.split("/")
        if len(parts) >= 4 and parts[0] == "Public" and parts[1] in roots:
            owners[f"{parts[1]}::{parts[2]}"].add(owner)
    return owners


# ── the checks ──────────────────────────────────────────────────────────────


def matches(name: str, patterns: list[str]) -> bool:
    return any(fnmatch.fnmatchcase(name, pattern) for pattern in patterns)


def layer_ranks(rules: dict) -> dict[str, int]:
    ranks = {}
    for index, layer in enumerate(rules.get("layers", [])):
        for module in layer["modules"]:
            ranks[module] = index
    return ranks


def check_unlisted(graph: Graph, ranks: dict[str, int]) -> list[Violation]:
    return [Violation("unlisted", f"unlisted|{name}",
                      f"{name} has no layer in {RULES.as_posix()}; add it to one")
            for name in sorted(graph.modules) if name not in ranks]


def check_layers(graph: Graph, ranks: dict[str, int], rules: dict) -> list[Violation]:
    names = [layer["name"] for layer in rules.get("layers", [])]
    found = []
    for source, targets in sorted(graph.edges.items()):
        for target, where in sorted(targets.items()):
            if source in ranks and target in ranks and ranks[target] > ranks[source]:
                found.append(Violation(
                    "layers", f"layers|{source}|{target}",
                    f"{source} ({names[ranks[source]]}) uses {target}, which is in a higher "
                    f"layer ({names[ranks[target]]})", where))
    return found


def shortest_path(graph: Graph, start: str, goal_patterns: list[str]) -> list[str] | None:
    queue = deque([[start]])
    seen = {start}
    while queue:
        path = queue.popleft()
        for target in sorted(graph.edges.get(path[-1], {})):
            if target in seen:
                continue
            if matches(target, goal_patterns):
                return path + [target]
            seen.add(target)
            queue.append(path + [target])
    return None


def check_contracts(graph: Graph, rules: dict) -> list[Violation]:
    found = []
    for contract in rules.get("contracts", []):
        for source in sorted(graph.modules):
            if not matches(source, contract["from"]):
                continue
            if contract.get("indirect"):
                path = shortest_path(graph, source, contract["to"])
                if path:
                    found.append(Violation(
                        "contracts", f"contracts|{contract['name']}|{source}|{path[-1]}",
                        f"{contract['name']}: {' -> '.join(path)}",
                        graph.edges[path[0]][path[1]]))
                continue
            for target, where in sorted(graph.edges.get(source, {}).items()):
                if matches(target, contract["to"]):
                    found.append(Violation(
                        "contracts", f"contracts|{contract['name']}|{source}|{target}",
                        f"{contract['name']}: {source} -> {target}", where))
    return found


def strongly_connected(graph: Graph) -> list[set[str]]:
    index: dict[str, int] = {}
    low: dict[str, int] = {}
    stack: list[str] = []
    on_stack: set[str] = set()
    groups: list[set[str]] = []
    counter = [0]

    def visit(node: str) -> None:  # Tarjan; the module graph is small
        index[node] = low[node] = counter[0]
        counter[0] += 1
        stack.append(node)
        on_stack.add(node)
        for target in graph.edges.get(node, {}):
            if target not in index:
                visit(target)
                low[node] = min(low[node], low[target])
            elif target in on_stack:
                low[node] = min(low[node], index[target])
        if low[node] == index[node]:
            group = set()
            while True:
                member = stack.pop()
                on_stack.discard(member)
                group.add(member)
                if member == node:
                    break
            if len(group) > 1:
                groups.append(group)

    for node in sorted(set(graph.edges) | set(graph.modules)):
        if node not in index:
            visit(node)
    return groups


def check_cycles(graph: Graph) -> list[Violation]:
    # Keyed by edge, not by cycle: removing one edge of a cycle must not make
    # the remaining edges look new.
    found = []
    for group in strongly_connected(graph):
        members = " , ".join(sorted(group))
        for source in sorted(group):
            for target, where in sorted(graph.edges.get(source, {}).items()):
                if target in group:
                    found.append(Violation(
                        "cycles", f"cycles|{source}|{target}",
                        f"{source} -> {target} closes a cycle between {members}", where))
    return found


def check_private(graph: Graph) -> list[Violation]:
    return [Violation("private", f"private|{source}|{header}",
                      f"{source} includes {header}, a Private header of {target}", where)
            for source, target, header, where in sorted(set(graph.private_includes))]


def check_capabilities(graph: Graph, texts: dict[str, str], rules: dict) -> list[Violation]:
    found = []
    for name, capability in sorted(rules.get("capabilities", {}).items()):
        patterns = [re.compile(p) for p in capability["patterns"]]
        for module, files in sorted(graph.sources.items()):
            if "allowed_in" in capability and matches(module, capability["allowed_in"]):
                continue
            if "banned_in" in capability and not matches(module, capability["banned_in"]):
                continue
            for rel in files:
                for number, line in enumerate(texts[rel].splitlines(), 1):
                    if any(p.search(line) for p in patterns):
                        found.append(Violation(
                            "capabilities", f"capabilities|{name}|{rel}",
                            f"{module} uses {name}: {capability['why']}", f"{rel}:{number}"))
                        break
    return found


def block_body(text: str, start: int) -> str | None:
    """Text inside the braces that open at or after start."""
    open_at = text.find("{", start)
    if open_at < 0:
        return None
    depth = 0
    for index in range(open_at, len(text)):
        if text[index] == "{":
            depth += 1
        elif text[index] == "}":
            depth -= 1
            if depth == 0:
                return text[open_at + 1:index]
    return None


def only_forward_declarations(body: str) -> bool:
    """True for `namespace X { class Y; struct Z; }`: naming types, not adding code."""
    body = re.sub(r"\bnamespace\s+[\w:]+\s*\{|\}", " ", body)
    statements = [s.strip() + ";" for s in body.split(";") if s.strip()]
    return all(FORWARD_DECL_RE.match(re.sub(r"\s+", " ", s)) for s in statements)


def check_namespaces(graph: Graph, texts: dict[str, str], owners: dict[str, set[str]]) -> list[Violation]:
    found = []
    for module, files in sorted(graph.sources.items()):
        for rel in files:
            seen = set()
            text = texts[rel]
            for match in NAMESPACE_RE.finditer(text):
                namespace = f"{match.group(1)}::{match.group(2) or match.group(3)}"
                allowed = owners.get(namespace)
                if not allowed or module in allowed or namespace in seen:
                    continue
                body = block_body(text, match.end())
                if body is not None and only_forward_declarations(body):
                    continue
                seen.add(namespace)
                number = text.count("\n", 0, match.start()) + 1
                found.append(Violation(
                    "namespaces", f"namespaces|{namespace}|{rel}",
                    f"{module} defines code in {namespace}, which belongs to "
                    f"{', '.join(sorted(allowed))}", f"{rel}:{number}"))
    return found


def run_checks(root: Path, rules: dict) -> tuple[Graph, list[Violation]]:
    files = tracked_files(root)
    graph, texts = build_graph(root, files)
    ranks = layer_ranks(rules)
    owners = namespace_owners(files, graph.modules, rules.get("namespaces", {}).get("roots", []))
    violations = (check_unlisted(graph, ranks) + check_layers(graph, ranks, rules)
                  + check_contracts(graph, rules) + check_cycles(graph)
                  + check_private(graph) + check_capabilities(graph, texts, rules)
                  + check_namespaces(graph, texts, owners))
    return graph, violations


# ── output ──────────────────────────────────────────────────────────────────


def mermaid(graph: Graph, rules: dict, flagged: set[tuple[str, str]]) -> str:
    """Module graph, one box per layer; edges that break a rule are red."""
    ident = {name: re.sub(r"\W", "_", name) for name in graph.modules}
    out = ["```mermaid", "flowchart BT"]
    for index, layer in enumerate(rules.get("layers", [])):
        out.append(f'  subgraph L{index}["{layer["name"]}"]')
        for module in layer["modules"]:
            if module in ident:
                out.append(f'    {ident[module]}["{module.split("/")[1]}"]')
        out.append("  end")
    styles = []
    count = 0
    for source, targets in sorted(graph.edges.items()):
        for target in sorted(targets):
            if source in ident and target in ident:
                out.append(f"  {ident[source]} --> {ident[target]}")
                if (source, target) in flagged:
                    styles.append(f"  linkStyle {count} stroke:#d73a49,stroke-width:2px")
                count += 1
    out += styles + ["```"]
    return "\n".join(out)


def to_markdown(graph: Graph, rules: dict, new: list[Violation], known: int,
                fixed: list[str]) -> str:
    edges = sum(len(t) for t in graph.edges.values())
    out = ["## Module boundaries", "",
           f"{len(graph.modules)} modules, {edges} module dependencies. "
           f"{len(new)} new violation(s), {known} known in the baseline."]
    if fixed:
        out += ["", f"{len(fixed)} baseline entr(y/ies) no longer happen; run "
                "`check_module_boundaries.py --update-baseline` to drop them."]
    if new:
        out += ["", "| Rule | Where | Problem |", "| --- | --- | --- |"]
        for violation in new:
            out.append(f"| {violation.rule} | `{violation.where or '-'}` | {violation.message} |")
    flagged = {tuple(v.key.split("|")[1:3]) for v in new if v.rule in ("layers", "cycles")}
    out += ["", "<details><summary>Module graph (new violations in red)</summary>", "",
            mermaid(graph, rules, flagged), "", "</details>"]
    return "\n".join(out) + "\n"


def load_baseline(path: Path) -> set[str]:
    if not path.is_file():
        return set()
    return set(json.loads(path.read_text(encoding="utf-8")).get("violations", []))


def write_baseline(path: Path, violations: list[Violation]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    data = {
        "comment": "Known module boundary violations. Fix one, then run "
                   "check_module_boundaries.py --update-baseline. Never add entries by hand.",
        "violations": sorted({v.key for v in violations}),
    }
    path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--github", action="store_true", help="emit GitHub annotations")
    parser.add_argument("--strict", action="store_true", help="fail on new violations")
    parser.add_argument("--summary", action="store_true",
                        help="append the report to the run's summary page")
    parser.add_argument("--update-baseline", action="store_true")
    parser.add_argument("--all", action="store_true", help="list known violations too")
    args = parser.parse_args(argv)

    rules = tomllib.loads((args.root / RULES).read_text(encoding="utf-8"))
    graph, violations = run_checks(args.root, rules)
    baseline_path = args.root / BASELINE
    if args.update_baseline:
        write_baseline(baseline_path, violations)
        print(f"Module boundaries: baseline rewritten with {len({v.key for v in violations})} entries.")
        return 0

    baseline = load_baseline(baseline_path)
    unique: dict[str, Violation] = {}
    for violation in violations:
        unique.setdefault(violation.key, violation)
    new = [v for k, v in unique.items() if k not in baseline]
    fixed = sorted(baseline - unique.keys())
    known = len(unique) - len(new)

    shown = list(unique.values()) if args.all else new
    for violation in shown:
        where = f"{violation.where}: " if violation.where else ""
        print(f"[{violation.rule}] {where}{violation.message}")
        if args.github and violation in new:
            path, _, line = violation.where.rpartition(":")
            location = f" file={path},line={line}" if path else ""
            level = "error" if args.strict else "warning"
            print(f"::{level}{location}::[module {violation.rule}] {violation.message}")
    for key in fixed:
        print(f"fixed (drop from baseline): {key}")
    print(f"Module boundaries: {len(new)} new violation(s), {known} known in baseline, "
          f"{len(fixed)} fixed.")
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if args.summary and summary:
        with open(summary, "a", encoding="utf-8") as handle:
            handle.write(to_markdown(graph, rules, new, known, fixed))
    return 1 if new and args.strict else 0


if __name__ == "__main__":
    sys.exit(main())
