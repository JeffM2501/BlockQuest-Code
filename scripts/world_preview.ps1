# Render a top-down map of the generated world (biomes, hill shading, POI footprints) without
# starting the game. Output: cache/debug/<Out> (PNG; use a .ppm name for a raw PPM).
#   scripts\world_preview.ps1 [-Config Dev] [-Seed 1337] [-Radius 1024] [-Scale 2] [-Center x,z] [-Out world_preview.png]
param(
    [ValidateSet('Debug', 'Dev', 'Release')][string]$Config = 'Dev',
    [string]$Seed = '',
    [int]$Radius = 1024,
    [int]$Scale = 2,
    [string]$Center = '',
    [string]$Out = 'world_preview.png'
)
. "$PSScriptRoot\common.ps1"
$exe = Join-Path (Get-BinDir $Config 'Server') 'Server.exe'
if (-not (Test-Path $exe)) { throw "Server not built for $Config - run scripts\build.ps1 -Config $Config" }
$serverArgs = @('--gen-preview', $Out, '--radius', $Radius, '--preview-scale', $Scale)
if ($Seed) { $serverArgs += @('--seed', $Seed) }
if ($Center) { $serverArgs += @('--preview-center', $Center) }
# Our exes log warnings to stderr; in PowerShell 5.1 that must not count as a script error.
$ErrorActionPreference = 'Continue'
& $exe @serverArgs
exit $LASTEXITCODE
