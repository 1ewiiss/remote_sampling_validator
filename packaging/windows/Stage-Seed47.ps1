[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$BuildDirectory,
    [Parameter(Mandatory = $true)][string]$QtBinDirectory,
    [Parameter(Mandatory = $true)][string]$VcpkgTripletDirectory,
    [Parameter(Mandatory = $true)][string]$CrtDirectory,
    [Parameter(Mandatory = $true)][string]$PythonDirectory,
    [Parameter(Mandatory = $true)][string]$ModelDirectory,
    [Parameter(Mandatory = $true)][string]$Destination
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../..')).Path
$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
$qt = (Resolve-Path -LiteralPath $QtBinDirectory).Path
$triplet = (Resolve-Path -LiteralPath $VcpkgTripletDirectory).Path
$crt = (Resolve-Path -LiteralPath $CrtDirectory).Path
$python = (Resolve-Path -LiteralPath $PythonDirectory).Path
$model = (Resolve-Path -LiteralPath $ModelDirectory).Path
$destinationPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination)
$exe = 'remote_sampling_validator.exe'

if (Test-Path -LiteralPath $destinationPath) {
    throw "Destination already exists. Choose a new directory: $destinationPath"
}
foreach ($inputDirectory in @($build, $qt, $triplet, $crt, $python, $model)) {
    if ($destinationPath.StartsWith($inputDirectory.TrimEnd('\', '/') + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw "Destination must be outside input directory: $inputDirectory"
    }
}
foreach ($requiredFile in @(
    (Join-Path $build $exe),
    (Join-Path $build 'gdal.dll'),
    (Join-Path $qt 'windeployqt.exe'),
    (Join-Path $triplet 'share/gdal/gdalvrt.xsd'),
    (Join-Path $triplet 'share/proj/proj.db'),
    (Join-Path $crt 'msvcp140.dll'),
    (Join-Path $crt 'vcruntime140_1.dll'),
    (Join-Path $python 'python.exe'),
    (Join-Path $python 'python310.dll'),
    (Join-Path $python 'LICENSE_PYTHON.txt'),
    (Join-Path $model 'manifest.json')
)) {
    if (-not (Test-Path -LiteralPath $requiredFile -PathType Leaf)) {
        throw "Missing release input: $requiredFile"
    }
}

$manifestPath = Join-Path $model 'manifest.json'
$manifest = Get-Content -LiteralPath $manifestPath -Encoding UTF8 -Raw | ConvertFrom-Json
if ($manifest.schema_version -ne 1 -or $manifest.seed47_checkpoint.seed -ne 47 -or
    $manifest.seed47_checkpoint.training_episodes -ne 30400) {
    throw "Expected a Seed 47 checkpoint 30400 handoff: $manifestPath"
}

$release = [IO.Directory]::CreateDirectory($destinationPath).FullName
$releaseExe = Join-Path $release $exe
Copy-Item -LiteralPath (Join-Path $build $exe) -Destination $releaseExe
Get-ChildItem -LiteralPath $build -File -Filter '*.dll' | Copy-Item -Destination $release
Get-ChildItem -LiteralPath $crt -File -Filter '*.dll' | Copy-Item -Destination $release
foreach ($directory in @('gdal', 'proj')) {
    Copy-Item -LiteralPath (Join-Path $triplet "share/$directory") -Destination $release -Recurse
}

$previousPath = $env:PATH
try {
    $env:PATH = "$qt;$previousPath"
    & (Join-Path $qt 'windeployqt.exe') --release --no-compiler-runtime --no-patchqt $releaseExe
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath (Join-Path $release 'platforms/qwindows.dll'))) {
        throw 'Qt release deployment failed.'
    }
} finally {
    $env:PATH = $previousPath
}
@('[Paths]', 'Prefix=.', 'Plugins=.') | Set-Content -LiteralPath (Join-Path $release 'qt.conf') -Encoding Ascii

$worker = [IO.Directory]::CreateDirectory((Join-Path $release 'python/seed47')).FullName
$workerSource = Join-Path $repo 'python/seed47'
Get-ChildItem -LiteralPath $workerSource -File -Filter '*.py' | Copy-Item -Destination $worker
$lockfile = Join-Path $worker 'requirements-lock.txt'
Copy-Item -LiteralPath (Join-Path $workerSource 'requirements-lock.txt') -Destination $lockfile

# Copy the interpreter runtime, omitting conda metadata, scripts, caches and configuration.
$privatePython = [IO.Directory]::CreateDirectory((Join-Path $release 'runtime/python')).FullName
foreach ($file in @('python.exe', 'LICENSE_PYTHON.txt')) {
    Copy-Item -LiteralPath (Join-Path $python $file) -Destination $privatePython
}
Get-ChildItem -LiteralPath $python -File -Filter '*.dll' | Copy-Item -Destination $privatePython
foreach ($directory in @('DLLs', 'Lib', 'Library/bin')) {
    $source = Join-Path $python $directory
    if (-not (Test-Path -LiteralPath $source -PathType Container)) {
        throw "Missing private Python directory: $source"
    }
    & robocopy.exe $source (Join-Path $privatePython $directory) /E /XJ /R:1 /W:1 /NFL /NDL /NJH /NJS /NP /XD __pycache__ /XF *.pyc *.pdb *.whl
    if ($LASTEXITCODE -ge 8) {
        throw "Failed to copy private Python directory: $source (robocopy exit $LASTEXITCODE)"
    }
}
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'sitecustomize.py') -Destination (Join-Path $privatePython 'Lib/site-packages')

$modelTarget = [IO.Directory]::CreateDirectory((Join-Path $release 'models/Seed47_Model_Handoff')).FullName
foreach ($entry in $manifest.files) {
    $relativePath = [string]$entry.path
    if ([IO.Path]::IsPathRooted($relativePath) -or ($relativePath -split '[\\/]') -contains '..') {
        throw "Invalid relative path in the model manifest: $relativePath"
    }
    $source = Get-Item -LiteralPath (Join-Path $model $relativePath)
    if ($source.Length -ne $entry.size_bytes -or
        (Get-FileHash -LiteralPath $source.FullName -Algorithm SHA256).Hash -ne $entry.sha256) {
        throw "Model manifest size or SHA-256 mismatch: $relativePath"
    }
    $target = Join-Path $modelTarget $relativePath
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target))
    Copy-Item -LiteralPath $source.FullName -Destination $target
}
Copy-Item -LiteralPath $manifestPath -Destination $modelTarget

$versionCheck = @'
from importlib.metadata import version
from pathlib import Path
import platform
import sys

actual = (platform.system(), platform.machine(), platform.python_version())
if actual != ('Windows', 'AMD64', '3.10.19'):
    raise SystemExit(f'Unexpected private Python: {actual}')
for line in Path(sys.argv[1]).read_text(encoding='utf-8').splitlines():
    if '==' in line and not line.startswith('#'):
        name, expected = line.split('==', 1)
        if version(name) != expected:
            raise SystemExit(f'{name}: expected {expected}, found {version(name)}')
torch_version = version('torch')
if torch_version != '2.11.0+cu128':
    raise SystemExit(f'Unexpected torch: {torch_version}')

import pyproj
import rasterio

if rasterio.crs.CRS.from_epsg(32647).to_epsg() != 32647 or pyproj.CRS.from_epsg(32647).to_epsg() != 32647:
    raise SystemExit('Private Python cannot resolve the evaluation CRS')
'@
& (Join-Path $privatePython 'python.exe') -I -B -c $versionCheck $lockfile
if ($LASTEXITCODE -ne 0) {
    throw 'Private Python does not match the Seed 47 lockfile.'
}
& (Join-Path $privatePython 'python.exe') -I -B -m pip check
if ($LASTEXITCODE -ne 0) {
    throw 'Private Python has inconsistent package dependencies.'
}

Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'Start-Seed47.cmd') -Destination $release
Write-Output "Staged Windows x64 package: $release"
