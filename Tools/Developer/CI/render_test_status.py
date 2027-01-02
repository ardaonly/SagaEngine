# SPDX-License-Identifier: MPL-2.0

"""Build the SagaWiki test status page from recent Tests workflow runs.

Input is a directory with one folder per run, as the SagaWiki workflow
downloads them:

    runs/<run id>/run.json                     {"id", "createdAt", "event", "conclusion", "sha", "url"}
    runs/<run id>/windows/windows-summary.json  written by summarize_test_results.py
    runs/<run id>/linux/linux-summary.json
    runs/<run id>/windows/godot-comparison/results.json   (optional)
    runs/<run id>/determinism/result.json      written by compare_determinism_traces.py (optional)
    runs/<run id>/<platform>/export-smoke/*.json  written by standalone_smoke.py (optional)

Output is one self-contained HTML page: the latest results per platform and
engine area, the trend over the last runs, failing tests, whether Windows
and Linux computed the same simulation, how the exported sample game ran,
and the latest Saga and Godot comparison. Standard library only.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import html
import json
from pathlib import Path
import sys


@dataclass
class Run:
    id: str
    created: str
    event: str
    conclusion: str
    sha: str
    url: str
    platforms: dict[str, dict]
    godot: dict | None
    determinism: dict | None = None
    exports: dict[str, dict] | None = None


def load_runs(root: Path) -> list[Run]:
    runs = []
    for folder in sorted(p for p in root.iterdir() if p.is_dir()) if root.is_dir() else []:
        meta_path = folder / "run.json"
        if not meta_path.is_file():
            continue
        meta = json.loads(meta_path.read_text(encoding="utf-8"))
        platforms = {}
        for summary in folder.rglob("*-summary.json"):
            data = json.loads(summary.read_text(encoding="utf-8"))
            platforms[data.get("platform", summary.stem)] = data
        # Runs from before the summaries existed still have the CTest JUnit file.
        for name, title in (("windows.xml", "Windows"), ("linux.xml", "Linux")):
            if title not in platforms:
                for junit in folder.rglob(name):
                    platforms[title] = _summaries().to_json(_summaries().parse(junit), title)
        godot = None
        for results in folder.rglob("godot-comparison/results.json"):
            godot = json.loads(results.read_text(encoding="utf-8-sig"))
        determinism = None
        for result in folder.rglob("determinism/result.json"):
            determinism = json.loads(result.read_text(encoding="utf-8"))
        exports = {}
        for report in folder.rglob("export-smoke/*.json"):
            platform = report.parent.parent.name.capitalize()
            exports[platform] = json.loads(report.read_text(encoding="utf-8"))
        if not platforms and godot is None and determinism is None:
            continue
        runs.append(Run(str(meta.get("id", folder.name)), meta.get("createdAt", ""),
                        meta.get("event", ""), meta.get("conclusion", ""),
                        meta.get("sha", "")[:8], meta.get("url", ""), platforms, godot, determinism,
                        exports or None))
    runs.sort(key=lambda run: run.created)
    return runs


def _summaries():
    """summarize_test_results.py from this folder, loaded on first use."""
    import importlib.util
    path = Path(__file__).with_name("summarize_test_results.py")
    spec = importlib.util.spec_from_file_location("summarize_test_results", path)
    module = importlib.util.module_from_spec(spec)
    sys.modules.setdefault(spec.name, module)
    spec.loader.exec_module(module)
    return module


def esc(value: object) -> str:
    return html.escape(str(value))


def trend_svg(runs: list[Run], platform: str) -> str:
    """Passed and failed test cases per run, as a small bar chart."""
    points = [(run, run.platforms[platform]) for run in runs if platform in run.platforms]
    if len(points) < 2:
        return ""
    width, height, pad = 640, 140, 24
    peak = max(p["casesPassed"] + p["casesFailed"] for _, p in points) or 1
    slot = (width - 2 * pad) / len(points)
    bars = []
    for index, (run, data) in enumerate(points):
        x = pad + index * slot + slot * 0.15
        w = slot * 0.7
        passed_h = (height - 2 * pad) * data["casesPassed"] / peak
        failed_h = (height - 2 * pad) * data["casesFailed"] / peak
        base = height - pad
        title = f"{run.created[:10]}: {data['casesPassed']} passed, {data['casesFailed']} failed"
        bars.append(f'<g><title>{esc(title)}</title>'
                    f'<rect x="{x:.1f}" y="{base - passed_h:.1f}" width="{w:.1f}" height="{passed_h:.1f}" class="ok"/>'
                    f'<rect x="{x:.1f}" y="{base - passed_h - failed_h:.1f}" width="{w:.1f}" height="{failed_h:.1f}" class="bad"/></g>')
        bars.append(f'<text x="{x + w / 2:.1f}" y="{height - 6}" text-anchor="middle">{esc(run.created[5:10])}</text>')
    return (f'<svg viewBox="0 0 {width} {height}" role="img" aria-label="{esc(platform)} test cases per run">'
            + "".join(bars) + "</svg>")


def platform_card(platform: str, data: dict) -> str:
    ok = data["programsFailed"] == 0
    rows = []
    for area, info in sorted(data["areas"].items(), key=lambda item: (-item[1]["failed"], item[0])):
        state = '<span class="bad-text">failing</span>' if info["failed"] else '<span class="ok-text">passing</span>'
        rows.append(f"<tr><td>{esc(area)}</td><td>{state}</td><td class=num>{info['programs']}</td>"
                    f"<td class=num>{info['cases']}</td></tr>")
    failed = ""
    if data["failed"]:
        items = "".join(
            f"<li><b>{esc(f['program'])}</b> ({esc(f['area'])})"
            + (": " + ", ".join(f"<code>{esc(c)}</code>" for c in f["cases"][:8]) if f["cases"] else "")
            + "</li>" for f in data["failed"])
        failed = f"<h4>Failing</h4><ul>{items}</ul>"
    return f"""
<section class="card">
  <h3><span class="dot {'ok' if ok else 'bad'}"></span>{esc(platform)}</h3>
  <p class="big">{data['casesPassed']:,} <small>test cases passed</small>
  {f'<span class="bad-text">{data["casesFailed"]} failed</span>' if data['casesFailed'] else ''}</p>
  <p class="muted">{data['programsPassed']} of {data['programs']} test programs passed{f", {data['programsFailed']} failed" if data['programsFailed'] else ''}{f", {data['programsSkipped']} skipped" if data['programsSkipped'] else ''}.</p>
  <table><thead><tr><th>Area</th><th>State</th><th class=num>Programs</th><th class=num>Cases</th></tr></thead>
  <tbody>{''.join(rows)}</tbody></table>
  {failed}
</section>"""


def determinism_card(result: dict) -> str:
    scenarios = result.get("scenarios", [])
    different = [s for s in scenarios if s.get("status") == "different"]
    compared = [s for s in scenarios if s.get("status") in ("identical", "different")]
    if different:
        dot, verdict = "bad", "Windows and Linux disagree"
    elif compared:
        dot, verdict = "ok", "Windows and Linux agree"
    else:
        dot, verdict = "bad", "Not compared"
    rows = "".join(
        f"<tr><td>{esc(s['name'])}</td><td class=num>{esc(s.get('ticks', ''))}</td>"
        f"<td>{'identical' if s.get('status') == 'identical' else esc(s.get('detail', s.get('status')))}</td></tr>"
        for s in scenarios)
    table = (f"<table><thead><tr><th>Scenario</th><th class=num>Ticks</th><th>Result</th></tr></thead>"
             f"<tbody>{rows}</tbody></table>") if rows else ""
    return f"""
<section class="card">
  <h3><span class="dot {dot}"></span>Determinism</h3>
  <p class="big">{esc(verdict)}</p>
  <p class="muted">The same scripted inputs run on both platforms; every tick's world state is hashed
  and compared bit for bit. A difference would make players on the two platforms desync.</p>
  {table}
</section>"""


def export_card(exports: dict[str, dict]) -> str:
    passed = all(report.get("passed") for report in exports.values())
    sample = next(iter(exports.values())).get("sample", "the sample")

    def metric(report: dict, run: str, key: str, unit: str) -> str:
        value = (report.get("metrics", {}).get(run) or {}).get(key)
        return f"{value}{unit}" if value is not None else "n/a"

    rows = "".join(
        f"<tr><td>{esc(name)}</td><td>{'passed' if report.get('passed') else 'failed'}</td>"
        f"<td class=num>{esc(metric(report, 'play', 'startupSeconds', ' s'))}</td>"
        f"<td class=num>{esc(metric(report, 'play', 'frames', ''))}</td>"
        f"<td class=num>{esc(metric(report, 'play', 'peakMemoryMb', ' MiB'))}</td>"
        f"<td class=num>{esc(report.get('metrics', {}).get('exportSizeMb', 'n/a'))} MiB</td></tr>"
        for name, report in sorted(exports.items()))
    failures = "".join(
        f"<li>{esc(name)}: {esc(check['name'])}: {esc(check['detail'][:300])}</li>"
        for name, report in sorted(exports.items())
        for check in report.get("checks", []) if not check.get("passed"))
    return f"""
<section class="card">
  <h3><span class="dot {'ok' if passed else 'bad'}"></span>Exported game</h3>
  <p class="big">{esc(sample)} {'runs' if passed else 'has problems'}</p>
  <p class="muted">Exported the way a creator exports it, then played headless from its own folder
  until asked to stop.</p>
  <table><thead><tr><th>Platform</th><th>Result</th><th class=num>Startup</th><th class=num>Frames</th>
  <th class=num>Peak memory</th><th class=num>Size</th></tr></thead><tbody>{rows}</tbody></table>
  {f'<ul class="bad-text">{failures}</ul>' if failures else ''}
</section>"""


def godot_section(godot: dict) -> str:
    rows = "".join(
        f"<tr><td>{esc(r['engine'])}</td><td>{esc(r['variant'])}</td><td class=num>{r['objects']:,}</td>"
        f"<td class=num>{r['msPerFrame']}</td><td class=num>{r['nsPerObject']}</td></tr>"
        for r in sorted(godot.get("results", []), key=lambda r: (r["objects"], r["engine"], r["msPerFrame"])))
    meta = godot.get("meta", {})
    return f"""
<section class="card wide">
  <h3>Saga and Godot: scripted objects per frame</h3>
  <p class="muted">{esc(meta.get('machine', ''))}. Godot {esc(meta.get('godot', ''))}, Saga {esc(meta.get('commit', ''))},
  median of {esc(meta.get('repeats', ''))} runs, headless. Lower is better. Read the
  <a href="https://github.com/ardaonly/SagaEngine/blob/main/Tools/Developer/Benchmarks/GodotComparison/README.md">method and its limits</a>
  before quoting these numbers.</p>
  <table><thead><tr><th>Engine</th><th>Variant</th><th class=num>Objects</th><th class=num>ms per frame</th><th class=num>ns per object</th></tr></thead>
  <tbody>{rows}</tbody></table>
</section>"""


STYLE = """
:root { color-scheme: light; --bg:#ffffff; --page:#f4f4f2; --text:#18181b; --muted:#6b6b70;
  --line:#dcdcd8; --accent:#1f5eff; --ok:#2e8a4c; --bad:#d93636; }
@media (prefers-color-scheme: dark) { :root { color-scheme: dark; --bg:#111113; --page:#0b0b0d;
  --text:#ececee; --muted:#9a9aa1; --line:#2c2c30; --ok:#8fcb78; --bad:#f07575; } }
* { box-sizing: border-box; border-radius: 0; }
body { margin:0; background:var(--bg); color:var(--text);
  font:15px/1.6 "Inter","Segoe UI",system-ui,-apple-system,sans-serif; }
a { color:var(--accent); text-decoration:none; } a:hover { text-decoration:underline; }
header { padding:40px 40px 24px; border-bottom:1px solid var(--text); }
header h1 { margin:0 0 6px; font-size:2rem; letter-spacing:-.03em; }
main { display:grid; grid-template-columns:repeat(auto-fit,minmax(380px,1fr));
  border-left:1px solid var(--line); margin:32px 40px; padding:0; border-top:1px solid var(--line); }
.card { border-right:1px solid var(--line); border-bottom:1px solid var(--line); padding:20px 22px; }
.wide { grid-column:1 / -1; }
h3 { margin:0 0 8px; display:flex; align-items:center; gap:10px; font-size:.72rem; font-weight:700;
  letter-spacing:.12em; text-transform:uppercase; color:var(--muted); }
.dot { width:10px; height:10px; display:inline-block; }
.dot.ok { background:var(--ok); } .dot.bad { background:var(--bad); }
.big { font-size:2rem; font-weight:700; letter-spacing:-.02em; margin:4px 0; }
.big small { font-size:.9rem; color:var(--muted); font-weight:400; letter-spacing:0; }
.muted { color:var(--muted); } .ok-text { color:var(--ok); } .bad-text { color:var(--bad); font-size:.95rem; margin-left:8px; }
table { width:100%; border-collapse:collapse; margin-top:10px; font-size:.92rem; }
th { text-align:left; padding:6px 8px 6px 0; border-bottom:1px solid var(--text); font-size:.7rem;
  letter-spacing:.1em; text-transform:uppercase; color:var(--muted); }
td { text-align:left; padding:6px 8px 6px 0; border-bottom:1px solid var(--line); }
.num { text-align:right; font-variant-numeric:tabular-nums; }
svg { width:100%; max-width:640px; height:auto; margin-top:8px; display:block; } svg .ok { fill:var(--ok); } svg .bad { fill:var(--bad); }
svg text { fill:var(--muted); font-size:10px; }
code { font-family:"JetBrains Mono",Consolas,monospace; background:var(--page); border:1px solid var(--line); padding:1px 5px; font-size:.85em; }
"""


def render(runs: list[Run]) -> str:
    if not runs:
        body = ('<section class="card wide"><h3>No results yet</h3><p class="muted">The nightly test run '
                "has not finished yet. Results appear here after the first one.</p></section>")
        subtitle = "Waiting for the first nightly run."
    else:
        latest = runs[-1]
        subtitle = (f'Latest run: {esc(latest.created[:16].replace("T", " "))} UTC, commit '
                    f'<code>{esc(latest.sha)}</code>, <a href="{esc(latest.url)}">full log</a>.')
        cards = [platform_card(name, latest.platforms[name]) for name in sorted(latest.platforms)]
        trends = "".join(
            f"<h4>{esc(name)}</h4>{trend_svg(runs, name)}" for name in sorted(latest.platforms)
            if trend_svg(runs, name))
        if trends:
            cards.append(f'<section class="card wide"><h3>Recent runs</h3>'
                         f'<p class="muted">Test cases passed (green) and failed (red) per run.</p>{trends}</section>')
        if latest.exports:
            cards.append(export_card(latest.exports))
        determinism = latest.determinism
        if determinism:
            cards.append(determinism_card(determinism))
        godot = next((run.godot for run in reversed(runs) if run.godot), None)
        if godot:
            cards.append(godot_section(godot))
        body = "".join(cards)
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>SagaEngine test status</title>
<link rel="icon" href="assets/favicon.svg" type="image/svg+xml">
<style>{STYLE}</style>
</head>
<body>
<header>
  <h1>SagaEngine test status</h1>
  <p class="muted">Every test on Windows and Linux, run each Sunday on GitHub's machines. {subtitle}
  <a href="index.html">Back to SagaWiki</a>.</p>
</header>
<main>{body}</main>
</body>
</html>
"""


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("runs", type=Path, help="folder with one subfolder per run")
    parser.add_argument("output", type=Path)
    args = parser.parse_args(argv)
    runs = load_runs(args.runs)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(render(runs), encoding="utf-8")
    print(f"Wrote {args.output} from {len(runs)} run(s).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
