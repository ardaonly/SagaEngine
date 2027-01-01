# SPDX-License-Identifier: MPL-2.0
"""Use the Windows package the way someone who just downloaded Saga does.

    python windows_package_test.py start     --package <folder with the zip>
    python windows_package_test.py installer --package <folder with SagaSetup-*.exe>
    python windows_package_test.py game      --package <folder with the zip> \
        --exporter <SagaStandaloneBuild.exe>
    python windows_package_test.py play      --package <folder with the zip>

start      unpacks the zip, looks for DLLs a clean Windows does not have, and
           starts Saga and SagaRuntime.
installer  installs silently, opens Saga, uninstalls silently, and checks that
           the program, its shortcuts and its registry entries are gone.
game       exports the packaged StarterArena sample with the packaged tools,
           then plays the exported game headless.
play       copies the packaged StarterArena sample to a folder of its own and
           presses Play in it with the packaged Saga (Saga --play-smoke), the
           way the editor's Play button does, then runs SagaCheck on it. Both folders have a space in
           their names, as "Program Files" and "SagaEngine 0.0.12" do.

Every program runs with a bare environment: only Windows on PATH, and no
Visual Studio or .NET to be found. --work is the scratch folder; it must be
outside a Saga checkout, or Saga would use the checkout instead of itself.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile
from pathlib import Path

import standalone_smoke
from windows_libraries import missing_libraries, system_folder

REPOSITORY = Path(__file__).resolve().parents[3]
KEPT_VARIABLES = {
    "SYSTEMROOT", "WINDIR", "SYSTEMDRIVE", "COMSPEC", "PATHEXT", "TEMP", "TMP", "USERNAME",
    "USERPROFILE", "HOMEDRIVE", "HOMEPATH", "APPDATA", "LOCALAPPDATA", "PROGRAMDATA", "PUBLIC",
    "NUMBER_OF_PROCESSORS", "PROCESSOR_ARCHITECTURE", "OS"}
APP_ID = "{6C1B7E0A-5D2F-4B8E-9A43-2F7D9C1E5B60}"


class Failure(Exception):
    """Something a creator would run into; the message says what."""


def bare_environment(environment: dict[str, str]) -> dict[str, str]:
    bare = {name: value for name, value in environment.items() if name.upper() in KEPT_VARIABLES}
    windows = environment.get("SystemRoot") or environment.get("SYSTEMROOT") or r"C:\Windows"
    bare["PATH"] = rf"{windows}\System32;{windows}"
    # Saga looks here for a C++ linker; a clean machine has none.
    for name in ("ProgramFiles", "ProgramFiles(x86)", "ProgramW6432"):
        bare[name] = r"C:\No Programs"
    # Saga checks a new machine on its first start; the tests here check it
    # themselves, with SagaCheck --setup, and the window test must stay quiet.
    bare["SAGA_SKIP_SETUP_CHECK"] = "1"
    return bare


def unpack(package: Path, work: Path) -> Path:
    archives = sorted(package.glob("*.zip"))
    if len(archives) != 1:
        raise Failure(f"expected one zip in {package}, found {len(archives)}")
    with zipfile.ZipFile(archives[0]) as archive:
        archive.extractall(work)
    roots = [entry for entry in work.iterdir() if entry.is_dir()]
    if len(roots) != 1 or not (roots[0] / "bin" / "Saga.exe").is_file():
        raise Failure(f"{archives[0].name} must hold one folder with bin/Saga.exe in it")
    return roots[0]


def check_libraries(saga: Path) -> None:
    missing = {}
    for folder in ("bin", "runtime", "tools", "toolchains"):
        if (saga / folder).is_dir():
            missing.update(missing_libraries(saga / folder, system_folder()))
    if missing:
        raise Failure("DLLs missing from the package: " + "; ".join(
            f"{name} (needed by {', '.join(users[:3])})" for name, users in sorted(missing.items())))
    print("No DLL is missing.")


def run(command: list[str | Path], timeout: float) -> str:
    result = subprocess.run([str(part) for part in command], capture_output=True, text=True,
                            errors="replace", timeout=timeout)
    output = (result.stdout + result.stderr).strip()
    if result.returncode != 0:
        raise Failure(f"{Path(command[0]).name} ended with code {result.returncode:#x}: {output[-800:]}")
    return output


def check_commands(saga: Path, version: str) -> None:
    reported = run([saga / "bin/Saga.exe", "--version"], timeout=120)
    if reported != f"Saga {version}" and not reported.startswith(f"Saga {version}-dev+"):
        raise Failure(f"Saga --version printed '{reported}', expected 'Saga {version}'")
    print(reported)
    run([saga / "bin/SagaRuntime.exe", "--help"], timeout=120)
    print("SagaRuntime starts.")
    run([saga / "bin/SagaCheck.exe", "--help"], timeout=120)
    print("SagaCheck starts.")


def visible_windows(process_id: int) -> list[int]:
    import ctypes
    from ctypes import wintypes
    user32 = ctypes.WinDLL("user32")
    found: list[int] = []
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    def visit(window, _):
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(wintypes.HWND(window), ctypes.byref(owner))
        if owner.value == process_id and user32.IsWindowVisible(wintypes.HWND(window)):
            found.append(window)
        return True

    user32.EnumWindows(callback_type(visit), 0)
    return found


def close_windows(process_id: int) -> None:
    import ctypes
    from ctypes import wintypes
    wm_close = 0x0010
    for window in visible_windows(process_id):
        ctypes.WinDLL("user32").PostMessageW(wintypes.HWND(window), wm_close, 0, 0)


def check_window(saga: Path, *, open_timeout: float = 90, stay: float = 8) -> None:
    """Opens Saga, leaves it open for a moment and closes its window."""
    for rel in ("samples/LICENSE", "samples/CoinRushArena/CoinRushArena.sagaproj",
                "samples/CoinRushArena/Scenes/CoinRushArena.sagascene",
                "samples/CoinRushArena/Scripts/CoinRushGame.cs",
                "samples/CoinRushArena/Scripts/Runner.cs", "samples/CoinRushArena/Scripts/CoinRushHud.cs"):
        if not (saga / rel).is_file():
            raise Failure(f"Missing Learn sample file: {rel}")
    started = time.monotonic()
    process = subprocess.Popen([str(saga / "bin/Saga.exe")], cwd=saga / "bin")
    try:
        while not visible_windows(process.pid):
            if process.poll() is not None:
                raise Failure(f"Saga closed before its window opened (code {process.returncode:#x})")
            if time.monotonic() - started > open_timeout:
                raise Failure(f"Saga showed no window in {open_timeout:g} s")
            time.sleep(0.1)
        print(f"Saga's window opened after {time.monotonic() - started:.1f} s.")
        time.sleep(stay)
        if process.poll() is not None:
            raise Failure(f"Saga closed by itself (code {process.returncode:#x})")
        deadline = time.monotonic() + 30
        while process.poll() is None:
            if time.monotonic() > deadline:
                raise Failure("Saga did not close when its window was closed")
            close_windows(process.pid)
            time.sleep(1)
        if process.returncode != 0:
            raise Failure(f"Saga ended with code {process.returncode:#x} when its window was closed")
        print("Saga closed cleanly.")
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()


def check_start(args: argparse.Namespace, work: Path) -> None:
    saga = unpack(args.package, work)
    check_libraries(saga)
    check_commands(saga, args.version)
    check_window(saga)


def registry_keys() -> list[str]:
    import winreg
    uninstall = r"Software\Microsoft\Windows\CurrentVersion\Uninstall"
    found = []
    for key in (rf"{uninstall}\{APP_ID}_is1", r"Software\Classes\.sagaproj",
                r"Software\Classes\Saga.Project"):
        try:
            winreg.CloseKey(winreg.OpenKey(winreg.HKEY_CURRENT_USER, key))
            found.append(rf"HKCU\{key}")
        except FileNotFoundError:
            pass
    return found


def shortcuts() -> list[Path]:
    places = [Path(os.environ["APPDATA"]) / "Microsoft/Windows/Start Menu/Programs/Saga.lnk",
              Path(os.environ["USERPROFILE"]) / "Desktop/Saga.lnk"]
    return [place for place in places if place.exists()]


def check_installer(args: argparse.Namespace, work: Path) -> None:
    setups = sorted(args.package.glob("SagaSetup-*.exe"))
    if len(setups) != 1:
        raise Failure(f"expected one SagaSetup-*.exe in {args.package}, found {len(setups)}")
    home = Path(os.environ["LOCALAPPDATA"]) / "Programs/Saga"
    if home.exists() or registry_keys():
        raise Failure("Saga is already installed here; this test installs and removes it, "
                      "so it only runs on a machine without Saga")

    silent = ["/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART"]
    log = work / "install.log"
    try:
        run([setups[0], *silent, "/CURRENTUSER", "/TASKS=desktopicon,associate", f"/LOG={log}"],
            timeout=900)
    except Failure as error:
        text = log.read_text(encoding="utf-8", errors="replace") if log.is_file() else ""
        raise Failure(f"{error}\n{text[-1500:]}") from None
    if not (home / "bin/Saga.exe").is_file():
        raise Failure(f"the installer finished but {home} has no bin/Saga.exe")
    if len(registry_keys()) != 3 or len(shortcuts()) != 2:
        raise Failure(f"after installing there are only {registry_keys()} and {shortcuts()}")
    print(f"Installed in {home}.")
    check_commands(home, args.version)
    check_window(home)

    run([home / "unins000.exe", *silent], timeout=300)
    # The uninstaller finishes from a copy of itself, after this one returns.
    deadline = time.monotonic() + 120
    while home.exists() and time.monotonic() < deadline:
        time.sleep(0.5)
    left = [str(path) for path in list(home.rglob("*"))[:10]] if home.exists() else []
    left += [str(path) for path in shortcuts()] + registry_keys()
    if home.exists() or left:
        raise Failure("left behind after uninstalling: " + ", ".join(left or [str(home)]))
    print("Uninstalled; nothing is left behind.")


def check_game_export(args: argparse.Namespace, work: Path) -> None:
    saga = unpack(args.package, work)
    # The exporter is the editor's Export without its window. It is not
    # shipped; beside Saga.exe it finds the packaged tools as Saga does.
    exporter = saga / "bin" / args.exporter.name
    shutil.copy2(args.exporter, exporter)
    scratch = work / "g"
    scratch.mkdir()
    arguments = [
        "--sample", str(saga / "samples/StarterArena"),
        "--engine-root", str(saga),
        "--dotnet", str(saga / "runtime/dotnet/dotnet.exe"),
        "--packager", str(saga / "tools/SagaPackager/sagapack.dll"),
        "--runtime-bridge",
        str(saga / "Engine/Managed/SagaScript.RuntimeBridge/SagaScript.RuntimeBridge.dll"),
        "--standalone-build", str(exporter),
        "--runtime", str(saga / "bin/SagaRuntime.exe"),
        "--rid", "win-x64", "--check-libraries",
        "--work", str(scratch)]
    for mode, name in (("Release", "game.json"), ("Development", "game-development.json")):
        report = work / name
        if standalone_smoke.main([*arguments, "--export-mode", mode, "--report", str(report)]) != 0:
            checks = json.loads(report.read_text(encoding="utf-8"))["checks"]
            failed = [f"{item['name']}: {item['detail']}" for item in checks if not item["passed"]]
            raise Failure(f"{mode} export failed. " + "\n".join(failed))


def check_play(args: argparse.Namespace, work: Path) -> None:
    download = work / "Saga Download"
    download.mkdir()
    saga = unpack(args.package, download)
    # A Windows user folder often holds letters outside the ANSI code page,
    # like the Turkish dotted I in a name such as EMIR. Saga once created such a
    # project and then could not open it, so the copy lives under one.
    project = work / "My Games \u0130\u011f\u00fc" / "Starter Arena"
    shutil.copytree(saga / "samples/StarterArena", project)
    report = work / "play.json"
    result = subprocess.run(
        [str(saga / "bin/Saga.exe"), "--play-smoke",
         "--project", str(project / "StarterArena.sagaproj"),
         "--play-report-out", str(report)],
        capture_output=True, text=True, errors="replace", timeout=900)
    output = (result.stdout + result.stderr).strip()
    details = report.read_text(encoding="utf-8") if report.is_file() else ""
    if details:
        print(details)
    if result.returncode == 0 and details:
        print(f"Play worked in {saga.name}: the game ran and stopped cleanly.")
        check_game(saga, project)
        check_setup(saga, project.parent / "Saga Projects")
        return
    problem = ""
    if details:
        problem = json.loads(details).get("problem", "")
    raise Failure(f"Play did not work in the packaged Saga (code {result.returncode:#x}). "
                  f"{problem or output[-800:] or 'Saga wrote no report.'}")


def check_game(saga: Path, project: Path) -> None:
    """Saga Check on the same copy: the sample plays with nothing left out."""
    result = subprocess.run(
        [str(saga / "bin/SagaCheck.exe"), str(project / "StarterArena.sagaproj")],
        capture_output=True, text=True, errors="replace", timeout=900)
    output = (result.stdout + result.stderr).strip()
    print(output)
    if result.returncode != 0:
        raise Failure(f"Saga Check found something in the packaged StarterArena "
                      f"(code {result.returncode}): {output[-800:]}")


def check_setup(saga: Path, folder: Path) -> None:
    """SagaCheck --setup as a new creator would meet it: a new project in a
    folder with letters outside the ANSI code page is created, opened and
    played."""
    result = subprocess.run(
        [str(saga / "bin/SagaCheck.exe"), "--setup", "--projects-folder", str(folder)],
        capture_output=True, encoding="utf-8", errors="replace", timeout=900)
    output = (result.stdout + result.stderr).strip()
    print(output)
    if result.returncode != 0:
        raise Failure(f"Saga's setup check is not ready in {folder.name} "
                      f"(code {result.returncode}): {output[-800:]}")


def annotate(title: str, message: str) -> None:
    """One red line on the run page, readable without opening the log."""
    escaped = message[:3000].replace("%", "%25").replace("\r", "").replace("\n", "%0A")
    print(f"::error title={title}::{escaped}", flush=True)


def main(argv: list[str] | None = None) -> int:
    # The play test works under a folder with Turkish letters, and its report
    # and Saga Check's output carry that path. The runner's console is cp1252,
    # which cannot print them, so write UTF-8 whatever the console is.
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    tests = {"start": check_start, "installer": check_installer, "game": check_game_export,
             "play": check_play}
    parser.add_argument("test", choices=tests)
    parser.add_argument("--package", type=Path, required=True)
    parser.add_argument("--exporter", type=Path, help="SagaStandaloneBuild.exe, for game")
    parser.add_argument("--version", default=(REPOSITORY / "VERSION").read_text().strip())
    parser.add_argument("--work", type=Path, default=os.environ.get("RUNNER_TEMP"))
    args = parser.parse_args(argv)
    if args.test == "game" and args.exporter is None:
        parser.error("game needs --exporter")
    args.package = args.package.resolve()
    if args.exporter:
        args.exporter = args.exporter.resolve()

    on_github = os.environ.get("GITHUB_ACTIONS") == "true"
    environment = bare_environment(dict(os.environ))
    os.environ.clear()
    os.environ.update(environment)
    if sys.platform == "win32":
        import ctypes
        # A missing DLL becomes an exit code instead of a message box that
        # waits for a click. Programs started from here inherit this.
        ctypes.WinDLL("kernel32").SetErrorMode(0x0001 | 0x0002)

    # Short name: an export nests deep and Windows paths stop at 260 characters.
    work = Path(tempfile.mkdtemp(prefix="w", dir=args.work))
    try:
        tests[args.test](args, work)
    except (Failure, OSError, subprocess.SubprocessError) as error:
        print(f"FAILED: {error}", flush=True)
        if on_github:
            annotate(f"Windows package: {args.test}", str(error))
        return 1
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
