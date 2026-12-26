# SPDX-License-Identifier: MPL-2.0
"""Game numbers, the values every behavior and every player shares. The
blocks list the names a behavior uses, and a new one is made by setting it
when the game starts, in the Game object's rules."""

from __future__ import annotations

import tempfile
from pathlib import Path

from .test_block_game import GAME_STUBS
from .test_language_service import _request, _run, _sha256_text


STUBS = GAME_STUBS + "public sealed class ServerAttribute : System.Attribute { }\n"

RULES = (
    "[Server]\n"
    "public sealed class GameRules : SagaBehavior\n"
    "{\n"
    "}\n"
)

COIN = (
    "public sealed class Coin : SagaBehavior\n"
    "{\n"
    "    public override void OnUpdate(float deltaTime)\n"
    "    {\n"
    "        if (Shared.AtLeast(\"laps\", 3))\n"
    "        {\n"
    "            Shared.Change(\"score\", 1);\n"
    "        }\n"
    "        Shared.Set(\"laps\", 0);\n"
    "    }\n"
    "}\n"
)


def _plan(source: str, operations: dict[int, dict]) -> tuple[dict, dict]:
    with tempfile.TemporaryDirectory(prefix="sagascript-numbers-") as temporary:
        root = Path(temporary).resolve()
        text = source + STUBS
        identity = {"documentId": "game", "documentVersion": 1}
        exact = {"sourceText": text, "sourceHash": _sha256_text(text)}
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, **identity, payload={"path": str(root / "Game.cs"), "text": text}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
        ]
        for request_id, operation in operations.items():
            messages.append(_request(request_id, "blocks/plan", root, **identity,
                                     payload={**exact, "operation": operation}))
        messages.append(_request(90, "shutdown", root))
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses}
        return by_id[4]["payload"], by_id


def test_a_behavior_lists_the_game_numbers_it_uses() -> None:
    projection, _ = _plan(COIN, {})
    [coin] = projection["behaviors"]
    assert coin["gameNumbers"] == ["laps", "score"]


def test_a_new_game_number_starts_in_the_rules_when_the_game_starts() -> None:
    _, by_id = _plan(RULES, {
        10: {"kind": "addGameNumber", "typeName": "GameRules", "name": "score", "value": "0"},
    })
    payload = by_id[10]["payload"]
    assert payload["accepted"] is True, payload["diagnostics"]
    made = payload["candidateText"].removesuffix(STUBS)
    assert "public override void OnStart()" in made
    assert "Shared.Set(\"score\", 0);" in made
    assert made.index("OnStart") < made.index("Shared.Set")

    # The same name twice is refused, and the first one stays.
    _, again = _plan(made, {
        11: {"kind": "addGameNumber", "typeName": "GameRules", "name": "score", "value": "5"},
        12: {"kind": "addGameNumber", "typeName": "GameRules", "name": "laps", "value": "3"},
    })
    assert again[11]["messageType"] == "error"
    both = again[12]["payload"]["candidateText"].removesuffix(STUBS)
    assert both.index("\"score\", 0") < both.index("\"laps\", 3")
