# SPDX-License-Identifier: MPL-2.0
"""Exercise the installed scenario runner without a display or a build-tree PATH."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile


def check_package(prefix: Path) -> None:
    prefix = prefix.resolve()
    windows = os.name == "nt"
    executable = prefix / "bin" / ("SagaSandbox.exe" if windows else "SagaSandbox")
    required = [
        executable,
        prefix / "content/editor/fonts/JetBrainsMono/JetBrainsMono-Regular.ttf",
        prefix / "content/editor/fonts/Inter/Inter-Regular.ttf",
        prefix / "content/editor/fonts/Inter/Inter-SemiBold.ttf",
        prefix / "content/editor/fonts/Inter/Inter-Bold.ttf",
        prefix / "content/runtime/ui/components/mark.rml",
        prefix / "content/runtime/ui/components/rows.rcss",
        prefix / "content/sandbox/ui/messages.json",
        prefix / "content/sandbox/ui/menu.rml",
        prefix / "content/sandbox/ui/pause.dds",
        prefix / "licenses/THIRD_PARTY_NOTICES.md",
    ]
    for path in required:
        if not path.is_file() or not path.stat().st_size:
            raise SystemExit(f"Missing or empty package file: {path}")

    env = os.environ.copy()
    env.pop("LD_LIBRARY_PATH", None)
    if windows:
        system = Path(os.environ["SystemRoot"])
        env["PATH"] = os.pathsep.join([str(system / "System32"), str(system)])
    else:
        env["PATH"] = os.defpath

    with tempfile.TemporaryDirectory() as cwd:
        result = subprocess.run(
            [str(executable), "--list-scenarios"],
            cwd=cwd, env=env, stdout=subprocess.PIPE, timeout=30, check=True,
        )
    output = result.stdout.decode("utf-8", errors="replace")
    print(output)
    scenarios = {line.split("\t", 1)[0] for line in output.splitlines() if "\t" in line}
    missing = {"render_playground", "replay_lab", "rml_ui"} - scenarios
    if missing:
        raise SystemExit(f"Missing scenarios: {sorted(missing)}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("prefix", type=Path)
    check_package(parser.parse_args().prefix)
