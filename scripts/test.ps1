# SPDX-License-Identifier: MPL-2.0
# Windows test wrapper: runs CTest against the windows-msvc-14.38 build.
# Extra arguments are passed to ctest unchanged, e.g. scripts\test.ps1 -L suite-quick
$ErrorActionPreference = 'Continue'
$Root = Split-Path -Parent $PSScriptRoot
$env:SAGA_ENGINE_VERSION = (Get-Content (Join-Path $Root 'VERSION') -Raw).Trim()
$Build = Join-Path $Root 'Build\windows-msvc-14.38'
# Test executables load Qt and other Conan DLLs; conanrun.ps1 puts their
# directories on PATH for this process only.
$ConanRun = Join-Path $Build "build\RelWithDebInfo-$($env:SAGA_ENGINE_VERSION)\generators\conanrun.ps1"
if (Test-Path $ConanRun) { . $ConanRun }
& ctest --test-dir $Build -C RelWithDebInfo --output-on-failure @args
exit $LASTEXITCODE
