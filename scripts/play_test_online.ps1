# Stage 16 play test: a local Master Server (with its dev login), a game server that signs players in
# through it, and a game client that starts on the sign-in screen. play_test_online.bat runs this.
#   play_test_online.bat            build Dev, start all three (client 1)
#   play_test_online.bat old        the same world on key files, no Master Server: make an old character to claim
#   play_test_online.bat client 2   one more client, with an account of its own (3, 4, ... too)
# Everything is kept in cache\online_play_test (delete it to start over): the world, the Master Server's
# database, and a cache folder for each client, so each one stays signed in as somebody else.
# Everything listens on 127.0.0.1 only, beside play_test.bat's server (another port and world).
param(
    [ValidateSet('all', 'old', 'client')][string]$Mode = 'all',
    [ValidateRange(1, 9)][int]$Number = 1,
    [int]$Port = 27016,
    [int]$MasterPort = 18081,
    [string]$MasterPython = '',
    [string]$Dir = '',
    [switch]$NoBuild,
    [switch]$NoClient,
    [switch]$Hidden           # no windows (automated checks)
)
. "$PSScriptRoot\common.ps1"
$server = Join-Path (Get-BinDir 'Dev' 'Server') 'Server.exe'
$client = Join-Path (Get-BinDir 'Dev' 'Client') 'Client.exe'
if (-not $Dir) { $Dir = Join-Path $CacheDir 'online_play_test' }
New-Item -ItemType Directory -Force $Dir | Out-Null
$Dir = (Resolve-Path $Dir).Path
$masterUrl = "http://127.0.0.1:$MasterPort"
$window = if ($Hidden) { 'Hidden' } else { 'Normal' }

function Test-Master { try { (Invoke-RestMethod "$masterUrl/health" -TimeoutSec 2).status -eq 'ok' } catch { $false } }
function Quote([string]$s) { '"' + $s + '"' }
function Start-Client([string[]]$More) {
    if ($NoClient) { return }
    $a = @('--connect', "127.0.0.1:$Port", '--cache', (Quote (Join-Path $Dir "client$Number"))) + $More
    if ($Hidden) { $a += '--hidden' }
    $p = Start-Process $client -ArgumentList $a -WorkingDirectory $CodeDir -WindowStyle $window -PassThru
    Write-Host "Client $Number started (PID $($p.Id))."
}

if ($Mode -eq 'client') {
    if (-not (Test-Path $client)) { throw "$client missing - run play_test_online.bat first" }
    if (-not (Test-Master)) { throw 'The Master Server is not running - run play_test_online.bat first' }
    Start-Client @('--startup-menu', '--master-url', $masterUrl)
    exit 0
}

# A running server or client locks its .exe, and the build fails.
$running = Get-Process Server, Client -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $server -or $_.Path -eq $client }
if ($running -and -not $NoBuild) {
    $running | ForEach-Object { Write-Host "Still running: $($_.Path) (PID $($_.Id))" }
    throw 'Close the clients and the server window (type "shutdown now" in it), then run this again. The Master Server may stay open.'
}
if (-not $NoBuild) {
    Write-Host 'Building Dev (Server, Client)...'
    & powershell -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\build.ps1" -Config Dev -Target Server, Client
    if ($LASTEXITCODE -ne 0) { throw 'Build failed.' }
}

$serverArgs = @('--bind', '127.0.0.1', '--start-place', 'origin', '--port', $Port, '--data-dir', (Quote (Join-Path $Dir 'world')), '--no-legacy-import',
    '--starter-kit', '--demo-gear', '--dev-commands', '--dev-vendors', '--dungeon-portal', 'crypt', '--no-aggro')
if ($Mode -eq 'old') {
    Start-Process $server -ArgumentList ($serverArgs + @('--auth', 'key')) -WorkingDirectory $CodeDir -WindowStyle $window | Out-Null
    Start-Sleep -Seconds 3
    Start-Client @('--name', 'Oldtimer')
    exit 0
}

# ---- the Master Server ----
$masterDir = Join-Path $CodeDir 'master_server'
if (-not $MasterPython) {
    $MasterPython = Join-Path $masterDir '.venv\Scripts\python.exe'
    if (-not (Test-Path $MasterPython)) {
        Write-Host 'First run: making the Master Server''s Python environment (master_server\.venv, downloads its packages)...'
        & python -m venv (Join-Path $masterDir '.venv')
        if ($LASTEXITCODE -ne 0) { throw 'Python is missing: install it and tick "Add python.exe to PATH".' }
        & $MasterPython -m pip install --quiet --disable-pip-version-check -r (Join-Path $masterDir 'requirements.txt')
        if ($LASTEXITCODE -ne 0) { throw 'Installing the Master Server''s packages failed.' }
    }
}
# For what this starts only; a .env in master_server doesn't override these.
$env:DB_PATH = Join-Path $Dir 'master.db'
$env:BASE_URL = $masterUrl
$env:ALLOW_DEV_LOGIN = 'true'
$env:PYTHONDONTWRITEBYTECODE = '1'
# The key this game server is known by: good only for the local database above.
$secretFile = Join-Path $Dir 'server_secret.txt'
if (-not (Test-Path $secretFile) -or -not (Test-Path $env:DB_PATH)) {
    Push-Location $masterDir
    try { $issued = (& $MasterPython manage_servers.py add --id srv_play_test --label 'Play test') -join "`n" } finally { Pop-Location }
    $secret = [regex]::Match($issued, 'BQ_SERVER_SECRET=(\S+)').Groups[1].Value
    if (-not $secret) { throw "The Master Server issued no key. Delete $Dir and try again." }
    [IO.File]::WriteAllText($secretFile, $secret)
}
if (-not (Test-Master)) {
    Start-Process $MasterPython -ArgumentList @('-m', 'uvicorn', 'main:app', '--host', '127.0.0.1', '--port', $MasterPort) `
        -WorkingDirectory $masterDir -WindowStyle $window | Out-Null
    for ($i = 0; $i -lt 60 -and -not (Test-Master); $i++) { Start-Sleep -Milliseconds 250 }
    if (-not (Test-Master)) { throw "The Master Server didn't start on port $MasterPort." }
}
Write-Host "Master Server: $masterUrl"

# ---- the game server and a client ----
$env:BQ_SERVER_SECRET = [IO.File]::ReadAllText($secretFile).Trim()
Start-Process $server -ArgumentList ($serverArgs + @('--master-url', $masterUrl, '--public-host', '127.0.0.1', '--region', 'Local', '--name', 'PlayTest')) `
    -WorkingDirectory $CodeDir -WindowStyle $window | Out-Null
$env:BQ_SERVER_SECRET = ''
for ($i = 0; $i -lt 60; $i++) { # the client asks for the list as it starts
    if (@((Invoke-RestMethod "$masterUrl/servers" -TimeoutSec 5).servers).Count -gt 0) { break }
    Start-Sleep -Milliseconds 500
}
Start-Client @('--startup-menu', '--master-url', $masterUrl)
Write-Host 'Type commands into the server''s window ("help" lists them). Another player: play_test_online.bat client 2'
