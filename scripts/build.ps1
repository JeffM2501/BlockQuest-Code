# Build BlockQuest with MSBuild (regenerates projects first).
#   scripts\build.ps1 [-Config Debug|Dev|Release] [-Target Shared,Server,Client,Tests] [-NoGenerate]
param(
    [ValidateSet('Debug', 'Dev', 'Release')][string]$Config = 'Debug',
    [string[]]$Target = @(),
    [switch]$NoGenerate
)
. "$PSScriptRoot\common.ps1"

if (-not $NoGenerate) { & "$PSScriptRoot\generate.ps1" }
$sln = Get-ChildItem $BuildDir -Filter 'BlockQuest.sln*' | Select-Object -First 1
if (-not $sln) { throw "No solution in $BuildDir - run scripts\generate.ps1" }

$msbuild = Get-MSBuild
$msArgs = @($sln.FullName, "/p:Configuration=$Config", '/p:Platform=x64', '/m', '/nologo', '/v:minimal')
if ($Target.Count -gt 0) { $msArgs += "/t:$($Target -join ';')" }
& $msbuild @msArgs
if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }
Write-Host "Build OK ($Config) -> $(Join-Path $BuildDir "bin\$Config-x64")"
# Release binaries read assets from the cooked pack: refresh it with every Release build.
if ($Config -eq 'Release' -and ($Target.Count -eq 0 -or ($Target -join ',') -match 'Cooker')) { & "$PSScriptRoot\cook.ps1" -Config Release }
