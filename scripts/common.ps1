# Shared helpers for BlockQuest PowerShell scripts. Dot-source: . "$PSScriptRoot\common.ps1"
$ErrorActionPreference = 'Stop'

$script:CodeDir   = (Resolve-Path "$PSScriptRoot\..").Path
$script:Workspace = (Resolve-Path "$CodeDir\..").Path
$script:AssetsDir = Join-Path $Workspace 'assets'
$script:CacheDir  = if ($env:BQ_CACHE_DIR) { $env:BQ_CACHE_DIR } else { Join-Path $Workspace 'cache' }
$script:BuildDir  = Join-Path $CacheDir 'build'
$script:Premake   = Join-Path $CodeDir 'tools\premake\windows\premake5.exe'

function Get-MSBuild {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found - install Visual Studio 2026 (or 2022) with the C++ workload." }
    $msbuild = & $vswhere -latest -prerelease -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
    if (-not $msbuild) { throw "MSBuild not found via vswhere." }
    return $msbuild
}

# Picks the premake action for the newest installed Visual Studio.
function Get-VsAction {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $ver = & $vswhere -latest -prerelease -products * -property catalog_productLineVersion
    switch ($ver) { '2026' { 'vs2026' } '18' { 'vs2026' } '2022' { 'vs2022' } default { 'vs2026' } }
}

function Get-BinDir([string]$Config, [string]$Project) {
    Join-Path $BuildDir "bin\$Config-x64\$Project"
}
