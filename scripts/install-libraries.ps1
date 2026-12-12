# SPDX-License-Identifier: MPL-2.0
# Puts the third-party libraries built on GitHub into this machine's Conan
# cache, so scripts\build.ps1 does not compile Qt and the rest locally.
#
#   1. GitHub > Actions > Dependencies > latest run > Artifacts:
#      download conan-libraries-windows.
#   2. scripts\install-libraries.ps1 -Archive $HOME\Downloads\conan-libraries-windows.zip
#   3. scripts\build.ps1 -Deps     # Conan now finds every package ready-made
#
# Nothing is deleted: an existing cache folder is renamed to p.before-<time>
# and can be removed by hand once the build works.
[CmdletBinding(PositionalBinding = $false)]
param(
    [Parameter(Mandatory = $true)]
    [string]$Archive
)
$ErrorActionPreference = 'Stop'

$Archive = (Resolve-Path $Archive).Path
$ConanHome = if ($env:CONAN_HOME) { $env:CONAN_HOME } else { Join-Path $HOME '.conan2' }
$Cache = Join-Path $ConanHome 'p'
$Work = Join-Path ([System.IO.Path]::GetTempPath()) ("saga-libraries-" + [guid]::NewGuid().ToString('N').Substring(0, 8))

New-Item -ItemType Directory -Force $Work | Out-Null
try {
    # A download from the Artifacts list is GitHub's zip around our zip.
    $zip = $Archive
    $listing = & tar -tf $zip
    if ($LASTEXITCODE -ne 0) { throw "Cannot read $Archive" }
    if (-not ($listing | Where-Object { $_ -like 'p/*' })) {
        $inner = $listing | Where-Object { $_ -like '*.zip' } | Select-Object -First 1
        if (-not $inner) { throw "$Archive does not contain the Conan library folder (p/)." }
        & tar -xf $zip -C $Work $inner
        if ($LASTEXITCODE -ne 0) { throw "Could not unpack $inner" }
        $zip = Join-Path $Work $inner
    }

    $needed = (Get-Item $zip).Length * 2.5
    $drive = Get-PSDrive -Name ($ConanHome.Substring(0, 1))
    if ($drive.Free -lt $needed) {
        throw ("Not enough free space on {0}: {1:N1} GB free, about {2:N1} GB needed." -f
            $drive.Name, ($drive.Free / 1GB), ($needed / 1GB))
    }

    New-Item -ItemType Directory -Force $ConanHome | Out-Null
    if (Test-Path $Cache) {
        $kept = "$Cache.before-" + (Get-Date -Format 'yyyyMMdd-HHmmss')
        Rename-Item $Cache $kept
        Write-Host "Existing cache kept as $kept (delete it yourself once the build works)."
    }
    Write-Host "Unpacking libraries into $Cache ..."
    & tar -xf $zip -C $ConanHome
    if ($LASTEXITCODE -ne 0) { throw "Unpacking failed." }

    $size = (Get-ChildItem $Cache -Recurse -File | Measure-Object Length -Sum).Sum / 1GB
    Write-Host ("Installed {0:N2} GB of libraries." -f $size)
    if (Get-Command conan -ErrorAction SilentlyContinue) {
        & conan list 'qt/*'
    }
    Write-Host "Next: scripts\build.ps1 -Deps"
}
finally {
    Remove-Item -Recurse -Force $Work -ErrorAction SilentlyContinue
}
