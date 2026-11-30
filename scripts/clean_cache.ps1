# Delete everything in cache/ (build output, shaders, packs, tools, logs). Safe by design:
# scripts\setup.ps1 + scripts\build.ps1 regenerate it all.
#   scripts\clean_cache.ps1 [-KeepTools]
param([switch]$KeepTools)
. "$PSScriptRoot\common.ps1"
if (-not (Test-Path $CacheDir)) { Write-Host "Nothing to clean."; return }
Get-ChildItem $CacheDir -Force | Where-Object { -not ($KeepTools -and $_.Name -eq 'tools') } |
    Remove-Item -Recurse -Force
Write-Host "Cleaned $CacheDir$(if ($KeepTools) { ' (kept tools/)' })"
