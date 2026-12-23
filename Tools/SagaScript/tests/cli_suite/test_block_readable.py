# SPDX-License-Identifier: MPL-2.0
"""High blocks read as sentences a child can follow. Every block a creator
sees at the High level says what it does in words: no C# punctuation, no
names joined in camelCase, and no row of bare number boxes such as x y z
without a word saying which way each one goes. Low keeps the C# itself."""

from __future__ import annotations

import re
import tempfile
from pathlib import Path

from .test_language_service import _package_snapshot, _request, _run, _sha256_text


SOURCE = (
    "using SagaEngine.Scripting;\n"
    "public sealed class Lab : SagaBehavior\n"
    "{\n"
    "    public override void OnUpdate(float deltaTime)\n"
    "    {\n"
    "        Self.Move(0, 1, 0);\n"
    "        Self.Rotate(0, 90, 0);\n"
    "        var speed = 2;\n"
    "        Self.Say(\"Hello!\");\n"
    "        Self.Say(\"Bye\", 2);\n"
    "    }\n"
    "}\n"
)

CODE_MARKS = re.compile(r"[.();=_{}\[\]<>]|[a-z][A-Z]")
NUMBERS = {"Number", "Rate"}


def _projection() -> dict:
    with tempfile.TemporaryDirectory(prefix="sagascript-readable-") as temporary:
        root = Path(temporary).resolve()
        payload, _ = _package_snapshot(root)
        identity = {"documentId": "lab", "documentVersion": 1}
        exact = {"sourceText": SOURCE, "sourceHash": _sha256_text(SOURCE)}
        responses, stderr, code = _run([
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=payload),
            _request(3, "document/open", root, **identity, payload={"path": str(root / "Lab.cs"), "text": SOURCE}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
            _request(5, "shutdown", root),
        ])
        assert code == 0, stderr
        return next(item for item in responses if item.get("requestId") == 4)["payload"]


def _problems(words: list[dict], slots: list[dict]) -> list[str]:
    problems = []
    previous_number = False
    for token in words:
        if token["t"] == "slot":
            kind = slots[token["slot"]]["kind"] if token["slot"] < len(slots) else ""
            if kind in NUMBERS and previous_number:
                problems.append("two number boxes with no word between them")
            previous_number = kind in NUMBERS
            continue
        previous_number = False
        if token["t"] in ("w", "kw", "choice") and CODE_MARKS.search(token["x"]):
            problems.append(f"code in the words: {token['x']!r}")
    return problems


def test_high_blocks_read_as_sentences() -> None:
    projection = _projection()
    unreadable = {}
    for entry in projection["palette"]:
        if entry.get("level", "High").lower() == "low" or entry.get("hidden"):
            continue
        problems = _problems(entry["words"], entry.get("slots", []))
        if problems:
            unreadable[entry["templateId"]] = problems
    assert not unreadable, unreadable

    blocks = projection["behaviors"][0]["events"][0]["blocks"]
    assert [item["x"] for item in blocks[0]["words"]] == ["move right", "0", "up", "1", "back", "0", "meters", "once"]
    assert [item["x"] for item in blocks[1]["words"]] == ["tip", "0", "turn", "90", "roll", "0", "degrees", "once"]
    assert [item["x"] for item in blocks[2]["words"]] == ["make", "speed", "start at", "2"]
    # The C# face is unchanged.
    assert blocks[0]["code"] == "Self.Move(0, 1, 0);"


def test_say_shows_a_bubble_and_the_log_is_for_low() -> None:
    projection = _projection()
    palette = {entry["templateId"]: entry for entry in projection["palette"]}
    assert palette["looks.say"].get("level", "High") == "High"
    assert palette["looks.say-for"].get("level", "High") == "High"
    assert palette["game.say"]["level"].lower() == "low"
    blocks = projection["behaviors"][0]["events"][0]["blocks"]
    assert blocks[3]["templateId"] == "looks.say"
    assert blocks[4]["templateId"] == "looks.say-for"
    words = [item["x"] for item in blocks[4]["words"]]
    assert words[0] == "say" and words[-2:] == ["2", "seconds"], words
