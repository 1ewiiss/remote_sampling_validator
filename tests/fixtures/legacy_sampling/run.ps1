<#
.SYNOPSIS
Runs the legacy sampling regression tests from an x64 MSVC developer shell.
#>
param(
    [Parameter(Mandatory)][string]$QtRoot,
    [Parameter(Mandatory)][string]$VcpkgTripletDirectory,
    [string]$OutputDirectory = "out/legacy-sampling-tests"
)

$ErrorActionPreference = 'Stop'
$repository = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../../..')).ProviderPath
$qt = (Resolve-Path -LiteralPath $QtRoot).ProviderPath
$vcpkg = (Resolve-Path -LiteralPath $VcpkgTripletDirectory).ProviderPath
$compiler = (Get-Command cl.exe -ErrorAction Stop).Source
$output = Join-Path $repository $OutputDirectory
New-Item -ItemType Directory -Path $output -Force | Out-Null
$core = Join-Path $repository 'src/core'
$sources = @('accuracy_calculator', 'atomic_output', 'batch_job', 'batch_report_generator', 'dataset_inspector',
    'raster_batch_processor', 'vector_batch_processor', 'report_exporter', 'sample_csv_stream', 'sample_io', 'cluster_layer', 'cluster_sampling', 'core_types', 'crs_service', 'raster_reader', 'sampling_engine',
    'simple_random_sampling', 'strata_layer', 'stratified_sampling', 'systematic_sampling', 'vector_reader') |
    ForEach-Object { Join-Path $core "$_.cc" }
$originalPath = $env:PATH
$originalGdalData = $env:GDAL_DATA
$originalProjData = $env:PROJ_DATA
Push-Location -LiteralPath $output
try {
    & $compiler /nologo /std:c++17 /utf-8 /EHsc /MD "/I$repository" "/I$qt/include" `
        "/I$qt/include/QtCore" "/I$qt/include/QtGui" "/I$vcpkg/include" `
        (Join-Path $PSScriptRoot 'test_sampling.cc') @sources /Fe:legacy-sampling-tests.exe `
        "$qt/lib/Qt5Core.lib" "$qt/lib/Qt5Gui.lib" "$vcpkg/lib/gdal.lib"
    if ($LASTEXITCODE -ne 0) { throw "Legacy sampling tests failed to compile ($LASTEXITCODE)" }

    $env:PATH = "$qt/bin;$vcpkg/bin;$originalPath"
    $env:GDAL_DATA = "$vcpkg/share/gdal"
    $env:PROJ_DATA = "$vcpkg/share/proj"
    & (Join-Path $output 'legacy-sampling-tests.exe')
    if ($LASTEXITCODE -ne 0) { throw "Legacy sampling tests failed ($LASTEXITCODE)" }
} finally {
    $env:PATH = $originalPath
    $env:GDAL_DATA = $originalGdalData
    $env:PROJ_DATA = $originalProjData
    Pop-Location
}
