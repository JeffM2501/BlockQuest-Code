# Local multi-client test: starts one loopback server and N clients, each in its own window,
# with logs in cache/logs/. Close the client windows (or pass -Seconds) to finish.
#   scripts\run_multi_client.ps1 [-Count 3] [-Config Debug] [-Seconds 0]
param(
    [int]$Count = 3,
    [ValidateSet('Debug', 'Dev', 'Release')][string]$Config = 'Debug',
    [int]$Seconds = 0
)
. "$PSScriptRoot\common.ps1"
$server = Join-Path (Get-BinDir $Config 'Server') 'Server.exe'
$client = Join-Path (Get-BinDir $Config 'Client') 'Client.exe'
foreach ($exe in $server, $client) { if (-not (Test-Path $exe)) { throw "$exe missing - run scripts\build.ps1 -Config $Config" } }

$logs = Join-Path $CacheDir 'logs'
New-Item -ItemType Directory -Force $logs | Out-Null
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'

$serverArgs = @('--bind', '127.0.0.1')
if ($Seconds -gt 0) { $serverArgs += @('--run-seconds', ($Seconds + 3)) }
$srv = Start-Process $server -ArgumentList $serverArgs -PassThru -NoNewWindow `
    -RedirectStandardOutput "$logs\server-$stamp.log" -RedirectStandardError "$logs\server-$stamp.err.log"
Start-Sleep -Milliseconds 500

$clients = @()
for ($i = 1; $i -le $Count; $i++) {
    $a = @('--name', "bot$i", '--width', '640', '--height', '400', '--no-gpu-debug', '--no-capture')
    if ($Seconds -gt 0) { $a += @('--quit-after', $Seconds) }
    $clients += Start-Process $client -ArgumentList $a -PassThru `
        -RedirectStandardOutput "$logs\client$i-$stamp.log" -RedirectStandardError "$logs\client$i-$stamp.err.log"
}
Write-Host "Started server + $Count client(s). Logs: $logs\*-$stamp*.log"
$clients | ForEach-Object { $_.WaitForExit() }
if (-not $srv.HasExited) { Stop-Process -Id $srv.Id; Start-Sleep -Milliseconds 300 }

$serverLog = Get-Content "$logs\server-$stamp.log"
$joined = ($serverLog | Select-String 'handshake ok').Count
$quit = ($serverLog | Select-String 'disconnected: ClientQuit').Count
Write-Host "Server saw $joined handshake(s) and $quit clean disconnect(s) for $Count client(s)."
if ($joined -ne $Count -or $quit -ne $Count) { Write-Warning 'Mismatch - see server log.'; exit 1 }
