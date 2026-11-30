# Run the game client against a local (or given) server.
#   scripts\run_client.ps1 [-Config Debug|Dev|Release] [-Connect host:port] [-Name NAME] [extra client args...]
param(
    [ValidateSet('Debug', 'Dev', 'Release')][string]$Config = 'Debug',
    [string]$Connect = '127.0.0.1:27015',
    [string]$Name = '',
    [Parameter(ValueFromRemainingArguments)][string[]]$Rest = @()
)
. "$PSScriptRoot\common.ps1"
$exe = Join-Path (Get-BinDir $Config 'Client') 'Client.exe'
if (-not (Test-Path $exe)) { throw "Client not built for $Config - run scripts\build.ps1 -Config $Config" }
$clientArgs = @('--connect', $Connect)
if ($Name) { $clientArgs += @('--name', $Name) }
# Our exes log warnings to stderr; in PowerShell 5.1 that must not count as a script error.
$ErrorActionPreference = 'Continue'
& $exe @clientArgs @Rest
