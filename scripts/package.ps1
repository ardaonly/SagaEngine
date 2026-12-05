# SPDX-License-Identifier: MPL-2.0
# Windows packaging wrapper. Thin by design: it stages the product with
# `cmake --install` (component SagaDistribution) and wraps that tree in a zip
# and an Inno Setup installer. Build first with scripts\build.ps1.
#
#   scripts\package.ps1              # dist\Saga-<ver>-windows-x64.zip + dist\SagaSetup-<ver>.exe
#   scripts\package.ps1 -ZipOnly     # skip the installer (no Inno Setup needed)
[CmdletBinding(PositionalBinding = $false)]
param(
    [switch]$ZipOnly
)
$ErrorActionPreference = 'Continue'

$Root = Split-Path -Parent $PSScriptRoot
$Preset = 'windows-msvc-14.38'
$BuildDir = Join-Path $Root "Build\$Preset"
$Version = (Get-Content (Join-Path $Root 'VERSION') -Raw).Trim()
$Dist = Join-Path $Root 'dist'
$Name = "Saga-$Version-windows-x64"
$Stage = Join-Path $Dist $Name

function Find-Iscc {
    $command = Get-Command 'ISCC.exe' -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    foreach ($candidate in @(
            "$env:LOCALAPPDATA\Programs\Inno Setup 7\ISCC.exe",
            "$env:ProgramFiles\Inno Setup 7\ISCC.exe",
            "${env:ProgramFiles(x86)}\Inno Setup 7\ISCC.exe",
            "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe",
            "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe")) {
        if (Test-Path $candidate) { return $candidate }
    }
    return $null
}

if (-not (Test-Path (Join-Path $BuildDir 'bin\Saga.exe'))) {
    throw "Saga.exe is not built. Run scripts\build.ps1 first."
}
$Iscc = $null
if (-not $ZipOnly) {
    $Iscc = Find-Iscc
    if (-not $Iscc) {
        throw "Inno Setup (ISCC.exe) was not found. Install Inno Setup 7, or run with -ZipOnly."
    }
}

if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }
New-Item -ItemType Directory -Force $Dist | Out-Null

Write-Host "> cmake --install $BuildDir --prefix $Stage --component SagaDistribution"
& cmake --install $BuildDir --prefix $Stage --component SagaDistribution
if ($LASTEXITCODE -ne 0) { throw "cmake --install failed with exit code $LASTEXITCODE" }

# The staged tree must start on a machine with nothing but Windows: check the
# executable reports its version without the developer PATH.
$cleanPath = "$env:SystemRoot\system32;$env:SystemRoot"
$savedPath = $env:Path
try {
    $env:Path = $cleanPath
    $reported = (& (Join-Path $Stage 'bin\Saga.exe') --version | Out-String).Trim()
} finally {
    $env:Path = $savedPath
}
# Local builds report "<ver>-dev+<commit>"; release builds exactly "<ver>".
if ($reported -ne "Saga $Version" -and -not $reported.StartsWith("Saga $Version-dev")) {
    throw "Staged Saga.exe printed '$reported', expected 'Saga $Version'."
}

$Zip = Join-Path $Dist "$Name.zip"
if (Test-Path $Zip) { Remove-Item -Force $Zip }
Write-Host "> zip $Zip"
Compress-Archive -Path $Stage -DestinationPath $Zip

if ($Iscc) {
    $Script = Join-Path $Root 'Tools\Packaging\Windows\Saga.iss'
    Write-Host "> $Iscc $Script"
    & $Iscc "/DSagaVersion=$Version" "/DSourceDir=$Stage" "/DOutputDir=$Dist" $Script
    if ($LASTEXITCODE -ne 0) { throw "ISCC failed with exit code $LASTEXITCODE" }
}

Write-Host "Packages in $Dist"
