# Build (optional) and run the Tests target. Extra args go to doctest, e.g. -- -tc="*VFS*"
#   scripts\run_tests.ps1 [-Config Debug|Dev|Release] [-NoBuild] [-Parallel N] [doctest args...]
# -Parallel N runs N test files at a time, each in a process of its own (6 takes about 7 minutes).
param(
    [ValidateSet('Debug', 'Dev', 'Release')][string]$Config = 'Debug',
    [switch]$NoBuild,
    [int]$Parallel = 0,
    [Parameter(ValueFromRemainingArguments)][string[]]$Rest = @()
)
. "$PSScriptRoot\common.ps1"
if (-not $NoBuild) { & "$PSScriptRoot\build.ps1" -Config $Config -Target Tests,Editor }
$exe = Join-Path (Get-BinDir $Config 'Tests') 'Tests.exe'
# Our exes log warnings to stderr; in PowerShell 5.1 that must not count as a script error.
$ErrorActionPreference = 'Continue'
if ($Parallel -gt 0 -and $Rest.Count -eq 0) {
    # Each file has its own temporary folder, so tests that name files alike don't meet.
    $logs = Join-Path $CacheDir "logs\tests-$PID"
    $waiting = [Collections.Queue]@(Get-ChildItem (Join-Path $CodeDir 'src\tests') -Filter 'test_*.cpp' | ForEach-Object Name)
    $total = $waiting.Count; $running = @(); $failed = @(); $passed = 0
    $oldTemp = $env:TEMP, $env:TMP
    while ($waiting.Count -or $running.Count) {
        while ($waiting.Count -and $running.Count -lt $Parallel) {
            $file = $waiting.Dequeue()
            $env:TEMP = $env:TMP = (New-Item -ItemType Directory -Force (Join-Path $logs "tmp\$file")).FullName
            $log = Join-Path $logs "$file.txt"
            $p = Start-Process $exe -ArgumentList "-sf=*$file" -WorkingDirectory $CodeDir -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
            $null = $p.Handle # or ExitCode stays empty
            $running += [pscustomobject]@{ File = $file; Process = $p; Log = $log; Since = Get-Date }
        }
        Start-Sleep -Milliseconds 200
        foreach ($r in @($running)) {
            $late = -not $r.Process.HasExited -and ((Get-Date) - $r.Since).TotalMinutes -gt 15
            if ($late) { $r.Process.Kill(); $r.Process.WaitForExit() }
            if (-not $r.Process.HasExited) { continue }
            $running = @($running | Where-Object { $_ -ne $r })
            # A program the test left running may still hold the log: read it anyway.
            $reader = New-Object IO.StreamReader ([IO.File]::Open($r.Log, 'Open', 'Read', 'ReadWrite, Delete'))
            $text = $reader.ReadToEnd(); $reader.Close()
            if ($text -match 'test cases:\s*\d+\s*\|\s*(\d+) passed') { $passed += [int]$Matches[1] }
            if ($late -or $r.Process.ExitCode -ne 0) {
                $failed += $r.File
                Write-Host "FAILED: $($r.File)$(if ($late) { ' (stopped after 15 minutes)' }), see $($r.Log)" -ForegroundColor Red
                $text -split "`r?`n" | Select-String 'ERROR|FATAL' -Context 0, 4 | Select-Object -First 5 | ForEach-Object { Write-Host $_ }
            }
        }
    }
    $env:TEMP, $env:TMP = $oldTemp
    Write-Host "$passed cases passed in $total files; $($failed.Count) file(s) failed"
    $code = if ($failed.Count) { 1 } else { 0 }
    if ($code -eq 0) { Remove-Item $logs -Recurse -Force -ErrorAction SilentlyContinue }
}
else {
    & $exe @Rest
    $code = $LASTEXITCODE
}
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
