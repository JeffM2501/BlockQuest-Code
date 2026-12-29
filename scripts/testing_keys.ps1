# Testing keys: who may play before the game is open to everyone. Runs manage_keys.py on the server.
#   scripts\testing_keys.ps1 you@your-server new [-Count 100] [-Label "First testers"]
#   scripts\testing_keys.ps1 you@your-server list [-Only free|used|revoked]
#   scripts\testing_keys.ps1 you@your-server revoke 3-042,3-043        numbers, or the keys themselves
# ssh asks for your sudo password on the server. New keys come as a text file into ..\testing_keys\: the server
# keeps only their hashes, so that file is the only place they are written down.
param(
    [Parameter(Mandatory)][string]$Server,
    [Parameter(Mandatory)][ValidateSet('new', 'list', 'revoke')][string]$Action,
    [string[]]$Keys,
    [ValidateRange(1, 1000)][int]$Count = 100,
    [string]$Label = '',
    [ValidateSet('', 'free', 'used', 'revoked')][string]$Only = ''
)
. "$PSScriptRoot\common.ps1"
if ($Server -notmatch '^[A-Za-z0-9._-]+@[A-Za-z0-9.-]+$') { throw 'Give the server as user@address.' }
if ($Label -notmatch '^[A-Za-z0-9 ._-]*$') { throw 'A label has letters, digits, spaces and . _ - only.' }
$tool = 'cd /opt/bq-master && sudo -u bqmaster env PYTHONDONTWRITEBYTECODE=1 venv/bin/python manage_keys.py'

if ($Action -eq 'list') {
    & ssh -t $Server "$tool list $(if ($Only) { "--$Only" })"
    exit $LASTEXITCODE
}
if ($Action -eq 'revoke') {
    $Keys = @($Keys | ForEach-Object { $_ -split '[,\s]+' } | Where-Object { $_ })
    if (-not $Keys) { throw 'Say which keys: revoke 3-042' }
    foreach ($key in $Keys) { if ($key -notmatch '^[A-Za-z0-9-]+$') { throw "Not a key: $key" } }
    & ssh -t $Server "$tool revoke $($Keys -join ' ')"
    exit $LASTEXITCODE
}

$outDir = Join-Path $Workspace 'testing_keys'
New-Item -ItemType Directory -Force $outDir | Out-Null
$there = "bq-testing-keys-$(Get-Date -Format 'yyyy-MM-dd_HHmmss').txt"
$file = Join-Path $outDir $there
# The file is made by you, not by the service; sudo asks on the terminal, so nothing else gets into it.
& ssh -t $Server "umask 077; ($tool new --count $Count --label '$Label') > ~/$there"
if ($LASTEXITCODE -ne 0) { throw 'No keys were made.' }
& scp -q "${Server}:$there" $file
$copied = $LASTEXITCODE -eq 0 -and @(Get-Content $file | Where-Object { $_ -match '^\d+-\d+\tBQ(-[A-Z0-9]{5}){3}$' }).Count -eq $Count
if (-not $copied) { throw "The keys didn't arrive whole. They are still on the server, in ~/$there" }
& ssh $Server "rm -f ~/$there"
Write-Host "$Count new keys: $file"
