# SPDX-License-Identifier: MPL-2.0
"""Scripts may write `string?` without the editor flagging it."""

from __future__ import annotations

import tempfile
from pathlib import Path

from .test_language_service import _request, _run


def test_question_mark_types_raise_no_nullable_context_note() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-nullable-") as temporary:
        root = Path(temporary).resolve()
        document = root / "Pickup.cs"
        source = ("namespace Sample;\n"
                  "public sealed class Pickup {\n"
                  "\tpublic string? Label;\n"
                  "\tpublic int Count(string? name) => name?.Length ?? 0;\n}\n")
        identity = {"documentId": "pickup", "documentVersion": 1}
        responses, stderr, code = _run([
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(document), "text": source}),
            _request(4, "diagnostics", root, **identity, payload={}),
            _request(5, "project/close", root),
            _request(6, "shutdown", root),
        ])
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses
                 if item["messageType"] != "notification"}
        diagnostics = by_id[4]["payload"]
        assert isinstance(diagnostics, list)
        assert not any("CS8632" in str(item) for item in diagnostics), diagnostics
