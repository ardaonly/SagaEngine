#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Exports a sample game the way a creator would, then plays it headless.

This answers "does what the player gets actually run?". It:

  1. copies the sample to a fresh folder (generated state is never reused),
  2. selects its package generation with the staged packager,
  3. exports it with SagaStandaloneBuild, exactly as the editor's Export does,
  4. starts the exported game from its own folder, headless, and
     a. runs the scripted interaction smoke (fixed frame count), then
     b. lets it play freely, asks it to stop the way the editor does, and
        checks that it stops cleanly after at least --min-frames frames,
     With --multiplayer, a. is instead a real match on this machine: one
     server and two players over UDP, where each player must be let in and
     given a character, and all three must stop cleanly,
  5. checks startup time and peak memory against budgets.

Every step's numbers go to --report as JSON. Exit code 0 means no check failed.
A game that runs but goes over its startup or memory budget gets a warning,
because a busy machine is enough to cause one. Standard library only; works on Windows and Linux.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import uuid
from dataclasses import dataclass, field
from pathlib import Path

from windows_libraries import missing_libraries, system_folder


@dataclass
class Check:
    name: str
    passed: bool
    detail: str
    warning: bool = False  # passed, but worth a look


@dataclass
class Report:
    sample: str
    checks: list[Check] = field(default_factory=list)
    metrics: dict = field(default_factory=dict)

    def check(self, name: str, passed: bool, detail: str) -> bool:
        self.checks.append(Check(name, bool(passed), detail))
        print(f"[{'PASS' if passed else 'FAIL'}] {name}: {detail}", flush=True)
        return bool(passed)

    def budget(self, name: str, within: bool, detail: str) -> None:
        """A limit on how fast or small, not on whether the game works."""
        if within:
            self.check(name, True, detail)
            return
        self.checks.append(Check(name, True, detail, warning=True))
        print(f"[WARN] {name}: {detail}", flush=True)
        if os.environ.get("GITHUB_ACTIONS") == "true":
            print(f"::warning title={self.sample}::{name}: {detail}", flush=True)

    @property
    def passed(self) -> bool:
        return bool(self.checks) and all(c.passed for c in self.checks)

    def to_json(self) -> dict:
        return {"schemaVersion": 1, "sample": self.sample, "passed": self.passed,
                "metrics": self.metrics,
                "checks": [{"name": c.name, "passed": c.passed, "warning": c.warning,
                            "detail": c.detail} for c in self.checks]}


def run_tool(args: list[str], timeout: float, cwd: Path | None = None) -> subprocess.CompletedProcess:
    print("$ " + " ".join(str(a) for a in args), flush=True)
    return subprocess.run([str(a) for a in args], cwd=cwd, capture_output=True, text=True,
                          errors="replace", timeout=timeout)


def tail(text: str, lines: int = 25) -> str:
    """The last lines, and the first few: a tool that prints its usage after
    an error would otherwise push the error itself out."""
    rows = text.strip().splitlines()
    if len(rows) <= lines + 5:
        return "\n".join(rows)
    return "\n".join([*rows[:5], "...", *rows[-lines:]])


def make_work_folder(parent: Path | None) -> Path:
    """A new scratch folder with a short path.

    Windows limits most tools to 260 characters, and an export nests about 190
    below its project. GitHub's own temp folder is much shorter than the
    user's, so it is used when there is one.
    """
    base = parent or os.environ.get("RUNNER_TEMP")
    return Path(tempfile.mkdtemp(prefix="s", dir=base))


def copy_sample(sample: Path, destination: Path) -> None:
    shutil.copytree(sample, destination,
                    ignore=shutil.ignore_patterns("Build", ".saga", "bin", "obj"))


def select_packages(report: Report, args: argparse.Namespace, project_file: Path) -> bool:
    """A refresh can select a generation, but must leave the sample lock intact."""
    project = project_file.parent
    lock = project / "SagaPackage.lock"
    try:
        before = lock.read_bytes()
    except OSError as error:
        return report.check("packages", False, f"Cannot read SagaPackage.lock before refresh: {error}")

    refreshed = run_tool([args.dotnet, args.packager, "generation-refresh", "--project", project_file,
                          "--engine-root", args.engine_root, "--lock", lock,
                          "--generated-out", project / "Build/Packages",
                          "--runtime-bridge", args.runtime_bridge,
                          "--out", project / "Build/TestSetup/package-generation.json"], timeout=300)
    if refreshed.returncode != 0:
        detail = tail(refreshed.stdout + refreshed.stderr)
        return report.check("packages", False, detail or f"generation-refresh exited {refreshed.returncode}")
    try:
        after = lock.read_bytes()
    except OSError as error:
        return report.check("packages", False, f"Cannot read SagaPackage.lock after refresh: {error}")
    if before != after:
        return report.check("packages", False, "generation-refresh changed the tracked SagaPackage.lock")
    try:
        packages = json.loads(after)
        if packages["schemaVersion"] != 2 or any(
                "resolvedAssemblyHash" in artifact
                for package in packages["packages"] for artifact in package["artifacts"]):
            return report.check("packages", False, "Expected a v2 lock without per-build assembly hashes")
        output = project / "Build/Packages"
        current = json.loads((output / "manifests/current.json").read_bytes())
        generation = (output / current["generationManifestPath"]).parent
        reference, = json.loads((generation / "csharp_references_v1.json").read_bytes())["references"]
        expected = args.runtime_bridge.read_bytes()
        if (reference["resolvedAssemblyHash"] != "sha256:" + hashlib.sha256(expected).hexdigest() or
                (generation / reference["resolvedAssemblyLogicalPath"]).read_bytes() != expected):
            return report.check("packages", False, "Selected RuntimeBridge differs from the shipped assembly")
    except (KeyError, OSError, TypeError, ValueError) as error:
        return report.check("packages", False, f"Invalid package generation: {error}")
    return report.check("packages", True, "v2 lock unchanged and shipped RuntimeBridge verified")


def game_data(output: Path) -> Path:
    return output / "Data" if (output / "Data").is_dir() else output


def unix_launcher(output: Path) -> Path | None:
    entries = list(output.iterdir())
    executables = [p for p in entries if p.is_file() and os.access(p, os.X_OK)]
    if len(entries) != 2 or len(executables) != 1 or not (output / "Data").is_dir():
        return None
    return executables[0]


def windows_launcher(output: Path) -> Path | None:
    """A player should find only one GUI executable and Data at the top."""
    entries = list(output.iterdir())
    executables = [p for p in entries if p.is_file() and p.suffix.lower() == ".exe"]
    if len(entries) != 2 or len(executables) != 1 or not (output / "Data").is_dir():
        return None
    image = executables[0].read_bytes()
    if len(image) < 64 or image[:2] != b"MZ":
        return None
    pe = int.from_bytes(image[60:64], "little")
    # Subsystem is at offset 68 in both PE32 and PE32+ optional headers.
    if image[pe:pe + 4] != b"PE\0\0" or image[pe + 92:pe + 94] != b"\x02\x00":
        return None
    return executables[0]


def windows_version_fields(executable: Path) -> dict[str, str]:
    """Read the same version resource that Explorer displays."""
    import ctypes
    from ctypes import wintypes

    api = ctypes.WinDLL("version")
    path = str(executable)
    length = api.GetFileVersionInfoSizeW(path, None)
    if not 0 < length <= 1024 * 1024:
        return {}
    data = ctypes.create_string_buffer(length)
    if not api.GetFileVersionInfoW(path, 0, length, data):
        return {}
    translation = ctypes.c_void_p()
    size = wintypes.UINT()
    if not api.VerQueryValueW(data, r"\VarFileInfo\Translation", ctypes.byref(translation),
                              ctypes.byref(size)) or size.value < 4:
        return {}
    locale = ctypes.string_at(translation, 4)
    table = f"{int.from_bytes(locale[:2], 'little'):04X}{int.from_bytes(locale[2:], 'little'):04X}"
    fields = {}
    for field in ("ProductName", "FileDescription", "ProductVersion", "FileVersion",
                  "OriginalFilename", "CompanyName"):
        value = ctypes.c_void_p()
        count = wintypes.UINT()
        key = f"\\StringFileInfo\\{table}\\{field}"
        if api.VerQueryValueW(data, key, ctypes.byref(value), ctypes.byref(count)) and count.value:
            fields[field] = ctypes.wstring_at(value, count.value - 1)
    return fields


def load_launch(output: Path) -> tuple[list[str], dict, Path]:
    """The command, environment and envelope the export records for itself."""
    data = game_data(output)
    run = json.loads((data / "StandaloneRun.saga.json").read_text(encoding="utf-8"))
    arguments = list(run["arguments"])
    envelope_path = data / arguments[1]
    arguments[1] = str(envelope_path)
    envelope = json.loads(envelope_path.read_text(encoding="utf-8"))
    return [str(data / run["executable"]), *arguments], envelope, envelope_path.parent


def resolve(envelope_dir: Path, value: str) -> Path:
    path = Path(value)
    return path if path.is_absolute() else (envelope_dir / path)


def verify_content_pack(file: Path, index_hash: str, names: set[str]) -> bool:
    """Read the on-disk format independently of the C++ writer and loader."""
    with file.open("rb") as stream:
        header = stream.read(16)
        count = int.from_bytes(header[8:], "little")
        if header[:8] != b"GCPACK01" or not 0 < count <= 262144 or count != len(names):
            return False
        records = stream.read(count * 72)
        if len(records) != count * 72 or "sha256:" + hashlib.sha256(header + records).hexdigest() != index_hash:
            return False
        for i, name in enumerate(sorted(names)):
            record = records[i * 72:(i + 1) * 72]
            remaining = int.from_bytes(record[64:], "little")
            if not 0 < remaining <= 512 * 1024 * 1024:
                return False
            digest = hashlib.sha256()
            while remaining:
                chunk = stream.read(min(remaining, 1024 * 1024))
                if not chunk:
                    return False
                digest.update(chunk)
                remaining -= len(chunk)
            if digest.hexdigest().encode() != record[:64] or name != digest.hexdigest() + ".json":
                return False
        return stream.read(1) == b""


def check_content(report: Report, data: Path, envelope: dict, envelope_dir: Path) -> bool:
    file = data / "Project/Content.pak"
    try:
        run = json.loads((data / "StandaloneRun.saga.json").read_bytes())
        packed = run["exportMode"] == "Release"
        objects = (resolve(envelope_dir, envelope["workingDirectory"]) / "Content/objects").resolve()
        paths = {k: resolve(envelope_dir, v).resolve() for k, v in envelope["artifacts"].items()}
        names = {p.name for p in paths.values() if p.parent == objects}
        valid = (run["packContent"] is packed and bool(names)
                 and not (envelope_dir / "content-result.json").exists())
        if packed:
            valid = (valid and not objects.exists() and "content.current" not in paths
                     and verify_content_pack(file, envelope["contentIndexHash"], names))
        else:
            valid = (valid and not file.exists() and "contentIndexHash" not in envelope
                     and paths["content.current"].is_file()
                     and all((objects / name).is_file() for name in names))
        report.metrics.update(contentObjects=len(names), packBytes=file.stat().st_size if packed else 0)
        return report.check("game content", valid, f"{len(names)} objects, packed={packed}")
    except (KeyError, ValueError, OSError) as error:
        return report.check("game content", False, str(error))


def check_export_profile(report: Report, data: Path, envelope: dict, envelope_dir: Path,
                         expected: str | None) -> bool:
    run = json.loads((data / "StandaloneRun.saga.json").read_bytes())
    mode, backend = run.get("exportMode"), run.get("scriptBackend")
    report.metrics.update(exportMode=mode, scriptBackend=backend)
    if not report.check("export profile", mode in ("Release", "Development")
                        and (expected is None or mode == expected),
                        f"{mode} ({backend}), requested {expected or 'project default'}"):
        return False
    project = data / "Project"
    info = project / "Diagnostics/build.json"
    if mode == "Release":
        return report.check("release files", backend in ("Managed", "NativeAOT")
                            and not info.exists() and not any(project.rglob("*.pdb")),
                            "Release must omit project debug symbols and development diagnostics")
    try:
        debug = json.loads(info.read_bytes())
        dll = resolve(envelope_dir, envelope["artifacts"]["scripts.assembly"]).resolve()
        pdb = dll.with_suffix(".pdb")
        result = resolve(envelope_dir, envelope["resultPath"]).resolve()
        if not pdb.resolve().is_relative_to(project.resolve()) or not dll.is_relative_to(project.resolve()):
            return report.check("development paths", False, "game code outside Project")
        symbols = pdb.read_bytes()
        valid = (backend == "Managed" and (data / "runtime/dotnet").is_dir()
                 and debug["exportMode"] == mode and symbols.startswith(b"BSJB")
                 and not Path(debug["symbols"]).is_absolute()
                 and (info.parent / debug["symbols"]).resolve() == pdb
                 and debug["symbolsHash"] == "sha256:" + hashlib.sha256(symbols).hexdigest()
                 and debug["scriptAssemblyHash"] == "sha256:" + hashlib.sha256(dll.read_bytes()).hexdigest()
                 and result == (info.parent / "runtime-result-v1.json").resolve())
    except (OSError, ValueError, KeyError, TypeError) as error:
        return report.check("development files", False, str(error))
    return report.check("development files", valid, "private .NET, matching C# symbols and diagnostics")


def child_environment(envelope: dict) -> dict:
    env = {key: value for key, value in os.environ.items()
           if key.upper() in {"PATH", "SYSTEMROOT", "WINDIR", "TEMP", "TMP", "HOME", "USERPROFILE",
                              "LANG", "LC_ALL", "DISPLAY", "WAYLAND_DISPLAY", "XDG_RUNTIME_DIR",
                              "LD_LIBRARY_PATH", "QT_QPA_PLATFORM", "ASAN_OPTIONS", "UBSAN_OPTIONS",
                              "TSAN_OPTIONS"}}
    # The export must carry its own .NET; never let the machine's leak in.
    env.pop("DOTNET_ROOT", None)
    for key, value in (envelope.get("environment") or {}).items():
        if isinstance(value, str):
            env[key] = value
    return env


def linux_peak_mb(pid: int) -> float | None:
    """VmHWM (peak resident set) of a running Linux process, in MiB."""
    try:
        for line in Path(f"/proc/{pid}/status").read_text().splitlines():
            if line.startswith("VmHWM:"):
                return int(line.split()[1]) / 1024
    except (OSError, ValueError, IndexError):
        pass
    return None


def windows_peak_mb(process: subprocess.Popen) -> float | None:
    """Peak working set of a finished Windows child, in MiB."""
    if sys.platform == "win32":
        import ctypes
        from ctypes import wintypes

        class Counters(ctypes.Structure):
            _fields_ = [("cb", wintypes.DWORD), ("PageFaultCount", wintypes.DWORD),
                        ("PeakWorkingSetSize", ctypes.c_size_t), ("WorkingSetSize", ctypes.c_size_t),
                        ("QuotaPeakPagedPoolUsage", ctypes.c_size_t), ("QuotaPagedPoolUsage", ctypes.c_size_t),
                        ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
                        ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
                        ("PagefileUsage", ctypes.c_size_t), ("PeakPagefileUsage", ctypes.c_size_t)]
        counters = Counters()
        counters.cb = ctypes.sizeof(Counters)
        handle = wintypes.HANDLE(int(process._handle))  # type: ignore[attr-defined]
        psapi = ctypes.WinDLL("psapi")
        if psapi.GetProcessMemoryInfo(handle, ctypes.byref(counters), counters.cb):
            return counters.PeakWorkingSetSize / (1024 * 1024)
    return None


def play(command: list[str], extra: list[str], envelope: dict, envelope_dir: Path,
         working_dir: Path, stop_after: float | None, timeout: float) -> dict:
    """Runs the exported game once. Returns timings, memory and its result file."""
    result_path = resolve(envelope_dir, envelope["resultPath"])
    ready_path = resolve(envelope_dir, envelope["startupReadyPath"])
    stop_path = resolve(envelope_dir, envelope["stopPath"])
    for stale in (result_path, ready_path, stop_path):
        stale.unlink(missing_ok=True)

    started = time.monotonic()
    wall_started = time.time()

    def startup_seconds() -> float | None:
        # The ready file's own timestamp, so a game that starts and finishes
        # between two polls still gets a startup time.
        try:
            return max(0.0, ready_path.stat().st_mtime - wall_started)
        except OSError:
            return None

    process = subprocess.Popen([*command, *extra], cwd=working_dir, env=child_environment(envelope),
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                               errors="replace")
    startup = None
    stop_requested = False
    linux_peak = None
    try:
        while process.poll() is None:
            now = time.monotonic() - started
            if sys.platform.startswith("linux"):
                sample = linux_peak_mb(process.pid)
                if sample is not None:
                    linux_peak = max(linux_peak or 0.0, sample)
            if startup is None:
                startup = startup_seconds()
            if stop_after is not None and startup is not None and not stop_requested \
                    and now - startup >= stop_after:
                stop_path.write_text(json.dumps({"operation": "Stop", "schemaVersion": 1,
                                                 "playSessionId": envelope.get("playSessionId", "")}),
                                     encoding="utf-8")
                stop_requested = True
            if now > timeout:
                process.kill()
                break
            time.sleep(0.05)
        output, _ = process.communicate(timeout=30)
    finally:
        if process.poll() is None:
            process.kill()
    elapsed = time.monotonic() - started
    if startup is None:
        startup = startup_seconds()
    outcome = {"exitCode": process.returncode, "seconds": round(elapsed, 2),
               "startupSeconds": round(startup, 2) if startup is not None else None,
               "peakMemoryMb": None, "result": None, "output": output or "",
               "timedOut": elapsed > timeout}
    memory = windows_peak_mb(process) if sys.platform == "win32" else linux_peak
    outcome["peakMemoryMb"] = round(memory, 1) if memory is not None else None
    if result_path.is_file():
        outcome["result"] = json.loads(result_path.read_text(encoding="utf-8"))
    return outcome


def check_export_run(report: Report, command: list[str], envelope: dict, envelope_dir: Path,
                     work: Path) -> bool:
    """Launch beside a previous player's reports. Only this run may receive Stop."""
    run_id = uuid.uuid4().hex
    temp = Path(tempfile.gettempdir())
    folder = temp / ("Saga-export-" + run_id)
    keys = {"startupReadyPath": "ready.json", "stopPath": "stop.json", "resultPath": "result.json"}
    originals = [resolve(envelope_dir, envelope[key]) for key in keys]
    before = [path.read_bytes() if path.is_file() else None for path in originals]
    isolated = dict(envelope, **{key: str(folder / name) for key, name in keys.items()})
    # C++ and Python may prefer different environment variables for the temp root.
    isolated["environment"] = {**envelope.get("environment", {}), "TMPDIR": str(temp),
                               "TMP": str(temp), "TEMP": str(temp)}
    folder.mkdir(mode=0o700)
    try:
        flags = [] if Path(command[0]).name == "start-server.sh" else ["--headless"]
        outcome = play(command, [*flags, "--export-run", run_id], isolated, envelope_dir,
                       work, stop_after=0.5, timeout=90)
        ready_file = folder / "ready.json"
        ready = json.loads(ready_file.read_bytes()) if ready_file.is_file() else {}
        result = outcome["result"] or {}
        after = [path.read_bytes() if path.is_file() else None for path in originals]
        valid = (before == after and not outcome["timedOut"] and outcome["exitCode"] == 0
                 and ready.get("status") == "Ready" and result.get("status") == "Succeeded"
                 and result.get("shutdownClassification") == "GracefulStop"
                 and all(record.get("schemaVersion") == 1
                         and record.get("playSessionId") == envelope["playSessionId"]
                         and record.get("canonicalLaunchManifestHash") == envelope["canonicalManifestHash"]
                         for record in (ready, result)))
        return report.check("editor export run", valid,
                            "isolated ready, stop and exit reports" if valid else
                            f"exit {outcome['exitCode']}, ready {ready.get('status')}, "
                            f"shutdown {result.get('shutdownClassification')}, "
                            f"originals intact {before == after}\n{tail(outcome['output'])}")
    finally:
        shutil.rmtree(folder, ignore_errors=True)


def free_udp_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def tagged(path: Path, tag: str) -> Path:
    """The file name SagaRuntime gives a run started with --net-output-tag."""
    return path.with_name(f"{path.stem}.{tag}{path.suffix}")


def multiplayer_tools(data: Path) -> tuple[Path, Path, Path]:
    if sys.platform == "win32":
        return data / "Server/Start Server.exe", data / "Join.exe", data / "Server/Stop Server.exe"
    return data / "Server/start-server.sh", data / "join", data / "Server/stop-server.sh"


def check_distribution(report: Report, data: Path, envelope_dir: Path, multiplayer: bool) -> bool:
    run = json.loads((data / "StandaloneRun.saga.json").read_bytes())
    expected = "GameAndServer" if multiplayer else "GameOnly"
    report.metrics["distribution"] = run.get("distribution")
    server = envelope_dir / "server-launch-v1.json"
    valid = run.get("distribution") == expected and not any(data.rglob("*.cmd"))
    if multiplayer:
        valid = valid and server.is_file() and all(path.is_file() for path in multiplayer_tools(data))
        if valid:
            envelope = json.loads(server.read_bytes())
            settings = (data / "Server/server-settings.txt").read_text(encoding="utf-8").splitlines()
            valid = (envelope.get("stopPath") == "../stop-server-v1.json" and "open-port=no" in settings)
    else:
        valid = valid and not (data / "Server").exists() and not server.exists()
        valid = valid and not any((data / name).exists() for name in ("join", "Join.exe"))
    return report.check("distribution", valid, f"expected {expected} files, got {run.get('distribution')}")


def multiplayer_commands(data: Path, port: int) -> dict[str, list[str]]:
    start, join, _ = multiplayer_tools(data)
    settings = data / "Server/server-settings.txt"
    lines = settings.read_text(encoding="utf-8").splitlines()
    settings.write_text("\n".join(f"port={port}" if line.startswith("port=") else line for line in lines)
                        + "\n", encoding="utf-8")
    address = f"127.0.0.1:{port}"
    commands = {"server": [str(start), "--headless"] if sys.platform == "win32" else [str(start)]}
    for tag, name in (("player-1", "Ada"), ("player-2", "Grace")):
        args = ["--net-join", address, "--player-name", name] if sys.platform == "win32" else [address, name]
        commands[tag] = [str(join), *args, "--headless", "--net-output-tag", tag]
    return commands


def play_match(command: list[str], envelope: dict, envelope_dir: Path, working_dir: Path,
               log_dir: Path, seconds: float, timeout: float, data: Path | None = None) -> dict:
    """One server and two players from the same export. Returns, per process,
    the exit code, result file and output, plus what went wrong, if anything."""
    stop_path = resolve(envelope_dir, envelope["stopPath"])
    stop_path.unlink(missing_ok=True)
    port = free_udp_port()
    roles = {"server": ["--net-server", str(port)],
             "player-1": ["--net-join", f"127.0.0.1:{port}", "--player-name", "Ada"],
             "player-2": ["--net-join", f"127.0.0.1:{port}", "--player-name", "Grace"]}
    commands = multiplayer_commands(data, port) if data else {
        tag: [*command, "--headless", *args, "--net-output-tag", tag] for tag, args in roles.items()}
    logs = {tag: log_dir / f"{tag}.log" for tag in roles}
    results = {tag: tagged(resolve(envelope_dir, envelope["resultPath"]), tag) for tag in roles}
    for stale in results.values():
        stale.unlink(missing_ok=True)
    processes: dict[str, subprocess.Popen] = {}
    deadline = time.monotonic() + timeout

    def read(tag: str) -> str:
        return logs[tag].read_text(encoding="utf-8", errors="replace")

    def start(tag: str) -> None:
        with logs[tag].open("wb") as log:
            processes[tag] = subprocess.Popen(
                commands[tag], cwd=working_dir,
                env=child_environment(envelope), stdout=log, stderr=subprocess.STDOUT)

    def wait_for(tag: str, text: str) -> str | None:
        while text not in read(tag):
            ended = [name for name, process in processes.items() if process.poll() is not None]
            if ended:
                return f"{ended[0]} ended while waiting for {tag} to say '{text}'"
            if time.monotonic() > deadline:
                return f"{tag} never said '{text}'"
            time.sleep(0.05)
        return None

    problem = None
    try:
        start("server")
        problem = wait_for("server", "Server is open")
        for tag, name in (("player-1", "Ada"), ("player-2", "Grace")):
            if problem is None:
                start(tag)
                problem = (wait_for(tag, "Joined the server as player")
                           or wait_for("server", f"{name} joined as player")
                           or wait_for(tag, "This player now controls entity"))
        if problem is None:
            time.sleep(seconds)
            gone = [tag for tag, process in processes.items() if process.poll() is not None]
            if gone:
                problem = f"{', '.join(gone)} ended before the match was stopped"
        if data:
            stop = multiplayer_tools(data)[2]
            stopped = run_tool([str(stop), "--headless"], timeout=15, cwd=working_dir)
            if stopped.returncode or stop_path.exists():
                problem = problem or "server shutdown failed or used the player's stop path"
                (envelope_dir.parent / "stop-server-v1.json").touch()
        stop_path.write_text(json.dumps({"operation": "Stop", "schemaVersion": 1,
                                         "playSessionId": envelope.get("playSessionId", "")}),
                             encoding="utf-8")
        for tag, process in processes.items():
            try:
                process.wait(timeout=30)
            except subprocess.TimeoutExpired:
                problem = problem or f"{tag} did not stop when asked"
    finally:
        for process in processes.values():
            if process.poll() is None:
                process.kill()
                process.wait()
    return {"problem": problem, "runs": {
        tag: {"exitCode": process.returncode, "output": read(tag),
              "result": json.loads(results[tag].read_text(encoding="utf-8"))
              if results[tag].is_file() else None}
        for tag, process in processes.items()}}


def check_match(report: Report, match: dict) -> None:
    runs = match["runs"]
    report.check("two players join a server", match["problem"] is None,
                 "both were let in and given a character" if match["problem"] is None
                 else match["problem"] + "".join(
                     f"\n--- {tag}\n{tail(run['output'])}" for tag, run in runs.items()))
    if match["problem"] is not None:
        return
    report.metrics["match"] = {tag: {"frames": (run["result"] or {}).get("framesExecuted")}
                               for tag, run in runs.items()}
    # A player may see the server leave before it reads the stop request
    # itself; either way it has to end without an error.
    failed = [f"{tag}: exit {run['exitCode']}, status {(run['result'] or {}).get('status')}\n"
              f"{tail(run['output'])}" for tag, run in runs.items()
              if run["exitCode"] != 0 or (run["result"] or {}).get("status") != "Succeeded"]
    report.check("the match ends cleanly", not failed,
                 "the server and both players stopped without an error" if not failed
                 else "\n".join(failed))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--sample", type=Path, required=True, help="sample project folder")
    parser.add_argument("--engine-root", type=Path, required=True)
    parser.add_argument("--dotnet", type=Path, required=True)
    parser.add_argument("--packager", type=Path, required=True, help="staged sagapack.dll")
    parser.add_argument("--runtime-bridge", type=Path, required=True)
    parser.add_argument("--standalone-build", type=Path, required=True, help="SagaStandaloneBuild")
    parser.add_argument("--runtime", type=Path, required=True, help="SagaRuntime")
    parser.add_argument("--rid", required=True, help="e.g. win-x64, linux-x64")
    parser.add_argument("--profile", default="standalone")
    parser.add_argument("--export-mode", choices=("Release", "Development"))
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--work", type=Path, help="scratch folder (default: a new temp folder)")
    parser.add_argument("--min-frames", type=int, default=120)
    parser.add_argument("--multiplayer", action="store_true",
                        help="play a match with a server and two players instead of the interaction smoke")
    parser.add_argument("--check-libraries", action="store_true",
                        help="Windows: every DLL the game needs must be in it or part of Windows")
    parser.add_argument("--max-startup-seconds", type=float, default=30.0)
    parser.add_argument("--max-memory-mb", type=float, default=2048.0)
    args = parser.parse_args(argv)

    project_file = next(args.sample.glob("*.sagaproj"))
    report = Report(project_file.stem)
    work = make_work_folder(args.work)
    try:
        project = work / "p"
        output = work / "o"
        copy_sample(args.sample, project)
        project_file = project / project_file.name
        if not select_packages(report, args, project_file):
            return finish(report, args.report)

        started = time.monotonic()
        mode_args = ["--export-mode", args.export_mode] if args.export_mode else []
        mode_args += ["--distribution", "GameAndServer" if args.multiplayer else "GameOnly"]
        built = run_tool([args.standalone_build, "--project", project_file, "--profile", args.profile,
                          "--output", output, "--runtime", args.runtime, "--rid", args.rid, *mode_args],
                         timeout=1800)
        report.metrics["exportSeconds"] = round(time.monotonic() - started, 1)
        exported = built.returncode == 0 and (game_data(output) / "StandaloneRun.saga.json").is_file()
        if not report.check("export", exported,
                            f"exported in {report.metrics['exportSeconds']} s" if exported
                            else tail(built.stderr) or "Missing launch settings"):
            return finish(report, args.report)
        output = output.rename(work / "Moved Game")
        launcher = windows_launcher(output) if sys.platform == "win32" else unix_launcher(output)
        if not report.check("game layout", launcher is not None, "one launcher and Data after moving the game"):
            return finish(report, args.report)
        data = game_data(output)
        if sys.platform == "win32":
            run = json.loads((data / "StandaloneRun.saga.json").read_bytes())
            fields = windows_version_fields(launcher)
            expected = {"ProductName": run["title"], "FileDescription": run["title"],
                        "ProductVersion": run["version"], "FileVersion": run["version"],
                        "OriginalFilename": launcher.name}
            if run.get("company"):
                expected["CompanyName"] = run["company"]
            report.check("Windows game identity", fields == expected,
                         f"Explorer fields {fields}, expected {expected}")
        size = sum(f.stat().st_size for f in output.rglob("*") if f.is_file())
        report.metrics["exportSizeMb"] = round(size / (1024 * 1024), 1)

        if args.check_libraries:
            missing = missing_libraries(data / "bin", system_folder())
            if sys.platform == "win32":
                missing.update(missing_libraries(output, system_folder(), recursive=False))
            report.check("libraries", not missing, "the game brings every DLL it needs" if not missing
                         else "missing " + ", ".join(sorted(missing)))

        command, envelope, envelope_dir = load_launch(output)
        if not check_export_profile(report, data, envelope, envelope_dir, args.export_mode):
            return finish(report, args.report)
        if not check_content(report, data, envelope, envelope_dir):
            return finish(report, args.report)
        if not check_distribution(report, data, envelope_dir, args.multiplayer):
            return finish(report, args.report)
        working_dir = data / "Project"

        runs = []
        if args.multiplayer:
            check_match(report, play_match(command, envelope, envelope_dir, working_dir, work,
                                           seconds=5.0, timeout=120, data=data))
        else:
            # Exercise the player's launcher from an unrelated working directory.
            # Free play below measures the runtime process itself.
            smoke = play([str(launcher)],
                         ["--headless", "--smoke-interactions"], envelope, envelope_dir,
                         work, stop_after=None, timeout=300)
            if sys.platform == "win32":
                smoke["peakMemoryMb"] = None  # The launcher is not the game process.
            runs.append(smoke)
            result = smoke["result"] or {}
            report.metrics["smoke"] = {k: smoke[k] for k in ("seconds", "startupSeconds", "peakMemoryMb")}
            report.metrics["smoke"]["frames"] = result.get("framesExecuted")
            report.check("interaction smoke",
                         smoke["exitCode"] == 0 and result.get("status") == "Succeeded",
                         f"{result.get('framesExecuted')} frames, {result.get('interactionActionCount')} actions"
                         if result.get("status") == "Succeeded"
                         else f"exit {smoke['exitCode']}, status {result.get('status')}: "
                              f"{json.dumps(result.get('runtimeDiagnostics', []))[:600]}\n{tail(smoke['output'])}")

        free = play(command, ["--headless"], envelope, envelope_dir, working_dir,
                    stop_after=8.0, timeout=180)
        runs.append(free)
        result = free["result"] or {}
        frames = result.get("framesExecuted") or 0
        report.metrics["play"] = {k: free[k] for k in ("seconds", "startupSeconds", "peakMemoryMb")}
        report.metrics["play"]["frames"] = frames
        report.check("plays and stops cleanly",
                     free["exitCode"] == 0 and result.get("status") == "Succeeded"
                     and result.get("shutdownClassification") == "GracefulStop",
                     f"stopped on request after {frames} frames" if result.get("status") == "Succeeded"
                     else f"exit {free['exitCode']}, status {result.get('status')}, "
                          f"shutdown {result.get('shutdownClassification')}\n{tail(free['output'])}")
        report.check("frame count", frames >= args.min_frames,
                     f"{frames} frames (needs at least {args.min_frames})")

        if args.multiplayer:
            # The host must ignore a Stop intended for a separately started server.
            host = json.loads((envelope_dir / "server-launch-v1.json").read_bytes())
            marker = envelope_dir.parent / "stop-server-v1.json"
            marker.write_text('{"operation":"Stop","schemaVersion":1}', encoding="utf-8")
            check_export_run(report, [str(multiplayer_tools(data)[0])], host, envelope_dir, work)
        else:
            check_export_run(report, [str(launcher)], envelope, envelope_dir, work)

        startups = [s for s in (run["startupSeconds"] for run in runs) if s is not None]
        if report.check("reports that it is ready", len(startups) == len(runs),
                        f"in {len(startups)} of {len(runs)} run(s)"):
            report.budget("startup time", max(startups) <= args.max_startup_seconds,
                          f"{max(startups):.2f} s (budget {args.max_startup_seconds:g} s)")
        memories = [m for m in (run["peakMemoryMb"] for run in runs) if m is not None]
        report.budget("peak memory", bool(memories) and max(memories) <= args.max_memory_mb,
                      f"{max(memories):.0f} MiB (budget {args.max_memory_mb:g} MiB)" if memories
                      else "could not be measured")
        if report.passed and "contentIndexHash" in envelope:
            # Only damage the disposable copy, after every normal game run.
            with (working_dir / "Content.pak").open("r+b") as stream:
                stream.seek(16)
                byte = stream.read(1)[0]
                stream.seek(16)
                stream.write(bytes([byte ^ 1]))
            damaged = play(command, ["--headless", "--smoke-interactions"], envelope,
                           envelope_dir, working_dir, stop_after=None, timeout=60)
            codes = [item["code"] for item in (damaged["result"] or {}).get("runtimeDiagnostics", [])]
            report.check("rejects corrupted pack", damaged["exitCode"] != 0
                         and "Runtime.Content.IndexInvalid" in codes, f"diagnostics: {codes}")
        return finish(report, args.report)
    finally:
        shutil.rmtree(work, ignore_errors=True)


def finish(report: Report, path: Path) -> int:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(report.to_json(), indent=2), encoding="utf-8")
    print(f"{'PASSED' if report.passed else 'FAILED'}: {report.sample} export smoke. Report: {path}")
    return 0 if report.passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
