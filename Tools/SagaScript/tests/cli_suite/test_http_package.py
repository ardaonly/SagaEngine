# SPDX-License-Identifier: MPL-2.0
"""Compile WebProbe and run it against an offline loopback server."""
from __future__ import annotations

import json
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from .support.environment import PROJECT, run_cli
from .support.worker import prepare_worker_request
from .test_language_service import _package_snapshot, _request, _run, _sha256_text
from .test_package_code import add_code_package, fresh_project, run_worker
from .test_save_package import build_player


class Service(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, status, body=b"", **headers):
        self.send_response(status)
        for key, value in headers.items():
            self.send_header(key, value)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_HEAD(self):
        self.send_response(200)
        self.send_header("Content-Length", "10000000")
        self.end_headers()

    def do_GET(self):
        if self.path == "/slow":
            self.connection.settimeout(7)
            self.connection.recv(1)  # The client closes the connection on timeout or cancel.
        elif self.path == "/query?existing=1&page=2&name=%C4%B0pek%20%26%20%2B":
            assert self.headers["Accept"] == "application/json"
            assert self.headers["Authorization"] == "Bearer sample"
            assert self.headers["X-Game-Key"] == "example"
            self.reply(200, b'{"rank":3}', **{"X-Result": "ok"})
        elif self.path in ("/cache", "/private", "/expired", "/retry", "/retry-delay"):
            visits = self.server.visits
            visits[self.path] = count = visits.get(self.path, 0) + 1
            policy = {"/private": "no-store", "/expired": "max-age=0"}.get(self.path, "max-age=300")
            retry = self.path.startswith("/retry") and count < 3
            self.reply(503 if retry else 200, str(count).encode(), **{"Cache-Control": policy})
        elif self.path == "/later":
            self.reply(429, **{"Retry-After": "30"})
        elif self.path == "/range":
            self.reply(206, b"part", **{"Content-Range": "bytes 0-3/10"})
        elif self.path == "/download":
            self.reply(200, bytes(range(256)) * 5000)
        elif self.path in ("/partial", "/incomplete"):
            self.send_response(200)
            self.send_header("Content-Length", "100000")
            self.end_headers()
            self.wfile.write(b"x" * 50000)
            if self.path == "/partial":
                self.connection.settimeout(7)
                self.connection.recv(1)
        elif self.path == "/chunked":
            self.send_response(200)
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            self.wfile.write(b"3\r\nabc\r\n3\r\ndef\r\n0\r\n\r\n")
        elif self.path == "/too-big":
            self.send_response(200)
            self.send_header("Content-Length", "67108865")
            self.end_headers()
        elif self.path == "/missing":
            self.reply(404, b"missing")
        elif self.path == "/redirect":
            self.reply(302, Location="/bytes")
        elif self.path == "/large":
            self.send_response(200)
            self.send_header("Content-Length", "1048577")
            self.end_headers()
        elif self.path == "/bytes":
            self.reply(200, bytes([0, 255, 1]))
        else:
            self.reply(400)

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        if self.path == "/echo" and self.headers.get_content_type() == "application/json":
            self.reply(201, body, **{"X-Reply": "echo"})
        elif self.path == "/upload":
            good = self.headers.get_content_type() == "application/octet-stream" and body == bytes(range(256)) * 5000
            self.reply(201 if good else 400, b"received")
        elif self.path == "/score":
            self.reply(503, b"unavailable")
        elif self.path == "/text":
            self.reply(200, body)
        elif self.path == "/patch":
            self.reply(200, b"PATCH " + self.headers["X-Game"].encode() + b" " + body)
        elif self.path == "/put":
            self.reply(200, b"PUT " + body)
        else:
            self.reply(400)

    do_PATCH = do_PUT = do_POST

    def do_DELETE(self):
        self.reply(204)


def enable(project: Path, *packages: str, advanced: bool = False) -> None:
    manifest = project / "StarterArena.sagaproj"
    data = json.loads(manifest.read_bytes())
    for name in packages:
        modules = [name + ".highlevel"]
        if name == "http" and advanced:
            modules.append("http.lowlevel")
        data["dependencies"].append({"packageId": "com.saga." + name, "modules": modules,
                                     "version": data["dependencies"][0]["version"]})
    manifest.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")


def test_http_runtime():
    with tempfile.TemporaryDirectory() as tmp, ThreadingHTTPServer(("127.0.0.1", 0), Service) as server:
        root = Path(tmp)
        project = fresh_project(root)
        enable(project, "http", "json", "save", advanced=True)
        server.visits = {}
        for fixture in (PROJECT.parent / "tests/fixtures/http").glob("*.cs"):
            source = fixture.read_text(encoding="utf-8").replace(":PORT/", f":{server.server_port}/")
            (project / "Scripts" / fixture.name).write_text(source, encoding="utf-8")
        request, result, progress, _ = prepare_worker_request(root / "work", project, root / "output", "web")
        process = run_cli("worker", "--request", str(request), "--result", str(result),
                          "--progress", str(progress))
        assert process.returncode == 0, json.loads(result.read_bytes())["diagnostics"]
        play = build_player(root)
        worker = threading.Thread(target=server.serve_forever, daemon=True)
        worker.start()
        try:
            play("WebProbe", "--tick", "--destroy", "CheckClosed", "AdvancedWeb")
            folder, = (root / "SagaEngine/Saves").glob("*/solo/files")
            assert not list(folder.glob("*.tmp"))
        finally:
            server.shutdown()
            worker.join()


def test_http_visibility():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = fresh_project(root)
        source = project / "Scripts/Web.cs"
        probe = """using SagaEngine.Scripting;
public sealed class Web : SagaBehavior
{
    public override void OnStart() { Http.Get("https://example.com/"); }
}
"""
        source.write_text(probe, encoding="utf-8")
        status, report = run_worker(root, project, "off")
        assert status == 1 and any("http.highlevel" in d["message"] for d in report["diagnostics"])
        enable(project, "http")
        status, report = run_worker(root, project, "plain")
        assert status == 0, report["diagnostics"]
        source.write_text(probe.replace('com/");', 'com/").ReadJson();'), encoding="utf-8")
        status, report = run_worker(root, project, "no-json")
        assert status == 1 and any("json.highlevel" in d["message"] for d in report["diagnostics"])

        source.write_text(probe.replace('Http.Get(', 'Http.Create(').replace('com/");', 'com/").Get();'), encoding="utf-8")
        status, report = run_worker(root, project, "no-builder")
        assert status == 1 and any("http.lowlevel" in d["message"] for d in report["diagnostics"])
        source.write_text(probe.replace('Http.Get(', 'Http.Download(').replace('com/");', 'com/", "map.json");'), encoding="utf-8")
        status, report = run_worker(root, project, "no-save")
        assert status == 1 and any("save.highlevel" in d["message"] for d in report["diagnostics"]), report["diagnostics"]


def test_http_package_permissions():
    talk = """namespace Dialog;
public sealed class Online : SagaEngine.Scripting.SagaBehavior
{
    public override void OnStart() { Http.Get("https://example.com/"); }
}
"""
    for allowed in (False, True):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            project = fresh_project(root)
            enable(project, "http")
            add_code_package(project, talk=talk, permissions=["network"] if allowed else [])
            status, report = run_worker(root, project, "permission")
            if allowed:
                assert status == 0, report["diagnostics"]
            else:
                assert status == 1 and any(d["code"] == "Script.PackageCode.PermissionRequired" and
                    "network" in d["message"] for d in report["diagnostics"]), report["diagnostics"]

    transfer = talk.replace('Http.Get(', 'Http.Create(').replace('com/");', 'com/").Upload("player.json");')
    for allowed in (False, True):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            project = fresh_project(root)
            enable(project, "http", "save", advanced=True)
            add_code_package(project, talk=transfer, permissions=["network", "files"] if allowed else ["network"])
            status, report = run_worker(root, project, "transfer")
            if allowed:
                assert status == 0, report["diagnostics"]
            else:
                assert status == 1 and any(d["code"] == "Script.PackageCode.PermissionRequired" and
                    "files" in d["message"] for d in report["diagnostics"]), report["diagnostics"]


def test_http_blocks():
    for json_enabled, save_enabled in ((False, False), (True, False), (False, True), (True, True)):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            extra = {"com.saga.http": ["http.highlevel"]}
            if json_enabled:
                extra["com.saga.json"] = ["json.highlevel"]
            if save_enabled:
                extra["com.saga.save"] = ["save.highlevel"]
            payload, _ = _package_snapshot(root, extra_modules=extra)
            source = """using SagaEngine.Scripting;
public sealed class Web : SagaBehavior
{
    public override void OnStart()
    {
        Http.Get("https://example.com/");
        Http.Get("news", "https://example.com/news");
    }
    public override void OnUpdate(float dt)
    {
        if (Http.Finished())
        {
            Http.ShowReply();
        }
        if (Http.Finished("news"))
        {
            Http.ShowReply("news");
        }
    }
}
"""
            identity = {"documentId": "web", "documentVersion": 1}
            exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
            responses, stderr, code = _run([
                _request(1, "initialize", root),
                _request(2, "project/open", root, payload=payload),
                _request(3, "document/open", root, **identity,
                         payload={"path": str(root / "Web.cs"), "text": source}),
                _request(4, "blocks/projection", root, **identity, payload=exact),
                _request(5, "shutdown", root)])
            assert code == 0, stderr
            projection, = (r["payload"] for r in responses if r.get("requestId") == 4)
            assert not projection["libraryDiagnostics"], projection["libraryDiagnostics"]
            palette = {item["templateId"].split(".ScriptHttp.")[1]: item for item in projection["palette"]
                       if ".ScriptHttp." in item["templateId"]}
            assert palette["Finished"]["container"] and palette["Get(System.String)"]["category"] == "Game"
            assert palette["Post(System.String,System.String)"]["code"] == "Http.Post({1}, {0});"
            assert palette["Post(System.String,System.String,System.String)"]["code"] == "Http.Post({2}, {1}, {0});"
            for method in ("PostJson", "LoadJson"):
                assert any(key.startswith(method + "(") for key in palette) == json_enabled, palette.keys()
            for method in ("Upload", "Download"):
                assert any(key.startswith(method + "(") for key in palette) == save_enabled, palette.keys()
            if json_enabled:
                assert palette["PostJson(System.String,SagaEngine.Scripting.ScriptJson)"]["code"] == "Http.PostJson({1}, {0});"
            if save_enabled:
                assert palette["Download(System.String,System.String,SagaEngine.Scripting.ScriptSave)"]["code"] == "Http.Download({0}, {1});"
            events = projection["behaviors"][0]["events"]
            assert [b["templateId"] for event in events for b in event["blocks"]] == [
                palette[key]["templateId"] for key in ("Get(System.String)", "Get(System.String,System.String)",
                                                        "Finished", "Finished(System.String)")]


TESTS = (test_http_runtime, test_http_visibility, test_http_package_permissions, test_http_blocks)
