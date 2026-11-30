# Build (optional) and run the Tests target. Extra args go to doctest, e.g. -- -tc="*VFS*"
#   scripts\run_tests.ps1 [-Config Debug|Dev|Release] [-NoBuild] [doctest args...]
param(
    [ValidateSet('Debug', 'Dev', 'Release')][string]$Config = 'Debug',
    [switch]$NoBuild,
    [Parameter(ValueFromRemainingArguments)][string[]]$Rest = @()
)
. "$PSScriptRoot\common.ps1"
if (-not $NoBuild) { & "$PSScriptRoot\build.ps1" -Config $Config -Target Tests }
$exe = Join-Path (Get-BinDir $Config 'Tests') 'Tests.exe'
# Our exes log warnings to stderr; in PowerShell 5.1 that must not count as a script error.
$ErrorActionPreference = 'Continue'
& $exe @Rest
exit $LASTEXITCODE
