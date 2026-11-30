# Generate the Visual Studio solution into ../cache/build.
#   scripts\generate.ps1 [-Action vs2026|vs2022]
param([string]$Action = '')
. "$PSScriptRoot\common.ps1"

if (-not $Action) { $Action = Get-VsAction }
Push-Location $CodeDir
try {
    & $Premake --file=premake5.lua "--cache-dir=$CacheDir" $Action
    if ($LASTEXITCODE -ne 0) { throw "premake failed ($LASTEXITCODE)" }
    Write-Host "Solution: $(Join-Path $BuildDir 'BlockQuest.sln*')"
} finally { Pop-Location }
