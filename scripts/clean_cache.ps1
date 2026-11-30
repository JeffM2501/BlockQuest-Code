# Delete everything in cache/ (build output, shaders, packs, tools, logs). Safe by design:
# scripts\setup.ps1 + scripts\build.ps1 regenerate it all.
#   scripts\clean_cache.ps1 [-KeepTools]
# Files locked by another process (typically Visual Studio's cache\build\.vs index while the
# solution is open) are skipped with a warning instead of aborting the clean.
param([switch]$KeepTools)
. "$PSScriptRoot\common.ps1"
if (-not (Test-Path $CacheDir)) { Write-Host "Nothing to clean."; return }
$locked = 0
Get-ChildItem $CacheDir -Force | Where-Object { -not ($KeepTools -and $_.Name -eq 'tools') } | ForEach-Object {
    Remove-Item $_.FullName -Recurse -Force -ErrorAction SilentlyContinue -ErrorVariable failed
    $locked += $failed.Count
}
$suffix = if ($KeepTools) { ' (kept tools/)' } else { '' }
if ($locked -gt 0) {
    Write-Warning "$locked item(s) were in use and were left behind (close Visual Studio to remove cache\build\.vs)."
}
Write-Host "Cleaned $CacheDir$suffix"
