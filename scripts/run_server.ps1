# Run the dedicated server. Local runs bind to 127.0.0.1 (no firewall prompt); use -Public to
# listen on all interfaces. Extra arguments are passed through, e.g. -- --max-players 8
#   scripts\run_server.ps1 [-Config Debug|Dev|Release] [-Public] [extra server args...]
param(
    [ValidateSet('Debug', 'Dev', 'Release')][string]$Config = 'Debug',
    [switch]$Public,
    [Parameter(ValueFromRemainingArguments)][string[]]$Rest = @()
)
. "$PSScriptRoot\common.ps1"
$exe = Join-Path (Get-BinDir $Config 'Server') 'Server.exe'
if (-not (Test-Path $exe)) { throw "Server not built for $Config - run scripts\build.ps1 -Config $Config" }
$serverArgs = @()
if (-not $Public) { $serverArgs += @('--bind', '127.0.0.1') }
# Our exes log warnings to stderr; in PowerShell 5.1 that must not count as a script error.
$ErrorActionPreference = 'Continue'
& $exe @serverArgs @Rest
