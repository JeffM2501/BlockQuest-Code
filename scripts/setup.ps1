# One-time / after-clean setup: checks prerequisites, recreates cache/ layout, fetches tools
# that are not committed (DXC shader compiler), then compiles shaders.
#   scripts\setup.ps1 [-SkipShaders]
param([switch]$SkipShaders)
. "$PSScriptRoot\common.ps1"

$DxcVersion = 'v1.9.2609'
$DxcZip = 'dxc_2026_09_29.zip'
$ok = $true
function Check([string]$what, [bool]$pass, [string]$fix) {
    if ($pass) { Write-Host "  [ok]   $what" } else { Write-Host "  [FAIL] $what -> $fix" -ForegroundColor Red; $script:ok = $false }
}

Write-Host "BlockQuest setup"
Write-Host "  workspace: $Workspace"
Check 'premake5 (code/tools/premake)' (Test-Path $Premake) 'restore code/tools/premake/windows/premake5.exe from git'
Check 'assets/ folder' (Test-Path (Join-Path $AssetsDir 'data\game.json')) 'clone the assets repo next to code/ (with git lfs)'
Check 'git-lfs' ([bool](Get-Command git-lfs -ErrorAction SilentlyContinue)) 'install Git LFS (https://git-lfs.com)'
try { $null = Get-MSBuild; Check 'Visual Studio 2026/2022 (MSBuild, C++)' $true '' }
catch { Check 'Visual Studio 2026/2022 (MSBuild, C++)' $false $_.Exception.Message }
Check 'SDL3 (code/external/SDL3)' (Test-Path (Join-Path $CodeDir 'external\SDL3\lib\x64\SDL3.dll')) 'restore code/external/SDL3 from git'

foreach ($sub in 'build', 'shaders', 'packs', 'logs', 'tools') { New-Item -ItemType Directory -Force (Join-Path $CacheDir $sub) | Out-Null }
Set-Content -Path (Join-Path $CacheDir 'README.txt') -Value @(
    'BlockQuest cache/ - generated data only (build output, compiled shaders, cooked packs, tools, logs).',
    'Not under version control. Safe to delete at any time; code/scripts/setup.ps1 regenerates it.')
Check 'cache/ layout' $true ''

$dxcDir = Join-Path $CacheDir 'tools\dxc'
if (-not (Test-Path (Join-Path $dxcDir 'dxc.exe'))) {
    $url = "https://github.com/microsoft/DirectXShaderCompiler/releases/download/$DxcVersion/$DxcZip"
    Write-Host "  fetching DXC $DxcVersion from $url"
    $dl = Join-Path $CacheDir 'tools\_download'
    New-Item -ItemType Directory -Force $dl | Out-Null
    $zip = Join-Path $dl $DxcZip
    Invoke-WebRequest -Uri $url -OutFile $zip -UseBasicParsing
    Expand-Archive -Path $zip -DestinationPath (Join-Path $dl 'dxc') -Force
    New-Item -ItemType Directory -Force $dxcDir | Out-Null
    Copy-Item (Join-Path $dl 'dxc\bin\x64\*') $dxcDir
    Copy-Item (Join-Path $dl 'dxc\LICEN*') $dxcDir
    Remove-Item -Recurse -Force $dl
}
Check "DXC shader compiler (cache/tools/dxc)" (Test-Path (Join-Path $dxcDir 'dxc.exe')) 'see docs/SHADERS.md'

if (-not $ok) { throw "Setup found problems (see above)." }
if (-not $SkipShaders) { & "$PSScriptRoot\compile_shaders.ps1" }
Write-Host "Setup complete. Next: scripts\build.ps1"
