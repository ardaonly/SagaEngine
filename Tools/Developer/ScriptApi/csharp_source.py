# SPDX-License-Identifier: MPL-2.0
"""Reads the public surface of C# files without a compiler: types, members and their XML comments.

It is made for the runtime bridge's plain style of C#. Comments, strings and
characters are blanked out first, so braces can be counted to find where each
declaration starts and ends; method bodies are skipped, never interpreted.
"""

from __future__ import annotations

import dataclasses
import html
import re


HIGH, LOW = "high", "low"

MODIFIERS = {
    "public", "protected", "internal", "private", "static", "readonly", "sealed", "abstract",
    "virtual", "override", "new", "partial", "unsafe", "extern", "volatile", "async", "required",
    "const", "event", "implicit", "explicit", "fixed", "file", "ref", "scoped",
}


# ─── Reading C# ─────────────────────────────────────────────────────────────

@dataclasses.dataclass
class Comment:
    start: int
    end: int
    text: str
    doc: bool


def mask_source(text: str) -> tuple[str, list[Comment]]:
    """Blanks out comments, strings and characters (same length) and returns the comments.

    The masked text keeps every brace that is code, so declarations can be
    matched by counting braces.
    """
    out = list(text)
    comments: list[Comment] = []
    i, n = 0, len(text)

    def blank(a: int, b: int) -> None:
        for k in range(a, b):
            if out[k] != "\n":
                out[k] = " "

    def skip_string(j: int, verbatim: bool, interpolated: bool, raw_quotes: int = 0) -> int:
        """j is just past the opening quote(s); returns the index just past the closing quote."""
        while j < n:
            c = text[j]
            if raw_quotes:
                if text.startswith('"' * raw_quotes, j):
                    return j + raw_quotes
                if interpolated and c == "{":
                    j = skip_code(j + 1, "}")
                    continue
                j += 1
                continue
            if interpolated and c == "{":
                if text.startswith("{{", j):
                    j += 2
                    continue
                j = skip_code(j + 1, "}")
                continue
            if verbatim:
                if c == '"':
                    if text.startswith('""', j):
                        j += 2
                        continue
                    return j + 1
            else:
                if c == "\\":
                    j += 2
                    continue
                if c == '"' or c == "\n":
                    return j + 1
            j += 1
        return n

    def skip_code(j: int, closer: str) -> int:
        """Skips code inside an interpolation hole up to the matching closer."""
        depth = 0
        while j < n:
            c = text[j]
            if c == '"' or (c in "$@" and j + 1 < n and text[j + 1] in '"$@'):
                j = literal(j)
                continue
            if c == "'":
                j = char_literal(j)
                continue
            if c in "({[":
                depth += 1
            elif c in ")]}":
                if depth == 0 and c == closer:
                    return j + 1
                depth -= 1
            j += 1
        return n

    def literal(j: int) -> int:
        k = j
        verbatim = interpolated = False
        while k < n and text[k] in "$@":
            verbatim |= text[k] == "@"
            interpolated |= text[k] == "$"
            k += 1
        quotes = 0
        while k + quotes < n and text[k + quotes] == '"':
            quotes += 1
        if quotes >= 3:
            return skip_string(k + quotes, False, interpolated, quotes)
        return skip_string(k + 1, verbatim, interpolated)

    def char_literal(j: int) -> int:
        k = j + 1
        if k < n and text[k] == "\\":
            k += 2
        else:
            k += 1
        while k < n and text[k] != "'" and text[k] != "\n":
            k += 1
        return k + 1

    while i < n:
        c = text[i]
        if text.startswith("//", i):
            end = text.find("\n", i)
            end = n if end < 0 else end
            doc = text.startswith("///", i) and not text.startswith("////", i)
            comments.append(Comment(i, end, text[i + (3 if doc else 2):end], doc))
            blank(i, end)
            i = end
        elif text.startswith("/*", i):
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            comments.append(Comment(i, end, text[i + 2:end - 2], False))
            blank(i, end)
            i = end
        elif c == '"' or (c in "$@" and i + 1 < n and text[i + 1] in '"$@'):
            end = literal(i)
            blank(i, end)
            i = end
        elif c == "'":
            end = char_literal(i)
            blank(i, end)
            i = end
        else:
            i += 1
    return "".join(out), comments


@dataclasses.dataclass
class Member:
    kind: str                 # method, property, field, const, event, indexer, constructor, operator, value
    name: str
    signature: str
    type_name: str            # return or value type, "" for constructors
    is_static: bool
    access: str               # public or protected
    doc: dict[str, object]
    attributes: list[str]
    section: str              # text of the nearest "// ─── … ───" heading above it
    parameters: list[tuple[str, str, bool]]
    settable: bool = False
    is_virtual: bool = False
    type_parameters: list[str] = dataclasses.field(default_factory=list)
    constraints: dict[str, str] = dataclasses.field(default_factory=dict)
    level: str = HIGH
    level_reason: str = ""
    example: str = ""
    example_source: str = ""


@dataclasses.dataclass
class TypeInfo:
    kind: str                 # class, struct, record, record struct, interface, enum
    name: str
    full_name: str            # Outer.Inner for nested types
    file: str
    modifiers: set[str]
    doc: dict[str, object]
    attributes: list[str]
    bases: list[str]
    members: list[Member] = dataclasses.field(default_factory=list)
    file_level: str = ""
    file_brief: str = ""
    level: str = ""
    level_reason: str = ""
    receiver: str = ""
    sources: list[str] = dataclasses.field(default_factory=list)
    namespace: str = ""
    host_only: bool = False

    @property
    def is_value(self) -> bool:
        return "struct" in self.kind or self.kind == "enum"

    @property
    def is_attribute(self) -> bool:
        return self.name.endswith("Attribute") and self.kind == "class"


class Parser:
    def __init__(self, text: str, file: str):
        self.text = text
        self.file = file
        self.masked, self.comments = mask_source(text)
        self.types: list[TypeInfo] = []

    # Small helpers on the masked text.

    def skip_ws(self, i: int, end: int) -> int:
        while i < end and self.masked[i].isspace():
            i += 1
        return i

    def match(self, i: int, end: int, opener: str, closer: str) -> int:
        """Index just past the closer that matches the opener at i."""
        depth = 0
        while i < end:
            c = self.masked[i]
            if c == opener:
                depth += 1
            elif c == closer:
                depth -= 1
                if depth == 0:
                    return i + 1
            i += 1
        return end

    def statement_end(self, i: int, end: int) -> int:
        """Index just past the ';' that ends the statement starting at i, counting every bracket."""
        depth = 0
        while i < end:
            c = self.masked[i]
            if c in "([{":
                depth += 1
            elif c in ")]}":
                depth -= 1
            elif c == ";" and depth <= 0:
                return i + 1
            i += 1
        return end

    def doc_before(self, start: int) -> tuple[dict[str, object], str]:
        """The /// block that ends right before start, and the nearest section heading above it."""
        lines: list[str] = []
        position = start
        for comment in reversed(self.comments):
            if comment.end > position:
                continue
            between = self.text[comment.end:position]
            if between.strip():
                break
            if not comment.doc:
                break
            lines.append(comment.text)
            position = comment.start
        lines.reverse()
        section = ""
        for comment in self.comments:
            if comment.start >= start:
                break
            heading = re.match(r"\s*[─-]{3,}\s*(.+?)\s*[─-]*\s*$", comment.text)
            if heading and not comment.doc:
                section = heading.group(1)
        return parse_doc("\n".join(lines)), section

    def file_brief(self) -> str:
        for comment in self.comments:
            match = re.match(r"\s*@brief\s+(.*)", comment.text)
            if match:
                return match.group(1).strip()
        return ""

    # Declarations.

    def parse(self) -> list[TypeInfo]:
        text = self.masked
        start = 0
        namespace = re.search(r"\bnamespace\s+([\w.]+)\s*;", text)
        if namespace:
            start = namespace.end()
        self.parse_body(start, len(text), None)
        for info in self.types:
            info.namespace = namespace.group(1) if namespace else ""
        return self.types

    def read_attributes(self, i: int, end: int) -> tuple[list[str], int]:
        attributes = []
        while True:
            i = self.skip_ws(i, end)
            if i < end and self.masked[i] == "[":
                close = self.match(i, end, "[", "]")
                attributes.append(self.text[i + 1:close - 1].strip())
                i = close
            else:
                return attributes, i

    def parse_body(self, start: int, end: int, owner: TypeInfo | None) -> None:
        i = start
        while True:
            i = self.skip_ws(i, end)
            if i >= end:
                return
            declaration_start = i
            if self.masked[i] in ";}":
                i += 1
                continue
            if self.masked.startswith("using ", i) or self.masked[i] == "#":
                i = self.masked.find("\n", i)
                i = end if i < 0 else i
                continue
            attributes, i = self.read_attributes(i, end)
            i = self.skip_ws(i, end)
            if i >= end:
                return
            if owner is not None and owner.kind == "enum":
                stop = i
                while stop < end and self.masked[stop] not in ",}":
                    stop += 1
                name = self.text[i:stop].split("=")[0].strip()
                if name:
                    doc, section = self.doc_before(declaration_start)
                    owner.members.append(Member("value", name, name, owner.name, True, "public", doc,
                                                attributes, section, []))
                i = stop + 1
                continue
            header_end, terminator = self.header(i, end)
            header = " ".join(self.masked[i:header_end].split())
            original = " ".join(self.text[i:header_end].split())
            doc, section = self.doc_before(declaration_start)
            type_match = re.search(r"(?:^|\s)(class|struct|interface|enum|record(?:\s+struct|\s+class)?|delegate)\s", " " + header + " ")
            if type_match and "(" not in header[:max(type_match.start() - 1, 0)]:
                i = self.parse_type(header, i, header_end, terminator, end, owner, doc, attributes)
                continue
            # A member.
            if terminator == "{":
                body_end = self.match(header_end, end, "{", "}")
                after = self.skip_ws(body_end, end)
                if after < end and self.masked[after] == "=" and not self.masked.startswith("=>", after):
                    body_end = self.statement_end(after, end)
                accessors = self.masked[header_end:body_end]
                i = body_end
            elif terminator in ("=>", "="):
                accessors = ""
                i = self.statement_end(header_end, end)
            else:
                accessors = ""
                i = header_end + 1
            if owner is not None:
                member = self.member(header, original, terminator, accessors, owner, doc, attributes, section)
                if member is not None:
                    owner.members.append(member)

    def header(self, i: int, end: int) -> tuple[int, str]:
        """Where the declaration's header ends and what ends it: '{', ';', '=>' or '='."""
        depth = 0
        while i < end:
            c = self.masked[i]
            if c in "([":
                depth += 1
            elif c in ")]":
                depth -= 1
            elif depth == 0:
                if c == "{" or c == ";":
                    return i, c
                if c == "=" and self.masked.startswith("=>", i):
                    return i, "=>"
                if c == "=" and self.masked[i + 1] != "=" and self.masked[i - 1] not in "=!<>":
                    return i, "="
            i += 1
        return end, ";"

    def parse_type(self, header: str, i: int, header_end: int, terminator: str, end: int,
                   owner: TypeInfo | None, doc: dict[str, object], attributes: list[str]) -> int:
        words = header.split()
        modifiers = set()
        k = 0
        while k < len(words) and words[k] in MODIFIERS:
            modifiers.add(words[k])
            k += 1
        kind = words[k] if k < len(words) else "class"
        k += 1
        if kind == "record" and k < len(words) and words[k] in ("struct", "class"):
            kind = "record struct" if words[k] == "struct" else "record"
            k += 1
        rest = " ".join(words[k:])
        name_match = re.match(r"([A-Za-z_]\w*)", rest)
        name = name_match.group(1) if name_match else "?"
        bases = []
        colon = re.search(r"\)\s*:|^[^()]*?:", rest)
        if colon:
            bases = [part.strip().split("<")[0] for part in rest[colon.end():].split("where")[0].split(",")]
        full_name = f"{owner.full_name}.{name}" if owner else name
        info = TypeInfo(kind, name, full_name, self.file, modifiers, doc, attributes, [b for b in bases if b])
        visible = self.type_visible(info, owner)
        if kind == "delegate":
            return self.statement_end(i, end)
        if visible:
            self.types.append(info)
        # Primary constructor parameters of a record are public properties.
        if "record" in kind and "(" in rest:
            parameters = split_parameters(rest[rest.index("(") + 1:matching_paren(rest, rest.index("("))])
            param_docs = doc.get("params", {})
            for parameter_type, parameter_name, _ in parameters:
                summary = param_docs.get(parameter_name, "") if isinstance(param_docs, dict) else ""
                info.members.append(Member("property", parameter_name, f"{parameter_type} {parameter_name} {{ get; }}",
                                           parameter_type, False, "public", {"summary": summary}, [], "", []))
        if terminator == "{":
            body_end = self.match(header_end, end, "{", "}")
            self.parse_body(header_end + 1, body_end - 1, info if visible else _hidden(info))
            return body_end
        return self.statement_end(i, end)

    @staticmethod
    def type_visible(info: TypeInfo, owner: TypeInfo | None) -> bool:
        if owner is not None and (getattr(owner, "_hidden", False)):
            return False
        if "public" in info.modifiers:
            return True
        return owner is not None and "protected" in info.modifiers and "private" not in info.modifiers

    def member(self, header: str, original: str, terminator: str, accessors: str, owner: TypeInfo,
               doc: dict[str, object], attributes: list[str], section: str) -> Member | None:
        words = header.split()
        modifiers = set()
        k = 0
        while k < len(words) and words[k] in MODIFIERS:
            modifiers.add(words[k])
            k += 1
        interface = owner.kind == "interface"
        if "private" in modifiers or ("internal" in modifiers and "protected" not in modifiers):
            return None
        if "public" in modifiers or interface:
            access = "public"
        elif "protected" in modifiers:
            if "sealed" in owner.modifiers or owner.is_value:
                return None
            access = "protected"
        else:
            return None
        rest = " ".join(words[k:])
        is_static = "static" in modifiers or "const" in modifiers
        settable = False
        parameters: list[tuple[str, str, bool]] = []
        if " operator " in f" {rest} " or rest.startswith("operator"):
            operator = re.search(r"operator\s*([^\s(]+)", rest)
            name = "operator " + (operator.group(1) if operator else "?")
            kind = "operator"
            type_name = rest.split(" operator")[0].strip()
            parameters = split_parameters(rest[rest.index("(") + 1:matching_paren(rest, rest.index("("))]) if "(" in rest else []
        elif re.search(r"\bthis\s*\[", rest):
            kind = "indexer"
            name = "this[]"
            type_name = rest[:rest.index("this")].strip()
            inside = rest[rest.index("[") + 1:rest.rindex("]")]
            parameters = split_parameters(inside)
            settable = "set" in accessors
        elif "(" in rest and terminator != "=" or "(" in rest and re.match(r"[\w<>\[\]?,.\s]*\s[A-Za-z_]\w*\s*(<[^>]*>)?\s*\(", rest):
            before = rest[:rest.index("(")].strip()
            generic = ""
            if before.endswith(">"):
                depth = 0
                for k in range(len(before) - 1, -1, -1):
                    depth += {">": 1, "<": -1}.get(before[k], 0)
                    if depth == 0:
                        generic, before = before[k:], before[:k].rstrip()
                        break
            parts = before.rsplit(" ", 1)
            if len(parts) == 1:
                kind, type_name, name = "constructor", "", parts[0]
            else:
                kind, type_name, name = "method", parts[0], parts[1]
            if kind == "constructor" and name != owner.name:
                kind, type_name = "method", ""
            open_index = rest.index("(")
            close_index = matching_paren(rest, open_index)
            parameters = split_parameters(rest[open_index + 1:close_index])
            type_parameters = [p.strip() for p in generic[1:-1].split(",") if p.strip()]
        else:
            if "event" in modifiers:
                kind = "event"
            elif "const" in modifiers:
                kind = "const"
            elif terminator in ("{", "=>") and not (terminator == "=>" and "readonly" in modifiers):
                kind = "property"
            else:
                kind = "field"
            parts = rest.split()
            name = parts[-1] if parts else "?"
            type_name = " ".join(parts[:-1])
            if kind == "property":
                settable = bool(re.search(r"\bset\b", accessors)) and not re.search(r"\b(private|internal)\s+set\b", accessors)
                init_only = bool(re.search(r"\binit\b", accessors))
                if init_only and not settable:
                    settable = True
            elif kind == "field":
                settable = "readonly" not in modifiers
        signature = self.signature(modifiers, original, kind, accessors, settable)
        member = Member(kind, name, signature, type_name, is_static, access, doc, attributes, section, parameters,
                        settable, "virtual" in modifiers or "abstract" in modifiers)
        if kind == "method":
            member.type_parameters = type_parameters
            member.constraints = dict(re.findall(r"where\s+(\w+)\s*:\s*(.+?)(?=\s+where\s|$)", rest))
        return member

    @staticmethod
    def signature(modifiers: set[str], header: str, kind: str, accessors: str, settable: bool) -> str:
        words = [w for w in header.split() if w not in {"public", "protected", "internal", "sealed", "override",
                                                        "virtual", "abstract", "readonly", "unsafe", "new", "partial", "extern"}]
        text = " ".join(words)
        if kind in ("property", "indexer"):
            text += " { get; set; }" if settable else " { get; }"
        return text


def _hidden(info: TypeInfo) -> TypeInfo:
    hidden = dataclasses.replace(info)
    hidden._hidden = True  # type: ignore[attr-defined]
    return hidden


def matching_paren(text: str, index: int) -> int:
    depth = 0
    for k in range(index, len(text)):
        if text[k] == "(":
            depth += 1
        elif text[k] == ")":
            depth -= 1
            if depth == 0:
                return k
    return len(text)


def split_parameters(text: str) -> list[tuple[str, str, bool]]:
    """(type, name, optional) for each parameter; attributes such as [CallerMemberName] are dropped."""
    parameters = []
    depth = 0
    current = ""
    for c in text + ",":
        if c in "<([":
            depth += 1
        elif c in ">)]":
            depth -= 1
        if c == "," and depth == 0:
            optional = "=" in current
            part = re.sub(r"\[[^\]]*\]", "", current).split("=")[0].strip()
            current = ""
            if not part:
                continue
            words = [w for w in part.split() if w not in ("this", "params", "scoped")]
            if len(words) >= 2:
                parameters.append((" ".join(words[:-1]), words[-1], optional))
            continue
        current += c
    return parameters


# ─── XML documentation ──────────────────────────────────────────────────────

def doc_inline(text: str) -> str:
    text = re.sub(r"<see\s+cref=\"(?:[A-Z]:)?([^\"]+)\"\s*/>", lambda m: "`" + short_cref(m.group(1)) + "`", text)
    text = re.sub(r"<see\s+langword=\"([^\"]+)\"\s*/>", r"`\1`", text)
    text = re.sub(r"<(?:paramref|typeparamref)\s+name=\"([^\"]+)\"\s*/>", r"`\1`", text)
    text = re.sub(r"<c>(.*?)</c>", lambda m: "`" + html.unescape(m.group(1)) + "`", text, flags=re.S)
    text = re.sub(r"</?para\s*/?>", " ", text)
    text = re.sub(r"<[^>]+>", "", text)
    return " ".join(html.unescape(text).split())


def short_cref(cref: str) -> str:
    cref = cref.split("(")[0]
    parts = cref.split(".")
    return ".".join(parts[-2:]) if len(parts) > 1 and parts[-2][:1].isupper() else parts[-1]


def parse_doc(xml: str) -> dict[str, object]:
    if not xml.strip():
        return {}
    result: dict[str, object] = {}
    for tag in ("summary", "remarks", "returns"):
        match = re.search(rf"<{tag}>(.*?)</{tag}>", xml, re.S)
        if match:
            result[tag] = doc_inline(match.group(1))
    params = {m.group(1): doc_inline(m.group(2)) for m in re.finditer(r"<param\s+name=\"([^\"]+)\">(.*?)</param>", xml, re.S)}
    if params:
        result["params"] = params
    example = re.search(r"<code>(.*?)</code>", xml, re.S)
    if example:
        result["example"] = dedent(html.unescape(example.group(1)))
    code = [html.unescape(m.group(1)).strip() for m in re.finditer(r"<c>(.*?)</c>", xml, re.S)]
    if code:
        result["code"] = code
    if "summary" not in result and "<" not in xml:
        result["summary"] = " ".join(xml.split())
    return result


def dedent(code: str) -> str:
    lines = [line.rstrip() for line in code.strip("\n").splitlines()]
    while lines and not lines[0].strip():
        lines.pop(0)
    indent = min((len(line) - len(line.lstrip()) for line in lines if line.strip()), default=0)
    return "\n".join(line[indent:] for line in lines).strip()
