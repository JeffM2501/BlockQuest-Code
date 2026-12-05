# Build (optional) and run the Tests target. Extra args go to doctest, e.g. -- -tc="*VFS*"
#   scripts\run_tests.ps1 [-Config Debug|Dev|Release] [-NoBuild] [doctest args...]
param(
    [ValidateSet('Debug', 'Dev', 'Release')][string]$Config = 'Debug',
    [switch]$NoBuild,
    [Parameter(ValueFromRemainingArguments)][string[]]$Rest = @()
)
. "$PSScriptRoot\common.ps1"
if (-not $NoBuild) { & "$PSScriptRoot\build.ps1" -Config $Config -Target Tests,Editor }
$exe = Join-Path (Get-BinDir $Config 'Tests') 'Tests.exe'
# Our exes log warnings to stderr; in PowerShell 5.1 that must not count as a script error.
$ErrorActionPreference = 'Continue'
& $exe @Rest
$code = $LASTEXITCODE
# The Editor self-test (Stage 7): one asset of each kind saved, reopened and loaded by the readers the game uses.
$editor = Join-Path (Get-BinDir $Config 'Editor') 'Editor.exe'
if ($code -eq 0 -and $Rest.Count -eq 0 -and (Test-Path $editor)) {
    if ($Config -eq 'Release') { $p = Start-Process $editor -ArgumentList '--selftest' -Wait -PassThru -NoNewWindow; $code = $p.ExitCode }
    else { & $editor --selftest; $code = $LASTEXITCODE }
    if ($code -eq 0) { Write-Host 'Editor self-test passed' } else { Write-Host 'Editor self-test FAILED' }
}
# The docs' links and anchors (Stage 8): every relative link in code/README.md and code/docs resolves.
if ($code -eq 0 -and $Rest.Count -eq 0) {
    $python = Get-Command python -ErrorAction SilentlyContinue
    if ($python) {
        & $python.Source (Join-Path $PSScriptRoot 'check_docs.py')
        $code = $LASTEXITCODE
    } else { Write-Host 'check_docs skipped: python not found' }
}
exit $code
