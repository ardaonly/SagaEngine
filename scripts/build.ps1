# SPDX-License-Identifier: MPL-2.0
# Windows build wrapper. Thin by design: it runs the same Conan and CMake
# commands documented in README.md and contains no product logic.
#
#   scripts\build.ps1            # conan install (first run), configure, build
#   scripts\build.ps1 -Deps      # force conan install again
#   scripts\build.ps1 -Jolt      # refresh dependencies and enable the Sandbox physics comparison
#   scripts\build.ps1 -DepsOnly  # only conan install (third-party packages), no Saga build
#   scripts\build.ps1 -Jobs 2    # limit parallelism (low-RAM machines)
#   scripts\build.ps1 -- --target Saga   # extra args go to cmake --build
[CmdletBinding(PositionalBinding = $false)]
param(
    [switch]$Deps,
    [switch]$DepsOnly,
    [switch]$Jolt,
    [int]$Jobs = 2,
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$BuildArgs
)
# 'Continue', not 'Stop': Windows PowerShell 5.1 turns any stderr line from a
# native tool (CMake prints status there) into a terminating error when output
# is redirected. Failures are detected from $LASTEXITCODE instead.
$ErrorActionPreference = 'Continue'

$Root = Split-Path -Parent $PSScriptRoot
$Preset = 'windows-msvc-14.38'
$OutputFolder = Join-Path $Root "Build\$Preset"
$env:SAGA_ENGINE_VERSION = (Get-Content (Join-Path $Root 'VERSION') -Raw).Trim()
$Toolchain = Join-Path $OutputFolder "build\RelWithDebInfo-$($env:SAGA_ENGINE_VERSION)\generators\conan_toolchain.cmake"

function Invoke-Step([string]$Exe, [string[]]$Arguments) {
    Write-Host "> $Exe $($Arguments -join ' ')"
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Exe failed with exit code $LASTEXITCODE" }
}

Push-Location $Root
try {
    # A pre-6.3 toolchain only generated rmlui-config.cmake. Refresh it once,
    # keeping the active physics option on an automatic dependency migration.
    $Generators = Split-Path -Parent $Toolchain
    $RefreshDeps = $Deps -or $DepsOnly -or $Jolt -or -not (Test-Path -LiteralPath $Toolchain)
    $EnableJolt = $Jolt.IsPresent
    if (-not $RefreshDeps -and -not (Test-Path -LiteralPath (Join-Path $Generators 'RmlUiConfig.cmake'))) {
        $RefreshDeps = $true
        $EnableJolt = Select-String -LiteralPath $Toolchain -Quiet -Pattern '^set\(SAGA_ENABLE_JOLT "(True|ON|1)"'
    }
    if ($RefreshDeps) {
        # Third-party packages build as Release (runtime_type=Release matches
        # the RelWithDebInfo consumer); only Saga itself is RelWithDebInfo.
        Invoke-Step 'conan' @('install', '.', '-pr:a', 'Config/conan/profiles/windows-msvc',
            '-s:a', 'build_type=Release', '-s', '&:build_type=RelWithDebInfo',
            '-o', "&:with_jolt=$EnableJolt",
            '-c', "tools.build:jobs=$Jobs", '--build=missing', '-of', $OutputFolder)
    }

    if ($DepsOnly) { return }

    # Conan's toolchain selects MSVC 14.38 through vcvars at configure time.
    $Vcvars = Join-Path $OutputFolder "build\RelWithDebInfo-$($env:SAGA_ENGINE_VERSION)\generators\conanvcvars.bat"
    $Configure = "cmake --preset $Preset"
    # A previous configure may already have cached the opposite value.
    if ($RefreshDeps) { $Configure += " -DSAGA_ENABLE_JOLT=$EnableJolt" }
    $Build = "cmake --build --preset $Preset --parallel $Jobs $($BuildArgs -join ' ')"
    # vcvarsall.bat calls vswhere.exe, which the VS installer does not put on
    # PATH; without it vcvars still initialises but returns a non-zero code.
    $Installer = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer'
    if (Test-Path $Installer) { $env:Path = "$Installer;$env:Path" }
    Write-Host "> [vcvars] $Configure && $Build"
    # Judge the environment by whether cl.exe resolves, not vcvars' exit code.
    cmd /c "call `"$Vcvars`" & where cl.exe >nul && $Configure && $Build"
    if ($LASTEXITCODE -ne 0) { throw "CMake configure/build failed with exit code $LASTEXITCODE" }
}
finally {
    Pop-Location
}
