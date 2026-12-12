# SPDX-License-Identifier: MPL-2.0
#
# Measures the per-frame cost of scripted objects in Saga and in Godot on the
# same machine, and writes results.md and results.json to -OutDir.
# See README.md for the method. Runs on a CI runner after the Windows build;
# it downloads Godot itself, so Godot never enters the repository.
param(
    [string]$OutDir = 'test-results\godot-comparison',
    [string]$SagaBin = 'Build\windows-msvc-14.38\bin',
    [int[]]$Counts = @(1000, 10000),
    [int]$Repeats = 5
)
$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..\..')).Path
Set-Location $Root
New-Item -ItemType Directory -Force $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path

# Pinned so a run always measures the same Godot build.
$GodotVersion = '4.8-stable'
$GodotZip = "Godot_v$GodotVersion`_mono_win64.zip"
$GodotSha512 = '949d5e8cb5c6e59d6c62ba925e41eb944500a11f5bf3f1959bfc6adf7b416b61229814de9a9ab6f834f40db6324c7a7dd76c16bdd631a7829d1e128c234fca79'

function Get-Median([double[]]$values) {
    $sorted = $values | Sort-Object
    $mid = [int][math]::Floor($sorted.Count / 2)
    if ($sorted.Count % 2) { return $sorted[$mid] }
    return ($sorted[$mid - 1] + $sorted[$mid]) / 2
}

$rows = [System.Collections.Generic.List[object]]::new()
function Add-Row($engine, $variant, $objects, [double[]]$msPerFrame) {
    $median = Get-Median $msPerFrame
    $rows.Add([pscustomobject]@{
        engine = $engine; variant = $variant; objects = $objects
        msPerFrame = [math]::Round($median, 4)
        nsPerObject = [math]::Round($median * 1e6 / $objects, 1)
        runs = $msPerFrame
    })
}

# --- Saga --------------------------------------------------------------------
$env:SAGA_ENGINE_VERSION = (Get-Content (Join-Path $Root 'VERSION') -Raw).Trim()
$conanRun = Join-Path $Root "Build\windows-msvc-14.38\build\RelWithDebInfo-$($env:SAGA_ENGINE_VERSION)\generators\conanrun.ps1"
if (Test-Path $conanRun) { . $conanRun }
$sagaTests = Join-Path $SagaBin 'CSharpScriptHostTests.exe'
if (-not (Test-Path $sagaTests)) { throw "$sagaTests was not built; nothing to compare" }
$sagaRuns = @{}
for ($i = 0; $i -lt $Repeats; ++$i) {
    $output = & $sagaTests '--gtest_filter=CSharpScriptHostPerformanceTests.ReportsUpdateCostPerBehavior:CSharpScriptHostPerformanceTests.ComparesHighLevelAndLowLevelMovers' 2>&1
    foreach ($line in $output) {
        if ("$line" -match '\[ PERF\s+\] (?<name>.+?), (?<mode>batched|one call each): [\d.]+ ns per object \((?<n>\d+) objects, (?<ms>[\d.]+) ms per frame\)') {
            $key = "$($Matches.name) ($($Matches.mode))|$($Matches.n)"
            if (-not $sagaRuns.ContainsKey($key)) { $sagaRuns[$key] = [System.Collections.Generic.List[double]]::new() }
            $sagaRuns[$key].Add([double]$Matches.ms)
        }
    }
}
$sagaNames = @{
    'Game.EmptyBenchmarkScript (batched)' = 'C# empty behavior'
    'Game.MoverBenchmarkScript (batched)' = 'C# low-level calls, one behavior per object'
    'Game.HighLevelMoverBenchmarkScript (batched)' = 'C# high-level, one behavior per object'
    'Game.QueryTargetBehavior + Game.QueryMoverBenchmarkSystem (batched)' = 'C# low-level, one system for all objects'
}
foreach ($key in $sagaRuns.Keys) {
    $name, $n = $key -split '\|'
    if ($sagaNames.ContainsKey($name)) { Add-Row 'Saga' $sagaNames[$name] ([int]$n) $sagaRuns[$key].ToArray() }
}

# --- Godot -------------------------------------------------------------------
$tempRoot = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { [IO.Path]::GetTempPath() }
$work = Join-Path $tempRoot 'godot-comparison'
New-Item -ItemType Directory -Force $work | Out-Null
$zipPath = Join-Path $work $GodotZip
if (-not (Test-Path $zipPath)) {
    Invoke-WebRequest -UseBasicParsing -OutFile $zipPath `
        "https://github.com/godotengine/godot/releases/download/$GodotVersion/$GodotZip"
}
if ((Get-FileHash -Algorithm SHA512 $zipPath).Hash.ToLowerInvariant() -ne $GodotSha512) {
    throw "$GodotZip does not match its pinned SHA-512"
}
Expand-Archive -Force $zipPath (Join-Path $work 'godot')
$godot = Get-ChildItem (Join-Path $work 'godot') -Recurse -Filter '*_console.exe' | Select-Object -First 1
$project = Join-Path $work 'project'
Copy-Item -Recurse -Force (Join-Path $PSScriptRoot 'Project') $project
Push-Location $project
try {
    & dotnet build -c Debug --nologo -v quiet
    if ($LASTEXITCODE -ne 0) { throw 'Building the Godot C# scripts failed' }
    & $godot.FullName --headless --path . --import *> (Join-Path $OutDir 'godot-import.log')

    $godotNames = [ordered]@{
        'none' = 'no script (engine baseline)'
        'gd_empty' = 'GDScript empty _process'
        'gd_mover' = 'GDScript, one script per object'
        'gd_system' = 'GDScript, one node moves all objects'
        'cs_empty' = 'C# empty _Process'
        'cs_mover' = 'C#, one script per object'
        'cs_system' = 'C#, one node moves all objects'
    }
    foreach ($count in $Counts) {
        foreach ($mode in $godotNames.Keys) {
            $runs = [System.Collections.Generic.List[double]]::new()
            for ($i = 0; $i -lt $Repeats; ++$i) {
                $line = & $godot.FullName --headless --path . -- $mode $count 2>&1 |
                    Where-Object { "$_" -match '^RESULT ' } | Select-Object -First 1
                if ("$line" -match 'ms_per_frame=(?<ms>[\d.]+)') { $runs.Add([double]$Matches.ms) }
            }
            if ($runs.Count -gt 0) { Add-Row 'Godot' $godotNames[$mode] $count $runs.ToArray() }
            else { Write-Output "::warning::Godot mode $mode with $count objects produced no result" }
        }
    }
} finally { Pop-Location }

# --- Report ------------------------------------------------------------------
$cpu = (Get-CimInstance Win32_Processor | Select-Object -First 1).Name
$meta = [ordered]@{
    date = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
    machine = "$cpu, $([math]::Round((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB)) GB, $([Environment]::OSVersion.VersionString)"
    godot = $GodotVersion; repeats = $Repeats
    commit = (& git rev-parse --short HEAD)
}
[ordered]@{ meta = $meta; results = $rows } | ConvertTo-Json -Depth 5 |
    Set-Content -Encoding utf8 (Join-Path $OutDir 'results.json')

$md = [System.Text.StringBuilder]::new()
[void]$md.AppendLine('# Saga and Godot: cost of scripted objects per frame')
[void]$md.AppendLine()
[void]$md.AppendLine("Machine: $($meta.machine). Godot $GodotVersion (.NET). Saga $($meta.commit). Median of $Repeats runs; see README.md for the method.")
[void]$md.AppendLine()
[void]$md.AppendLine('| Engine | Variant | Objects | ms per frame | ns per object |')
[void]$md.AppendLine('|---|---|---:|---:|---:|')
foreach ($row in $rows | Sort-Object objects, engine, msPerFrame) {
    [void]$md.AppendLine("| $($row.engine) | $($row.variant) | $($row.objects) | $($row.msPerFrame) | $($row.nsPerObject) |")
}
$md.ToString() | Set-Content -Encoding utf8 (Join-Path $OutDir 'results.md')
if ($env:GITHUB_STEP_SUMMARY) { $md.ToString() | Add-Content -Encoding utf8 $env:GITHUB_STEP_SUMMARY }
$md.ToString()
