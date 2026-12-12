<!-- SPDX-License-Identifier: MPL-2.0 -->
# Saga and Godot: scripted object cost

This benchmark answers one narrow question: how much frame time does it cost
to run a small script on many objects every frame, in Saga and in Godot, on
the same machine?

## How to run it

On GitHub: Actions > Tests > Run workflow, with **compare_godot** ticked and
platform `windows` or `both`. The result table appears on the run's summary
page and in the `windows-test-results` artifact (`godot-comparison/`).

Locally, after a Windows build:

```powershell
Tools\Developer\Benchmarks\GodotComparison\run_comparison.ps1
```

The script downloads Godot itself and checks it against a pinned SHA-512.
Godot is never stored in this repository.

## The scenario

Every object moves one unit along X per second, the same move in both engines:

| Saga | Godot |
|---|---|
| `MoverBenchmarkScript`: a C# behavior per object, low-level calls | `mover.gd` / `Mover.cs`: a script per object |
| `HighLevelMoverBenchmarkScript`: a C# behavior per object, high-level API | (same as above; Godot has one API) |
| `QueryMoverBenchmarkSystem`: one C# system moves all objects | `system.gd` / `MoverSystem.cs`: one node moves all objects |
| `EmptyBenchmarkScript`: empty update, dispatch cost only | `empty.gd` / `Empty.cs`: empty `_process` |
| | no script: engine baseline |

The Saga variants are the existing tests in
`Engine/Source/Runtime/Scripting/Tests/CSharpScriptHostPerformanceTests.hpp`;
the Godot project is in `Project/`.

## Method

- **Warm-up:** both sides run for 600 ms before measuring, so .NET's tiered
  JIT has swapped in optimized code.
- **Measurement:** 5 rounds of 100 frames; the fastest round's mean is that
  run's number. Each variant runs as a separate process `-Repeats` times
  (default 5) and the table reports the median.
- **Godot settings:** headless, `max_fps = 0`, `Performance.TIME_PROCESS` per
  frame. C# is compiled with optimizations on.
- **Output:** milliseconds per frame and nanoseconds per object.

## What the numbers do and do not say

Read these before quoting a result:

- **The measured scopes differ.** Saga's number is the time of the script
  update call. Godot's is the whole process step, which also includes engine
  work that has nothing to do with scripts. The "no script" row shows that
  baseline; subtract it for a closer comparison.
- **The world behind the scripts differs.** In the Saga test the scripts
  write to a test world, while in Godot they move real `Node3D` objects with
  transform notifications. A later version should measure Saga's real runtime
  world.
- **The Godot binary is the editor build**, not an export template. Export
  templates are usually somewhat faster.
- **Headless only.** CI runners have no GPU, so rendering is not compared.
- **Hosted runners are shared machines.** Expect 10-30% noise between runs.
  Compare the engines within one run, not across runs.

Report results with the machine, both versions and these caveats, and report
the cases where Godot is faster as plainly as the ones where Saga is.
