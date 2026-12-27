# Stage 2 load test: dedicated server + N simulated players (Bots) + optionally a real client that
# orbits the bot crowd and records frame times. Writes cache/logs/loadtest_stage2.txt with PASS/FAIL
# against the targets in assets/data/game.json ("load_test"). See docs/LOAD_TESTING.md.
#   scripts\run_load_test.ps1 [-Bots 128] [-Seconds 120] [-Config Release] [-WithClient] [-StreamFull] [-Gather] [-DemoGear] [-Combat] [-Dungeon] [-Master]
# Stage 3: -Gather makes bots walk to resource nodes and gather them (actions, gather timers,
# BlockUpdate fan-out, regrow); -DemoGear dresses every player in a full gear set (appearance data).
# Stage 4: -Combat builds the combat arena plus a ring of creatures, and bots pick a class and fight
# them (casts, projectiles, statuses, combat events, creature AI). Stage 14: all four classes, from
# level 10; Rogues hide every 20 s (the server CSV's hidden_players).
# Stage 5: -Dungeon puts a crypt portal near spawn; every other bot walks into it (portal groups of up
# to 5 share an instance) and fights there, the rest fight in the overworld.
# Stage 6A: -Social makes bots form parties of four, chat and trade. -Restart stops the server
# halfway (a clean shutdown that saves everything), starts it again on the same data folder, and the
# bots reconnect and check they kept their level, gold and items. Every run uses a fresh data folder.
# Stage 12: -Community puts the first 100 bots in one company as they log in, fills friend lists
# (each befriends the next 100), and has bots ask /who and mail each other (free, from anywhere).
# Stage 13: -Market starts the server with 10 000 listings and lets bots use the market from
# anywhere; bots search, list, buy, and race 16 at a time for one listing.
# Stage 15: -WorldBoss (implies -Combat, characters at level 30) raises the first world boss 25 m
# from spawn 30 s in, and again 60 s after each kill; the hub crowd fights it. The server summary
# adds a world boss line: rises, kills, fighters, and the tick while it is up.
# Stage 16: -Master starts a local Master Server (master_server/, with its dev login and a database
# of its own) and every bot signs in through it: the server runs --auth master. Needs Python with
# master_server\requirements.txt: master_server\.venv (start_master_server.bat makes it), or -MasterPython.
param(
    [int]$Bots = 128,
    [int]$Seconds = 120,
    [ValidateSet('Debug', 'Dev', 'Release')][string]$Config = 'Release',
    [switch]$WithClient,
    [switch]$StreamFull,
    [switch]$Gather,
    [switch]$DemoGear,
    [switch]$Combat,
    [switch]$Dungeon,
    [switch]$Social,
    [switch]$Restart,
    [switch]$Community,
    [switch]$Market,
    [switch]$WorldBoss,
    [switch]$Master,
    [string]$MasterPython = '',
    [int]$MasterPort = 18080,
    # Stage 6B: the Stage 6 gate. 128 bots for 10 minutes with everything on, a restart halfway, and
    # an observer client running the game UI. Also writes cache/logs/loadtest_stage6.txt.
    [switch]$Final,
    [switch]$NoClient, # -Final without the observer client window (headless machines)
    # Stage 7: the observer renders and measures as usual but its window is never shown (someone is
    # using the desktop, or a remote session).
    [switch]$HiddenClient,
    [int]$Port = 27015,
    [int]$Warmup = 20
)
if ($WorldBoss) { $Combat = $true }
if ($Final) {
    $Bots = 128; $Seconds = 600
    $Combat = $true; $Dungeon = $true; $Social = $true; $Restart = $true; $WithClient = -not $NoClient
}
. "$PSScriptRoot\common.ps1"
$server = Join-Path (Get-BinDir $Config 'Server') 'Server.exe'
$botsExe = Join-Path (Get-BinDir $Config 'Bots') 'Bots.exe'
$client = Join-Path (Get-BinDir $Config 'Client') 'Client.exe'
foreach ($exe in $server, $botsExe) { if (-not (Test-Path $exe)) { throw "$exe missing - run scripts\build.ps1 -Config $Config" } }
if ($WithClient -and -not (Test-Path $client)) { throw "$client missing - run scripts\build.ps1 -Config $Config" }

$logs = Join-Path $CacheDir 'logs'
New-Item -ItemType Directory -Force $logs | Out-Null
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$prefix = Join-Path $logs "loadtest-$stamp"
$ErrorActionPreference = 'Continue'

# The DoD is N bots *plus* real clients, so leave room above the bot count.
$firstRun = if ($Restart) { [int]($Seconds / 2) } else { $Seconds + 15 }
$serverArgs = @('--no-console', '--bind', '127.0.0.1', '--port', $Port, '--start-place', 'origin', '--allow-debug-spawn', '--plan-debug-spawns', 700, '--run-seconds', $firstRun, '--no-legacy-import',
    '--max-players', ($Bots + 8), '--data-dir', "$prefix-data",
    '--stats-warmup', $Warmup, '--stats-csv', "$prefix-server.csv", '--summary-out', "$prefix-server-summary.txt")
if ($StreamFull) { $serverArgs += '--stream-full' }
if ($Gather) { $serverArgs += '--starter-kit' }
if ($DemoGear) { $serverArgs += '--demo-gear' }
# Stage 14: characters start at level 10, so classes have their kits and Rogues can hide.
if ($Combat) { $serverArgs += @('--combat-arena', '--arena-creatures', 40, '--start-level', $(if ($WorldBoss) { 30 } else { 10 })) }
if ($WorldBoss) { $serverArgs += @('--world-boss-load', '--no-wandering-mobs') }
if ($Dungeon) { $serverArgs += @('--dungeon-portal', 'crypt') }
if ($Community) { $serverArgs += '--community-load' }
if ($Market) { $serverArgs += '--market-load'; if (-not $Gather) { $serverArgs += '--starter-kit' } }

$masterProc = $null
$masterUrl = "http://127.0.0.1:$MasterPort"
$savedEnv = @{}
function Stop-Master {
    if ($script:masterProc -and -not $script:masterProc.HasExited) { Stop-Process -Id $script:masterProc.Id -Force -Confirm:$false }
    foreach ($k in $savedEnv.Keys) { [Environment]::SetEnvironmentVariable($k, $savedEnv[$k], 'Process') }
}
if ($Master) {
    $masterDir = Join-Path $CodeDir 'master_server'
    if (-not $MasterPython) { $MasterPython = Join-Path $masterDir '.venv\Scripts\python.exe' }
    if (-not (Test-Path $MasterPython)) { throw "$MasterPython missing - run master_server\start_master_server.bat once, or pass -MasterPython" }
    # Its settings, for this run only (a .env there doesn't override these).
    foreach ($kv in @(@('DB_PATH', "$prefix-master.db"), @('BASE_URL', $masterUrl), @('ALLOW_DEV_LOGIN', 'true'), @('PYTHONDONTWRITEBYTECODE', '1'), @('BQ_SERVER_SECRET', ''))) {
        $savedEnv[$kv[0]] = [Environment]::GetEnvironmentVariable($kv[0], 'Process')
        [Environment]::SetEnvironmentVariable($kv[0], $kv[1], 'Process')
    }
    Push-Location $masterDir
    $issued = (& $MasterPython manage_servers.py add --id srv_loadtest --label 'Load test') -join "`n"
    Pop-Location
    $secret = [regex]::Match($issued, 'BQ_SERVER_SECRET=(\S+)').Groups[1].Value
    if (-not $secret) { Stop-Master; throw "the Master Server issued no secret: $issued" }
    $env:BQ_SERVER_SECRET = $secret
    $masterProc = Start-Process $MasterPython -ArgumentList @('-m', 'uvicorn', 'main:app', '--host', '127.0.0.1', '--port', $MasterPort, '--log-level', 'warning') `
        -WorkingDirectory $masterDir -PassThru -NoNewWindow -RedirectStandardOutput "$prefix-master.log" -RedirectStandardError "$prefix-master.err.log"
    $up = $false
    for ($i = 0; $i -lt 60 -and -not $up -and -not $masterProc.HasExited; $i++) {
        try { $up = (Invoke-RestMethod "$masterUrl/health" -TimeoutSec 2).status -eq 'ok' } catch { Start-Sleep -Milliseconds 250 }
    }
    if (-not $up -or $masterProc.HasExited) { Stop-Master; throw "the Master Server didn't start - see $prefix-master.err.log" }
    $serverArgs += @('--master-url', $masterUrl)
}
try {
$srv = Start-Process $server -ArgumentList $serverArgs -PassThru -NoNewWindow `
    -RedirectStandardOutput "$prefix-server.log" -RedirectStandardError "$prefix-server.err.log"
Start-Sleep -Seconds 2

$botArgs = @('--count', $Bots, '--connect', "127.0.0.1:$Port", '--seconds', $Seconds, '--summary-out', "$prefix-bots-summary.txt")
if ($Gather) { $botArgs += '--gather' }
if ($Combat) { $botArgs += '--combat' }
if ($Dungeon) { $botArgs += '--dungeon' }
if ($Social) { $botArgs += '--social' }
if ($Community) { $botArgs += '--community' }
if ($Market) { $botArgs += '--market' }
if ($Restart) { $botArgs += '--reconnect' }
if ($Master) { $botArgs += @('--master-url', $masterUrl) }
$bot = Start-Process $botsExe -ArgumentList $botArgs -PassThru -NoNewWindow `
    -RedirectStandardOutput "$prefix-bots.log" -RedirectStandardError "$prefix-bots.err.log"

$cli = $null
if ($WithClient) {
    Start-Sleep -Seconds 5
    # With a restart the observer watches the first half (it doesn't reconnect).
    $observe = if ($Restart) { [Math]::Max(20, $firstRun - 30) } else { [Math]::Max(20, $Seconds - 50) }
    $cliArgs = @('--connect', "127.0.0.1:$Port", '--name', 'observer', '--bench-observe', $observe,
        '--bench-summary', "$prefix-client-summary.txt", '--bench-out', 'bench_stage2_observer.txt', '--hide-overlay')
    if ($HiddenClient) { $cliArgs += '--hidden' }
    $cliArgs += @('--known-servers', "$prefix-known-servers.txt") # every run's server has a new key
    if ($Master) {
        $login = Invoke-RestMethod "$masterUrl/auth/dev/login" -Method Post -ContentType 'application/json' -Body '{"user_id":"observer","display_name":"observer"}'
        $cliArgs += @('--session-token', $login.token)
    }
    $cli = Start-Process $client -ArgumentList $cliArgs -PassThru `
        -RedirectStandardOutput "$prefix-client.log" -RedirectStandardError "$prefix-client.err.log"
}
Write-Host "Load test running: $Bots bots for $Seconds s ($Config$(if ($StreamFull) { ', stream-full' })$(if ($WithClient) { ', with observer client' })$(if ($Restart) { ', restart halfway' })). Logs: $prefix-*"
if ($Restart) {
    # Second half: the same world and database, a fresh server process.
    $srv.WaitForExit()
    $second = $serverArgs.Clone()
    $second[[array]::IndexOf($second, '--run-seconds') + 1] = $Seconds - $firstRun + 15
    $second[[array]::IndexOf($second, '--stats-csv') + 1] = "$prefix-server2.csv"
    $second[[array]::IndexOf($second, '--summary-out') + 1] = "$prefix-server2-summary.txt"
    $second[[array]::IndexOf($second, '--stats-warmup') + 1] = 10
    $srv = Start-Process $server -ArgumentList $second -PassThru -NoNewWindow `
        -RedirectStandardOutput "$prefix-server2.log" -RedirectStandardError "$prefix-server2.err.log"
}
$bot.WaitForExit()
if ($cli) { $cli.WaitForExit() }
$srv.WaitForExit()
} finally { Stop-Master }

$report = [System.Text.StringBuilder]::new()
[void]$report.AppendLine("BlockQuest Stage 2 load test - $stamp")
[void]$report.AppendLine("$Bots bots, $Seconds s, $Config build, stream $(if ($StreamFull) { 'FULL' } else { 'hybrid' })$(if ($WithClient) { ', observer client' })$(if ($Master) { ', signed in through a local Master Server' })")
[void]$report.AppendLine('')
$fail = 0
foreach ($part in @('server', 'server2', 'bots', 'client')) {
    if ($part -eq 'server2' -and -not $Restart) { continue }
    $f = "$prefix-$part-summary.txt"
    if (Test-Path $f) {
        $text = Get-Content $f -Raw
        [void]$report.AppendLine($text.TrimEnd())
        [void]$report.AppendLine('')
        if ($part -ne 'client') { $fail += ([regex]::Matches($text, '(?m)^FAIL')).Count }
    } elseif ($part -ne 'client' -or $WithClient) {
        [void]$report.AppendLine("($part summary missing - see $prefix-$part.log)")
        $fail++
    }
}
if ($WithClient -and (Test-Path "$prefix-client-summary.txt")) {
    $c = Get-Content "$prefix-client-summary.txt" -Raw
    $target = 16.7
    $seen = [regex]::Match($c, 'avg ([\d.]+) players drawn')
    $minSeen = [Math]::Min(32, [int]($Bots / 4))
    if (-not $seen.Success -or [double]$seen.Groups[1].Value -lt $minSeen) {
        $fail++
        [void]$report.AppendLine("FAIL observer client did not see the bot crowd (avg players drawn $(if ($seen.Success) { $seen.Groups[1].Value } else { '?' }), need >= $minSeen)")
    }
    $m = [regex]::Match($c, 'p99 ([\d.]+) ms')
    if ($m.Success) {
        $p99 = [double]$m.Groups[1].Value
        $ok = $p99 -le $target
        if (-not $ok) { $fail++ }
        [void]$report.AppendLine("$(if ($ok) { 'PASS' } else { 'FAIL' }) client p99 frame time $p99 ms with the bot crowd in view (target <= $target)")
    }
}
[void]$report.AppendLine('')
if ($StreamFull) {
    # Worst-case measurement of the full-data path (ADR-0009): reported, not judged.
    [void]$report.AppendLine("RESULT: INFORMATIONAL (stream-full worst case; $fail target(s) exceeded)")
    $fail = 0
} else {
    [void]$report.AppendLine($(if ($fail -eq 0) { 'RESULT: PASS' } else { "RESULT: FAIL ($fail target(s) missed)" }))
}
$out = Join-Path $logs $(if ($StreamFull) { 'loadtest_stage2_streamfull.txt' } else { 'loadtest_stage2.txt' })
[System.IO.File]::WriteAllText($out, $report.ToString())
if ($Final) { [System.IO.File]::WriteAllText((Join-Path $logs 'loadtest_stage6.txt'), $report.ToString()) }
Get-Content $out
exit $(if ($fail -eq 0) { 0 } else { 1 })
