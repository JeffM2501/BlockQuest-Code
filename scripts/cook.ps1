# Pack assets/ into cache/packs/game.bqpak for Release builds (docs/VFS_AND_ASSETS.md).
#   scripts\cook.ps1 [-Config Release|Dev|Debug]
# build.ps1 -Config Release runs this after building. Re-run it after editing assets if you run
# Release binaries (they read only the pack unless given --loose-assets).
param([ValidateSet('Debug', 'Dev', 'Release')][string]$Config = 'Release')
. "$PSScriptRoot\common.ps1"

$cooker = Join-Path (Get-BinDir $Config 'Cooker') 'Cooker.exe'
if (-not (Test-Path $cooker)) { throw "No Cooker.exe for $Config - run scripts\build.ps1 -Config $Config" }
& $cooker
if ($LASTEXITCODE -ne 0) { throw "Cook failed ($LASTEXITCODE)" }
