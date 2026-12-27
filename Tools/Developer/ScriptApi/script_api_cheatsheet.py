# SPDX-License-Identifier: MPL-2.0
"""Builds a cheatsheet of Saga's C# scripting API from the runtime bridge source.

Everything comes from the C# files, so running it again after the API changes
gives a cheatsheet that matches the code. It reads the public surface of
Engine/Managed/SagaScript.RuntimeBridge (and the protected members a behavior
inherits), the XML documentation on each member, and the sample scripts for
real lines that use a member. csharp_source.py next to it does the reading.

High and low level follow the engine's own markers, first match wins:
  1. [SagaBlock(Level = BlockLevel.Low)] or BlockLevel.High on the member.
  2. A member or section comment that says "low level" or "high level".
  3. A type comment such as "The Try methods are the low-level form".
  4. The type's own comment or its file: *LowLevel.cs, *HighLevel.cs, or an
     @brief that says low level or high level.
  5. Otherwise high level, the default authoring surface (BlockLevel.High).

Usage:
  python Tools/Developer/ScriptApi/script_api_cheatsheet.py --out build/script-api
  python Tools/Developer/ScriptApi/script_api_cheatsheet.py --lang tr --out build/script-api
"""

from __future__ import annotations

import argparse
import dataclasses
import html
import json
import pathlib
import re
import subprocess
import sys
from typing import Iterable

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

from csharp_source import HIGH, LOW, Member, Parser, TypeInfo  # noqa: E402


ROOT = pathlib.Path(__file__).resolve().parents[3]
DEFAULT_SOURCE = ROOT / "Engine/Managed/SagaScript.RuntimeBridge"
DEFAULT_SAMPLES = (ROOT / "Samples", ROOT / "Tests/Fixtures/CSharpScriptHost")
SCRIPT_BASE = "SagaScript"
SCRIPT_NAMESPACE = "SagaEngine.Scripting"


# ─── Levels, receivers and examples ─────────────────────────────────────────

def level_from_text(text: str) -> str:
    lowered = text.lower()
    low = re.search(r"\blow[ -]level\b", lowered)
    high = re.search(r"\bhigh[ -]level\b", lowered)
    if low and (not high or low.start() < high.start()):
        return LOW
    if high:
        return HIGH
    return ""


def attribute_level(attributes: Iterable[str]) -> str:
    for attribute in attributes:
        if re.match(r"\s*SagaBlock\b", attribute):
            match = re.search(r"Level\s*=\s*BlockLevel\.(Low|High)", attribute)
            return match.group(1).lower() if match else ""
    return ""


def block_label(attributes: Iterable[str]) -> tuple[str, str]:
    for attribute in attributes:
        if re.match(r"\s*SagaBlock\b", attribute):
            label = re.match(r"\s*SagaBlock\s*\(\s*\"((?:[^\"\\]|\\.)*)\"", attribute)
            faster = re.search(r"Faster\s*=\s*\"([^\"]+)\"", attribute)
            hidden = re.search(r"Hidden\s*=\s*true", attribute)
            choice = re.search(r"Choice\s*=\s*\"([^\"]+)\"", attribute)
            family = re.search(r"Family\s*=\s*\"([^\"]+)\"", attribute)
            text = "" if hidden or not label else label.group(1)
            text = text.replace("{~}", choice.group(1) if choice else family.group(1) if family else "…")
            return text, (faster.group(1) if faster else "")
    return "", ""


def classify(types: list[TypeInfo]) -> None:
    for info in types:
        type_text = " ".join(str(info.doc.get(k, "")) for k in ("summary", "remarks"))
        prefix_rule = re.search(r"\bThe (\w+) methods are the low-level form", type_text)
        # That sentence names some members, not the type, so it does not set the type's level.
        own_text = type_text.replace(prefix_rule.group(0), "") if prefix_rule else type_text
        info.level = level_from_text(own_text) or info.file_level or level_from_text(info.file_brief)
        info.level_reason = ("type comment" if level_from_text(own_text) else
                             f"file {info.file}" if info.file_level else
                             "file @brief" if level_from_text(info.file_brief) else "")
        for member in info.members:
            member_text = " ".join(str(member.doc.get(k, "")) for k in ("summary", "remarks"))
            rules = (
                (attribute_level(member.attributes), "[SagaBlock] Level"),
                (level_from_text(member_text), "member comment"),
                (level_from_text(member.section), f"section \"{member.section}\""),
                (LOW if prefix_rule and member.name.startswith(prefix_rule.group(1)) else "",
                 f"type comment: {prefix_rule.group(1) if prefix_rule else ''} methods are the low-level form"),
                (info.level, info.level_reason),
            )
            for level, reason in rules:
                if level:
                    member.level, member.level_reason = level, reason
                    break
            else:
                member.level, member.level_reason = HIGH, "default"


def assign_receivers(types: dict[str, TypeInfo]) -> None:
    """How a behavior reaches each service type: Self, World, Bodies, Context.State…"""
    base = types.get(SCRIPT_BASE)
    if base is None:
        return
    queue: list[tuple[TypeInfo, str]] = [(base, "")]
    seen = {SCRIPT_BASE}
    while queue:
        owner, prefix = queue.pop(0)
        for member in owner.members:
            if member.kind != "property" or member.is_static or member.type_name.endswith("?"):
                continue
            target = types.get(member.type_name)
            if target is None or target.name in seen or target.is_value and target.kind != "struct":
                continue
            if target.kind == "struct" and target.name != "ScriptScreen":
                continue
            seen.add(target.name)
            target.receiver = prefix + member.name
            if len(queue) < 64 and prefix.count(".") < 1:
                queue.append((target, prefix + member.name + "."))
    for info in types.values():
        if info.receiver or info.name == SCRIPT_BASE:
            continue
        for other in types.values():
            for member in other.members:
                produced = member.type_name.rstrip("?").split("<")[0]
                out = [p for p in member.parameters if p[0].startswith("out ") and p[0][4:].strip() == info.name]
                if produced == info.name or out or member.type_name.startswith(("IReadOnlyList<" + info.name, info.name + "[]")):
                    if other.name == info.name and member.kind in ("constructor", "operator"):
                        continue
                    path = member_path(other, member)
                    if path and path not in info.sources and other.name != info.name:
                        info.sources.append(path)


def receiver_for(info: TypeInfo) -> str:
    if info.receiver:
        return info.receiver
    known = LOCAL_NAMES.get(info.name) or PLACEHOLDERS.get(info.name, "")
    if re.fullmatch(r"[a-z]\w*", known):
        return known
    return lower_first(info.name.split(".")[-1])


def lower_first(name: str) -> str:
    return name[:1].lower() + name[1:]


def member_path(info: TypeInfo, member: Member) -> str:
    if member.kind in ("constructor", "operator", "value"):
        return ""
    if info.name == SCRIPT_BASE:
        return member.name if member.kind != "method" else member.name + "(…)"
    owner = info.full_name if member.is_static else receiver_for(info)
    suffix = "(…)" if member.kind == "method" else ""
    if member.kind == "indexer":
        return f"{owner}[i]"
    return f"{owner}.{member.name}{suffix}"


PLACEHOLDERS = {
    "float": "1f", "double": "1.0", "int": "1", "uint": "1u", "long": "1", "ulong": "1UL", "bool": "true",
    "string": "\"name\"", "Vector3": "Vector3.Up", "Color": "Color.Gold", "GameObject": "Self",
    "Player": "player", "BodyList": "bodies", "EntityQuery": "query", "NetWriter": "writer",
    "NetReader": "reader", "TimeSpan": "TimeSpan.FromSeconds(1)", "object": "value",
}
# What a local variable of these types is usually called in Saga code.
LOCAL_NAMES = {"Vector3": "position", "Color": "color", "RaycastHit": "hit", "CharacterMove": "move",
               "RayResult": "result", "UiNamedActionContext": "context"}
STRING_HINTS = {
    "action": "\"Jump\"", "actionId": "\"Jump\"", "moveAction": "\"Move\"", "jumpAction": "\"Jump\"",
    "message": "\"hello\"", "target": "\"door\"", "character": "\"hero\"", "scene": "\"level-2\"",
    "entry": "\"gate\"", "clip": "\"walk\"", "soundEvent": "\"coin\"", "key": "\"score\"",
    "name": "\"coin\"", "stableEntityId": "\"door\"", "contextId": "\"menu\"", "device": "\"keyboard\"",
    "hex": "\"#FFCC33\"", "text": "\"Ready\"", "unit": "\"m\"",
}


def placeholder(parameter_type: str, parameter_name: str) -> str:
    plain = parameter_type.replace("in ", "").replace("ref ", "").strip()
    if plain.startswith("out "):
        return f"out var {parameter_name}"
    if plain == "string":
        return STRING_HINTS.get(parameter_name, f"\"{parameter_name}\"")
    if plain.startswith(("ReadOnlySpan<", "Span<")):
        return parameter_name
    if plain in PLACEHOLDERS:
        return PLACEHOLDERS[plain]
    if plain.endswith("?"):
        return placeholder(plain[:-1], parameter_name)
    return parameter_name


def synthesize(info: TypeInfo, member: Member) -> str:
    if info.is_attribute:
        args = ", ".join(placeholder(t, n) for t, n, optional in member.parameters if not optional)
        name = attribute_name(info)
        if member.kind == "constructor":
            return f"[{name}({args})]" if args else f"[{name}]"
        if not member.settable:
            return ""
        return f"[{name}({member.name} = {placeholder(member.type_name, member.name)})]"
    if member.kind == "value":
        return f"{info.full_name}.{member.name}"
    if member.kind == "constructor":
        args = ", ".join(placeholder(t, n) for t, n, optional in member.parameters if not optional)
        return f"var {receiver_for(info)} = new {info.name}({args});"
    if member.kind == "operator":
        symbol = member.name.split(" ", 1)[1]
        names = [placeholder(t, n) if t != info.name else n for t, n, _ in member.parameters]
        if len(names) == 2:
            return f"var result = {names[0]} {symbol} {names[1]};"
        if len(names) == 1:
            return f"var result = {symbol}{names[0]};"
        return ""
    if info.name == SCRIPT_BASE:
        owner = ""
    elif member.is_static:
        owner = info.full_name + "."
    else:
        owner = receiver_for(info) + "."
    if member.kind == "method" and member.is_virtual and info.name == SCRIPT_BASE:
        parameters = ", ".join(f"{t} {n}" for t, n, _ in member.parameters)
        return f"public override void {member.name}({parameters}) {{ … }}"
    if member.kind == "method":
        name = member.name
        type_args = ""
        used = " ".join(t for t, _, _ in member.parameters)
        if member.type_parameters and not any(re.search(rf"\b{p}\b", used) for p in member.type_parameters):
            type_args = "<" + ", ".join(type_argument(member.constraints.get(p, "")) for p in member.type_parameters) + ">"
        args = ", ".join(placeholder(t, n) for t, n, optional in member.parameters if not optional)
        call = f"{owner}{name}{type_args}({args})"
        if member.type_name in ("void", ""):
            return call + ";"
        if member.type_name == "bool":
            return f"if ({call}) {{ }}"
        return f"var {result_name(member)} = {call};"
    if member.kind == "indexer":
        return f"var item = {owner.rstrip('.')}[0];"
    if member.kind in ("property", "field", "const", "event"):
        path = owner + member.name
        if member.kind == "event":
            return f"{path} += handler;"
        if member.settable and not member.is_static:
            return f"{path} = {placeholder(member.type_name, member.name)};"
        if member.type_name == "bool":
            return f"if ({path}) {{ }}"
        return f"var {lower_first(member.name)} = {path};"
    return ""


def type_argument(constraint: str) -> str:
    """A stand-in type for a generic parameter: a behavior class, or a component filter."""
    if "IScriptComponent" in constraint:
        return "TransformComponent"
    return "Coin"


def result_name(member: Member) -> str:
    base = member.type_name.split("<")[0].rstrip("?[]")
    if base in member.type_parameters:
        base = type_argument(member.constraints.get(base, ""))
    if base in ("int", "float", "double", "uint", "long"):
        return "count" if member.name.startswith(("Add", "Set", "Apply", "Find")) else lower_first(member.name)
    return lower_first(base) if base and base[0].isupper() else "value"


def code_like(fragment: str) -> bool:
    return bool(re.search(r"[(.=\[]", fragment)) and len(fragment) >= 4


@dataclasses.dataclass
class SampleLine:
    file: str
    line: int
    text: str


def load_samples(roots: Iterable[pathlib.Path]) -> list[SampleLine]:
    lines = []
    for root in roots:
        if not root.exists():
            continue
        for path in sorted(root.rglob("*.cs")):
            try:
                relative = path.relative_to(ROOT).as_posix()
            except ValueError:
                relative = path.as_posix()
            for number, text in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
                stripped = text.strip()
                if stripped and not stripped.startswith(("//", "/*", "*", "using ", "[")):
                    lines.append(SampleLine(relative, number, stripped))
    return lines


def sample_pattern(info: TypeInfo, member: Member) -> re.Pattern[str] | None:
    name = re.escape(member.name)
    if member.kind in ("constructor", "operator", "indexer", "value"):
        if member.kind == "value":
            return re.compile(rf"\b{re.escape(info.name)}\.{name}\b")
        if member.kind == "constructor" and not info.is_attribute:
            return re.compile(rf"\bnew\s+{re.escape(info.name)}\s*\(")
        return None
    call = r"\s*(<[^>]*>)?\s*\(" if member.kind == "method" else r"\b(?!\s*\()"
    if info.is_attribute:
        return None
    if info.name == SCRIPT_BASE:
        if member.kind == "method" and member.is_virtual:
            return None
        if member.kind != "method":
            return re.compile(rf"(?<![\w.]){name}\s*(\.\w|[-+*/]?=(?!=)|[;),\]]|\s[-+*/<>&|?])")
        return re.compile(rf"(?<![\w.]){name}{call}")
    if member.is_static:
        return re.compile(rf"\b{re.escape(info.full_name)}\.{name}{call}")
    if info.receiver:
        return re.compile(rf"(?<![\w.]){re.escape(info.receiver)}\.{name}{call}")
    return None


def usable_line(text: str) -> bool:
    if len(text) > 110 or re.match(r"(namespace|public|private|protected|internal|class|using)\b", text):
        return False
    for opener, closer in ("()", "[]", "{}"):
        if text.count(opener) != text.count(closer):
            return False
    return text.endswith((";", ")", "}")) or text.startswith(("if ", "if(", "while ", "foreach "))


def call_arguments(text: str, start: int) -> int | None:
    """How many arguments the call whose '(' is at or after start has; None when it is not a call."""
    open_index = text.find("(", start)
    if open_index < 0 or text[start:open_index].strip() not in ("",) and not re.fullmatch(r"\s*<[^>]*>\s*", text[start:open_index]):
        return None
    depth, count, empty = 0, 1, True
    for c in text[open_index:]:
        if c in "([{<":
            depth += 1
        elif c in ")]}>":
            depth -= 1
            if depth == 0:
                return 0 if empty else count
        elif c == "," and depth == 1:
            count += 1
        elif not c.isspace() and depth >= 1:
            empty = False
    return None


def fits(pattern: re.Pattern[str], text: str, member: Member) -> bool:
    """The line uses the member, and for a method with as many arguments as this overload takes."""
    match = pattern.search(text)
    if not match:
        return False
    if member.kind != "method" or member.is_virtual:
        return True
    name_end = text.find(member.name, match.start()) + len(member.name)
    count = call_arguments(text, name_end)
    if count is None:
        return False
    required = sum(not optional for _, _, optional in member.parameters)
    return required <= count <= len(member.parameters)


def link_receivers(types: list[TypeInfo]) -> None:
    """A property such as Bodies or Net is only the way in: show a call made through it."""
    by_name = {info.name: info for info in types}
    base = by_name.get(SCRIPT_BASE)
    if base is None:
        return
    for member in base.members:
        target = by_name.get(member.type_name)
        if member.kind != "property" or target is None or target.receiver != member.name:
            continue
        candidates = [m for m in target.members if m.level == member.level] or target.members
        candidates = sorted(candidates, key=lambda m: m.kind != "method")
        real = [m for m in candidates if m.example_source not in ("", "signature", "doc") and "\n" not in m.example]
        chosen = (real or [m for m in candidates if m.example and "\n" not in m.example] or [None])[0]
        if chosen is not None:
            member.example, member.example_source = chosen.example, chosen.example_source


def pick_examples(types: list[TypeInfo], samples: list[SampleLine]) -> None:
    for info in types:
        for member in info.members:
            example, source = "", ""
            fragments = [c for c in member.doc.get("code", []) if isinstance(c, str) and code_like(c)
                         and re.search(rf"\b{re.escape(member.name)}\b", c)]
            if member.doc.get("example"):
                example, source = str(member.doc["example"]), "doc"
            elif fragments:
                example, source = fragments[0], "doc"
            if not example:
                pattern = sample_pattern(info, member)
                if pattern:
                    hits = [line for line in samples if usable_line(line.text) and fits(pattern, line.text, member)]
                    if hits:
                        hits.sort(key=lambda line: (line.file.startswith("Tests/"), len(line.text) < 14,
                                                    len(line.text)))
                        best = hits[0]
                        example, source = best.text, f"{best.file}:{best.line}"
            if not example:
                example, source = synthesize(info, member), "signature"
            member.example, member.example_source = example, source


# ─── Building ───────────────────────────────────────────────────────────────

def read_api(source: pathlib.Path) -> list[TypeInfo]:
    types: list[TypeInfo] = []
    for path in sorted(source.glob("*.cs")):
        parser = Parser(path.read_text(encoding="utf-8"), path.name)
        file_types = parser.parse()
        brief = parser.file_brief()
        level = LOW if path.stem.endswith("LowLevel") else HIGH if path.stem.endswith("HighLevel") else ""
        for info in file_types:
            info.file_brief = brief
            info.file_level = level
        types.extend(file_types)
    return types


def host_only(info: TypeInfo) -> bool:
    """Types for the native host, not for behaviors: another namespace, or a table of native function pointers."""
    if info.namespace != SCRIPT_NAMESPACE:
        return True
    fields = [m for m in info.members if m.kind == "field"]
    return bool(fields) and sum("delegate*" in m.type_name for m in fields) * 2 > len(fields)


def build(source: pathlib.Path, sample_roots: Iterable[pathlib.Path]) -> list[TypeInfo]:
    types = read_api(source)
    for info in types:
        info.host_only = host_only(info)
    types = [info for info in types if not info.host_only] + [info for info in types if info.host_only]
    ALL_TYPES[:] = types
    by_name = {info.name: info for info in types}
    classify(types)
    assign_receivers(by_name)
    pick_examples(types, load_samples(sample_roots))
    link_receivers(types)
    return types


def source_revision(source: pathlib.Path) -> str:
    try:
        return subprocess.run(["git", "-C", str(source), "log", "-1", "--format=%h %cs", "--", "."],
                              capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return ""


# ─── Writing ────────────────────────────────────────────────────────────────

TEXT = {
    "en": {
        "title": "Saga C# scripting cheatsheet",
        "generated": "Generated by `Tools/Developer/ScriptApi/script_api_cheatsheet.py` from `{source}`{revision}. "
                     "Run it again after the API changes; nothing here is written by hand.",
        "counts": "{types} types, {members} members: {high} high level, {low} low level.",
        "levels": "High level is Saga's everyday surface: plain properties and calls that read like a sentence, "
                  "never throw, and are the blocks people see first. Low level gives the exact engine call: "
                  "many objects in one call, raw network messages, Try methods that report failure. "
                  "A member's level comes from `[SagaBlock(Level = …)]`, a comment that says low or high level, "
                  "or its file (`*LowLevel.cs`, `*HighLevel.cs`); everything else is high level.",
        "start": "Start here",
        "start_text": "A behavior is a C# class that derives from `SagaBehavior` (or `SagaSystem` for one behavior "
                      "that works on many objects). Override the events you need; everything below is reached "
                      "from inside it.",
        "high": "High level", "low": "Low level",
        "events": "Events you override", "behavior": "Inside a behavior (no prefix)",
        "reached": "Reached as `{receiver}`.", "from": "You get one from: {sources}.",
        "block": "Block", "faster": "Faster", "example": "example", "from_doc": "from its comment",
        "from_signature": "built from its signature", "why": "low level because: {reason}",
        "values": "Values", "attributes": "Attributes", "services": "Services", "types": "Value types and helpers",
        "contents": "Contents",
        "legend": "Each entry gives the signature, what it does (from its comment), and a line after → that uses it. "
                  "A line with a file name in brackets is real code from the samples; the others come from the "
                  "member's comment or are built from its signature.",
        "search": "Search members, such as Position, Raycast or jump", "all": "All", "shown": "{n} shown",
        "copy": "Copy", "copied": "Copied", "none": "Nothing matches.", "page_about":
        "A searchable cheatsheet of Saga's C# scripting API, generated from the engine source. Each entry has the "
        "signature, a short description and a line of code that uses it, split into high level and low level.",
        "left_out": "Left out",
        "left_out_text": "These public types are the native host's interface, not something a behavior calls: {names}.",
    },
    "tr": {
        "title": "Saga C# betik cheatsheet",
        "generated": "`Tools/Developer/ScriptApi/script_api_cheatsheet.py` ile `{source}` kaynağından üretildi{revision}. "
                     "API değişince yeniden çalıştırın; buradaki hiçbir satır elle yazılmadı. "
                     "Açıklamalar kaynaktaki İngilizce belgelerden gelir.",
        "counts": "{types} tip, {members} üye: {high} high level, {low} low level.",
        "levels": "High level Saga'nın gündelik yüzü: cümle gibi okunan, hata fırlatmayan özellik ve çağrılar; "
                  "bloklarda ilk görülenler. Low level motorun tam çağrısını verir: tek çağrıda çok nesne, ham ağ "
                  "mesajları, başarısızlığı bildiren Try metotları. Bir üyenin düzeyi `[SagaBlock(Level = …)]`, "
                  "low/high level diyen bir yorum ya da dosyası (`*LowLevel.cs`, `*HighLevel.cs`) ile belirlenir; "
                  "geri kalan her şey high level.",
        "start": "Buradan başla",
        "start_text": "Bir behavior, `SagaBehavior`dan (çok nesneyle çalışan tek behavior için `SagaSystem`den) "
                      "türeyen bir C# sınıfıdır. Gereken olayları override edin; aşağıdaki her şeye onun içinden "
                      "ulaşılır.",
        "high": "High level", "low": "Low level",
        "events": "Override edilen olaylar", "behavior": "Behavior'ın içinde (önek yok)",
        "reached": "`{receiver}` olarak ulaşılır.", "from": "Nereden alınır: {sources}.",
        "block": "Blok", "faster": "Hızlısı", "example": "örnek", "from_doc": "belgesinden",
        "from_signature": "imzasından kuruldu", "why": "low level çünkü: {reason}",
        "values": "Değerler", "attributes": "Attribute'lar", "services": "Servisler", "types": "Değer tipleri ve yardımcılar",
        "contents": "İçindekiler",
        "legend": "Her satırda imza, ne yaptığı (yorumundan) ve → işaretinden sonra onu kullanan bir satır var. "
                  "Yanında parantez içinde dosya adı olan satır örnek projelerdeki gerçek kod; diğerleri üyenin "
                  "yorumundan alındı ya da imzasından kuruldu.",
        "search": "Üye ara: Position, Raycast, jump…", "all": "Hepsi", "shown": "{n} gösteriliyor",
        "copy": "Kopyala", "copied": "Kopyalandı", "none": "Eşleşen yok.", "page_about":
        "Saga'nın C# betik API'si için aranabilir bir cheatsheet, motor kaynağından üretildi. Her üyenin imzası, kısa "
        "açıklaması ve onu kullanan bir kod satırı var; high level ve low level ayrı.",
        "left_out": "Dışarıda bırakılanlar",
        "left_out_text": "Bu public tipler native host'un arayüzü, behavior'ların çağırdığı şeyler değil: {names}.",
    },
}


def type_group(info: TypeInfo) -> str:
    if info.name == SCRIPT_BASE:
        return "behavior"
    if info.is_attribute or info.name == "Rpc" or info.full_name.startswith("Rpc."):
        return "attributes"
    if info.kind == "enum":
        return "values"
    if info.receiver:
        return "services"
    return "types"


def visible_members(info: TypeInfo, level: str) -> list[Member]:
    members = [m for m in info.members if m.level == level]
    if info.name == SCRIPT_BASE:
        members = [m for m in members if m.name != "Context"]
    return members


def describe(member: Member) -> str:
    return str(member.doc.get("summary") or member.doc.get("returns") or "")


def markdown(types: list[TypeInfo], lang: str, source: str, revision: str) -> str:
    t = TEXT[lang]
    api = [info for info in types if not info.host_only]
    members = [m for info in api for m in info.members]
    lines = [f"# {t['title']}", ""]
    lines.append(t["generated"].format(source=source, revision=f" ({revision})" if revision else ""))
    lines.append("")
    lines.append(t["counts"].format(types=len(api), members=len(members),
                                    high=sum(m.level == HIGH for m in members),
                                    low=sum(m.level == LOW for m in members)))
    lines.append("")
    lines.append(t["levels"])
    lines.append("")
    lines.append(t["legend"])
    lines.append("")
    lines += [f"## {t['start']}", "", t["start_text"], "", "```csharp", starter(types), "```", ""]

    for level in (HIGH, LOW):
        lines += [f"## {t[level]}", ""]
        for part in walk(types, level):
            if part.kind == "group":
                lines += [f"### {t[part.name]}", ""]
                continue
            if part.kind in ("events", "behavior"):
                lines += [f"### {t[part.kind]}", ""]
                lines += render_members(part.info, part.members, t, level)
                continue
            info = part.info
            heading = f"#### `{info.full_name}`" + (f" · `{info.receiver}`" if info.receiver else "")
            lines += [heading, ""]
            summary = str(info.doc.get("summary", ""))
            if summary:
                lines += [summary, ""]
            notes = type_notes(info, level, t, "`")
            if notes:
                lines += [" ".join(notes), ""]
            if part.usage:
                lines += ["```csharp", part.usage, "```", ""]
            lines += render_members(info, part.members, t, level)
    left_out = [info.full_name for info in types if info.host_only]
    if left_out:
        lines += [f"## {t['left_out']}", "", t["left_out_text"].format(names=", ".join(f"`{n}`" for n in left_out)), ""]
    return "\n".join(lines).rstrip() + "\n"


@dataclasses.dataclass
class Part:
    kind: str                      # group, events, behavior or type
    name: str = ""
    info: TypeInfo | None = None
    members: list[Member] = dataclasses.field(default_factory=list)
    usage: str = ""


def walk(types: list[TypeInfo], level: str) -> list[Part]:
    """The cheatsheet's order for one level: the behavior itself, services, value types, attributes, enums."""
    order = {"behavior": 0, "services": 1, "types": 2, "attributes": 3, "values": 4}
    api = [info for info in types if not info.host_only]
    api.sort(key=lambda i: (order[type_group(i)], i.receiver.count("."), i.receiver == "", i.full_name))
    parts: list[Part] = []
    current_group = None
    for info in api:
        chosen = visible_members(info, level)
        bare = not info.members and (info.level or HIGH) == level
        if not chosen and not bare:
            continue
        group = type_group(info)
        if info.name == SCRIPT_BASE:
            events = [m for m in chosen if m.kind == "method" and m.name.startswith("On") and m.is_virtual]
            rest = [m for m in chosen if m not in events]
            if events:
                parts.append(Part("events", info=info, members=events))
            if rest:
                parts.append(Part("behavior", info=info, members=rest))
            continue
        if group != current_group:
            parts.append(Part("group", name=group))
            current_group = group
        usage = str(info.doc.get("example", "")) or (attribute_usage(info) if bare else "")
        parts.append(Part("type", info=info, members=chosen, usage=usage if (bare or level == HIGH) else ""))
    return parts


def type_notes(info: TypeInfo, level: str, t: dict[str, str], quote: str) -> list[str]:
    notes = []
    if info.receiver:
        notes.append(t["reached"].format(receiver=info.receiver).replace("`", quote))
    if info.sources:
        notes.append(t["from"].format(sources=", ".join(f"{quote}{s}{quote}" for s in info.sources[:4])))
    if level == LOW and info.level == LOW and info.level_reason:
        notes.append(t["why"].format(reason=info.level_reason) + ".")
    return notes


def attribute_name(info: TypeInfo) -> str:
    """How the attribute is written in brackets; an abstract one is shown through its first subclass."""
    chosen = info
    if "abstract" in info.modifiers:
        chosen = next((other for other in ALL_TYPES if info.name in other.bases), info)
    return chosen.full_name[:-len("Attribute")] if chosen.full_name.endswith("Attribute") else chosen.full_name


ALL_TYPES: list[TypeInfo] = []


def attribute_usage(info: TypeInfo) -> str:
    if not info.is_attribute:
        return ""
    name = attribute_name(info)
    targets = " ".join(info.attributes)
    if "AttributeTargets.Class" in targets:
        return f"[{name}]\npublic sealed class Example : SagaBehavior {{ }}"
    if "AttributeTargets.Field" in targets or "AttributeTargets.Property" in targets:
        return f"[{name}] public int Score;"
    if "AttributeTargets.Method" in targets:
        return f"[{name}]\npublic void Example() {{ }}"
    return f"[{name}]"


def render_members(info: TypeInfo, members: list[Member], t: dict[str, str], level: str) -> list[str]:
    lines = []
    grouped: dict[str, list[Member]] = {}
    for member in members:
        grouped.setdefault(member.name, []).append(member)
    for name, overloads in grouped.items():
        first = overloads[0]
        signatures = "  ".join(f"`{m.signature}`" for m in overloads)
        lines.append(f"- {signatures}")
        text = next((describe(m) for m in overloads if describe(m)), "")
        if text:
            lines.append(f"  {text}")
        extra = []
        label, faster = next(((block_label(m.attributes)) for m in overloads if any(block_label(m.attributes))), ("", ""))
        if label:
            extra.append(f"{t['block']}: “{label}”")
        if faster:
            extra.append(f"{t['faster']}: `{faster}`")
        if level == LOW and first.level_reason not in ("", "default", info.level_reason):
            extra.append(t["why"].format(reason=first.level_reason))
        if extra:
            lines.append("  " + " · ".join(extra))
        example = next((m for m in overloads if m.example_source not in ("", "signature")), first)
        if example.example:
            origin = "" if example.example_source in ("doc", "signature") else f" ({example.example_source})"
            if "\n" in example.example:
                lines += [f"  →{origin}", "", "  ```csharp"]
                lines += ["  " + row for row in example.example.splitlines()]
                lines += ["  ```"]
            else:
                lines.append(f"  → `{example.example}`{origin}")
        lines.append("")
    return lines


def starter(types: list[TypeInfo]) -> str:
    by_name = {info.name: info for info in types}
    base = by_name.get(SCRIPT_BASE)
    events = [m for m in base.members if m.name.startswith("On") and m.is_virtual] if base else []
    wanted = [m for m in events if m.name in ("OnStart", "OnUpdate", "OnTouch")] or events[:2]
    body = ["using SagaEngine.Scripting;", "", "public sealed class Spinner : SagaBehavior", "{"]
    for member in wanted:
        parameters = ", ".join(f"{t} {n}" for t, n, _ in member.parameters)
        body.append(f"    public override void {member.name}({parameters})")
        body.append("    {")
        if member.name == "OnUpdate":
            body.append("        Self.Rotate(0, 90 * Time.Delta, 0);")
        elif member.name == "OnStart":
            body.append("        Log.Info(\"ready\");")
        elif member.name == "OnTouch":
            body.append("        if (other.Is(\"coin\")) other.Destroy();")
        body.append("    }")
        if member is not wanted[-1]:
            body.append("")
    body.append("}")
    return "\n".join(body)


# ─── HTML page ──────────────────────────────────────────────────────────────

PAGE_STYLE = """
:root{color-scheme:light dark;--bg:light-dark(#ffffff,#070f26);--ink:light-dark(#14213d,#e8ecf6);
--band:#0b1f4b;--soft:light-dark(#f3f5fa,#0f1c3d);--line:light-dark(#dde2ee,#22325c);--mute:light-dark(#55607a,#a3adc6);
--acc:light-dark(#c40d52,#ff5c97);--code:light-dark(#0b1f4b,#cfe0ff)}
:root[data-theme=light]{color-scheme:light}:root[data-theme=dark]{color-scheme:dark}
*{box-sizing:border-box;min-width:0}
body{margin:0;background:var(--bg);color:var(--ink);font:16px/1.55 "Red Hat Text",system-ui,sans-serif;overflow-x:clip}
h1,h2,h3{font-family:"Red Hat Display",system-ui,sans-serif;font-weight:700;line-height:1.1;margin:0}
h1{font-size:clamp(32px,5vw,48px)}h2{font-size:28px;margin:40px 0 8px}h3{font-size:20px;margin:28px 0 6px;color:var(--mute)}
code,pre{font:14px/1.5 ui-monospace,"SFMono-Regular",Consolas,monospace}code{overflow-wrap:anywhere}
pre{overflow-x:auto;margin:0;padding:14px 16px;background:var(--soft);border-radius:8px;color:var(--code)}
.band{background:var(--band);color:#fff;padding:32px 16px 24px}.band p{color:#d5dcf0;max-width:70ch}
.wrap{max-width:1240px;margin:0 auto;padding:0 16px}.band .wrap{padding:0}
.figs{display:flex;flex-wrap:wrap;gap:12px 32px;margin:18px 0 0}.figs b{display:block;font:700 30px "Red Hat Display",sans-serif}
.figs span{color:#d5dcf0;font-size:14px}.figs .lowfig b{color:#ff7aa8}
.bar{position:sticky;top:0;z-index:2;background:var(--bg);border-bottom:1px solid var(--line);padding:10px 0}
.bar .wrap{display:flex;flex-wrap:wrap;gap:10px;align-items:center}
#q{flex:1 1 280px;font:16px "Red Hat Text",sans-serif;padding:10px 14px;min-height:44px;border:1px solid var(--line);
border-radius:8px;background:var(--soft);color:var(--ink)}
.seg button,.copy{font:600 15px "Red Hat Text",sans-serif;min-height:44px;padding:0 16px;border:1px solid var(--line);
background:var(--bg);color:var(--ink);cursor:pointer}.seg{display:flex}.seg button:first-child{border-radius:8px 0 0 8px}
.seg button:last-child{border-radius:0 8px 8px 0}.seg button[aria-pressed=true]{background:var(--band);color:#fff;border-color:var(--band)}
:focus-visible{outline:3px solid var(--acc);outline-offset:2px}#count{color:var(--mute);font-size:14px}
.start{display:grid;grid-template-columns:minmax(0,1fr) minmax(0,1.3fr);gap:24px;align-items:start;margin-top:28px}
@media(max-width:800px){.start{grid-template-columns:minmax(0,1fr)}}
.copy{border-radius:8px;min-height:36px;margin:8px 0 0;font-size:14px}
.type{border-top:2px solid var(--band);padding:14px 0 6px;margin-top:18px}.type h4{margin:0;font:700 19px "Red Hat Display",sans-serif}
.type h4 small{font:500 15px "Red Hat Text",sans-serif;color:var(--acc)}.type>p{margin:4px 0;color:var(--mute);max-width:80ch}
.m{display:grid;grid-template-columns:minmax(0,1fr) minmax(0,1fr);gap:4px 24px;padding:10px 0;border-bottom:1px solid var(--line)}
@media(max-width:800px){.m{grid-template-columns:minmax(0,1fr)}}
.m .sig code{font-weight:600}.m p{margin:2px 0;font-size:15px}.m .meta{color:var(--mute);font-size:14px}
.m .ex code{display:block;background:var(--soft);padding:6px 10px;border-radius:6px;color:var(--code)}
.m .ex small{display:block;color:var(--mute);font-size:13px;margin-top:2px}.lowtag{color:var(--acc);font-weight:600}
[hidden]{display:none!important}footer{color:var(--mute);font-size:14px;padding:32px 0 48px}
"""

PAGE_SCRIPT = """{
const q=document.getElementById('q'),count=document.getElementById('count'),none=document.getElementById('none');
const shown=count.dataset.text;let level='all';
const entries=[...document.querySelectorAll('.m')],types=[...document.querySelectorAll('.type,.solo')];
const levels=[...document.querySelectorAll('section[data-level]')];
function apply(){const words=q.value.toLowerCase().split(/\\s+/).filter(Boolean);let n=0;
for(const e of entries){const ok=words.every(w=>e.dataset.s.includes(w));e.hidden=!ok;if(ok&&(level==='all'||e.closest('section').dataset.level===level))n++}
for(const t of types){const own=[...t.querySelectorAll('.m')];t.hidden=own.length?own.every(e=>e.hidden):words.length>0&&!words.every(w=>t.dataset.s.includes(w))}
for(const s of levels){s.hidden=level!=='all'&&s.dataset.level!==level;for(const g of s.querySelectorAll('.group')){
let next=g.nextElementSibling,any=false;while(next&&!next.classList.contains('group')){if(!next.hidden)any=true;next=next.nextElementSibling}g.hidden=!any}}
count.textContent=shown.replace('{n}',n);none.hidden=n>0}
q.addEventListener('input',apply);
for(const b of document.querySelectorAll('.seg button'))b.addEventListener('click',()=>{level=b.dataset.level;
for(const o of document.querySelectorAll('.seg button'))o.setAttribute('aria-pressed',o===b);apply()});
for(const b of document.querySelectorAll('.copy'))b.addEventListener('click',()=>{const code=b.previousElementSibling.textContent;
navigator.clipboard.writeText(code).then(()=>{b.textContent=b.dataset.done;setTimeout(()=>b.textContent=b.dataset.label,1500)}).catch(()=>{})});
apply()}"""

# Puts the search text back when the page reloads (the hosting viewer's own hook; harmless elsewhere).
PAGE_RESTORE = (
    "<script type=\"module\">const h=self.claude?.hot,$=i=>document.getElementById(i),v=e=>/checkbox|radio/.test(e.type)?"
    "e.checked:e.value,was={},t={},L=new Promise(r=>addEventListener('DOMContentLoaded',r)).then(()=>document.querySelectorAll"
    "('input,textarea,select').forEach(e=>{if(/^[cr]|-o/.test(e.type)||!/[^a-z](file|select-m.*|pass(wd|words?|code|phrase|"
    "port)?|pwd|[a-z]*(secret|token)|(api|private)[\\W_]*keys?|cc(n.*)?|(credit|debit)?card(n.*)?|cv[vc]|security[\\W_]*"
    "(code|num.*)|ssn|iban|pin(code)?|t?otp|(account|routing)[\\W_]*n(um(ber)?|o)|one-time)[^a-z]/i.test(['',e.type,e.id,"
    "e.name,e.autocomplete,e.ariaLabel,e.placeholder,e.labels?.[0]?.textContent,''].join().replace(/[A-Z]+/g,c=>' '+c)))"
    "was[e.id]=v(e)}));let n=0;for(const x of['keydown','pointerdown'])addEventListener(x,e=>e.isTrusted&&(n=0),true);"
    "addEventListener('input',e=>{t[e.target.id]=1;h?.snapshot(()=>({_:Object.keys(t).filter(i=>i in was&&$(i)).map(i=>"
    "[i,was[i],v($(i))]),n:n+1}))},true);h?.ready(async d=>{await L;if((n=d.n|0)<9)d._?.forEach(([i,a,b])=>{const e=$(i),"
    "c=e&&v(e);if(e&&was[i]===a&&c!==b)if(b===!!b)e.click();else if(e.value=b,e.value!==b)e.value=c;else for(const x of"
    "['input','change'])e.dispatchEvent(new Event(x,{bubbles:true}))})})</script>"
)


def page(types: list[TypeInfo], lang: str, source: str, revision: str) -> str:
    """The cheatsheet as one self-contained HTML page with search and a high/low switch."""
    t = TEXT[lang]
    e = html.escape
    api = [info for info in types if not info.host_only]
    members = [m for info in api for m in info.members]
    high, low = sum(m.level == HIGH for m in members), sum(m.level == LOW for m in members)
    inline = lambda text: re.sub(r"`([^`]+)`", lambda m: f"<code>{m.group(1)}</code>", e(text, quote=False))
    out = [f"<!DOCTYPE html><html lang=\"{lang}\"><head><meta charset=\"utf-8\">",
           "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">",
           f"<title>{e(t['title'])}</title>", f"<meta name=\"claude:search\" content=\"{e(t['page_about'])}\">",
           "<link rel=\"preconnect\" href=\"https://fonts.googleapis.com\">",
           "<link rel=\"stylesheet\" href=\"https://fonts.googleapis.com/css2?family=Red+Hat+Display:wght@700&"
           "family=Red+Hat+Text:wght@400;500;600&display=swap\">", f"<style>{PAGE_STYLE}</style></head><body>"]
    generated = t["generated"].format(source=source, revision=f" ({revision})" if revision else "")
    out += [f"<header class=\"band\"><div class=\"wrap\"><h1>{e(t['title'])}</h1><p>{inline(generated)}</p>",
            "<div class=\"figs\">",
            f"<div><b>{len(api)}</b><span>types</span></div><div><b>{len(members)}</b><span>members</span></div>",
            f"<div><b>{high}</b><span>{e(t['high'])}</span></div>",
            f"<div class=\"lowfig\"><b>{low}</b><span>{e(t['low'])}</span></div></div></div></header>"]
    out += ["<div class=\"bar\"><div class=\"wrap\">",
            f"<input id=\"q\" type=\"search\" autocomplete=\"off\" placeholder=\"{e(t['search'])}\" "
            f"aria-label=\"{e(t['search'])}\">",
            "<div class=\"seg\" role=\"group\">"]
    for key, label in (("all", t["all"]), (HIGH, t["high"]), (LOW, t["low"])):
        out.append(f"<button type=\"button\" id=\"level-{key}\" data-level=\"{key}\" "
                   f"aria-pressed=\"{'true' if key == 'all' else 'false'}\">{e(label)}</button>")
    out += ["</div>", f"<span id=\"count\" data-text=\"{e(t['shown'])}\"></span></div></div>", "<main class=\"wrap\">"]
    out += ["<div class=\"start\"><div>", f"<h2>{e(t['start'])}</h2><p>{inline(t['start_text'])}</p>",
            f"<p>{inline(t['levels'])}</p><p>{inline(t['legend'])}</p></div>",
            f"<div><pre><code>{e(starter(types))}</code></pre>{copy_button(t)}</div></div>",
            f"<p id=\"none\" hidden>{e(t['none'])}</p>"]
    for level in (HIGH, LOW):
        out.append(f"<section data-level=\"{level}\"><h2>{e(t[level])}</h2>")
        for part in walk(types, level):
            if part.kind == "group":
                out.append(f"<h3 class=\"group\">{e(t[part.name])}</h3>")
                continue
            info = part.info
            if part.kind in ("events", "behavior"):
                out.append(f"<h3 class=\"group\">{e(t[part.kind])}</h3><div class=\"solo\" data-s=\"\">")
                out += page_members(info, part.members, t, level, inline)
                out.append("</div>")
                continue
            words = " ".join([info.full_name, info.receiver, str(info.doc.get("summary", ""))]).lower()
            out.append(f"<article class=\"type\" data-s=\"{e(words)}\"><h4>{e(info.full_name)}"
                       + (f" <small>{e(info.receiver)}</small>" if info.receiver else "") + "</h4>")
            summary = str(info.doc.get("summary", ""))
            if summary:
                out.append(f"<p>{inline(summary)}</p>")
            notes = type_notes(info, level, t, "`")
            if notes:
                out.append(f"<p>{inline(' '.join(notes))}</p>")
            if part.usage:
                out.append(f"<pre><code>{e(part.usage)}</code></pre>{copy_button(t)}")
            out += page_members(info, part.members, t, level, inline)
            out.append("</article>")
        out.append("</section>")
    left_out = [info.full_name for info in types if info.host_only]
    footer = t["left_out_text"].format(names=", ".join(f"`{n}`" for n in left_out)) if left_out else ""
    out += [f"<footer>{inline(footer)}</footer></main>", f"<script>{PAGE_SCRIPT}</script>", PAGE_RESTORE,
            "</body></html>"]
    return "\n".join(out) + "\n"


def copy_button(t: dict[str, str]) -> str:
    return (f"<button type=\"button\" class=\"copy\" data-label=\"{html.escape(t['copy'])}\" "
            f"data-done=\"{html.escape(t['copied'])}\">{html.escape(t['copy'])}</button>")


def page_members(info: TypeInfo, members: list[Member], t: dict[str, str], level: str, inline) -> list[str]:
    e = html.escape
    out = []
    grouped: dict[str, list[Member]] = {}
    for member in members:
        grouped.setdefault(member.name, []).append(member)
    for name, overloads in grouped.items():
        first = overloads[0]
        text = next((describe(m) for m in overloads if describe(m)), "")
        label, faster = next((block_label(m.attributes) for m in overloads if any(block_label(m.attributes))), ("", ""))
        meta = []
        if label:
            meta.append(f"{e(t['block'])}: “{e(label)}”")
        if faster:
            meta.append(f"{e(t['faster'])}: <code>{e(faster)}</code>")
        if level == LOW and first.level_reason not in ("", "default", info.level_reason):
            meta.append(f"<span class=\"lowtag\">{e(t['why'].format(reason=first.level_reason))}</span>")
        example = next((m for m in overloads if m.example_source not in ("", "signature")), first)
        words = " ".join([info.full_name, info.receiver, name, text, label] + [m.signature for m in overloads]).lower()
        out.append(f"<div class=\"m\" data-s=\"{e(words)}\"><div>")
        out += [f"<div class=\"sig\"><code>{e(m.signature)}</code></div>" for m in overloads]
        if text:
            out.append(f"<p>{inline(text)}</p>")
        if meta:
            out.append(f"<p class=\"meta\">{' · '.join(meta)}</p>")
        out.append("</div><div class=\"ex\">")
        if example.example:
            if "\n" in example.example:
                out.append(f"<pre><code>{e(example.example)}</code></pre>")
            else:
                out.append(f"<code>{e(example.example)}</code>")
            if example.example_source not in ("doc", "signature"):
                out.append(f"<small>{e(example.example_source)}</small>")
        out.append("</div></div>")
    return out


def as_json(types: list[TypeInfo], revision: str) -> dict[str, object]:
    return {
        "revision": revision,
        "types": [
            {
                "name": info.full_name, "kind": info.kind, "file": info.file, "receiver": info.receiver,
                "hostOnly": info.host_only,
                "summary": info.doc.get("summary", ""), "sources": info.sources,
                "members": [
                    {
                        "name": m.name, "kind": m.kind, "signature": m.signature, "level": m.level,
                        "levelReason": m.level_reason, "summary": describe(m), "access": m.access,
                        "static": m.is_static, "block": block_label(m.attributes)[0],
                        "faster": block_label(m.attributes)[1], "example": m.example,
                        "exampleSource": m.example_source,
                    }
                    for m in info.members
                ],
            }
            for info in types
        ],
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--source", type=pathlib.Path, default=DEFAULT_SOURCE,
                        help="folder with the runtime bridge C# files")
    parser.add_argument("--samples", type=pathlib.Path, action="append",
                        help="folder of scripts to take real example lines from (repeatable)")
    parser.add_argument("--out", type=pathlib.Path, default=ROOT / "build/script-api",
                        help="folder for cheatsheet.md, cheatsheet.html and cheatsheet.json")
    parser.add_argument("--lang", choices=sorted(TEXT), default="en", help="language of headings and labels")
    parser.add_argument("--stdout", action="store_true", help="print the Markdown instead of writing files")
    arguments = parser.parse_args(argv)

    source = arguments.source.resolve()
    if not any(source.glob("*.cs")):
        print(f"no C# files in {source}", file=sys.stderr)
        return 2
    types = build(source, arguments.samples or DEFAULT_SAMPLES)
    revision = source_revision(source)
    try:
        shown = source.relative_to(ROOT).as_posix()
    except ValueError:
        shown = source.as_posix()
    text = markdown(types, arguments.lang, shown, revision)
    if arguments.stdout:
        sys.stdout.write(text)
        return 0
    arguments.out.mkdir(parents=True, exist_ok=True)
    suffix = "" if arguments.lang == "en" else f".{arguments.lang}"
    (arguments.out / f"cheatsheet{suffix}.md").write_text(text, encoding="utf-8")
    (arguments.out / f"cheatsheet{suffix}.html").write_text(page(types, arguments.lang, shown, revision),
                                                            encoding="utf-8")
    (arguments.out / "cheatsheet.json").write_text(json.dumps(as_json(types, revision), indent=2) + "\n",
                                                   encoding="utf-8")
    shown_types = [info for info in types if not info.host_only]
    members = sum(len(info.members) for info in shown_types)
    print(f"wrote {arguments.out / f'cheatsheet{suffix}.md'} ({len(shown_types)} types, {members} members)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
