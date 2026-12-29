# Fetch a backup of the game world and the Master Server from a Linux server to this PC, so that a lost server
# doesn't take its backups with it (docs/SERVER_OPERATIONS.md, section 5).
#   scripts\get_backup.ps1 you@your-server [-OutDir DIR]      default: ..\backups
# ssh asks for your sudo password on the server. The file holds secrets (the server's key, the providers'
# secrets, players' e-mail addresses): keep it private, and out of shared folders.
param(
    [Parameter(Mandatory)][string]$Server,
    [string]$OutDir
)
. "$PSScriptRoot\common.ps1"
if ($Server -notmatch '^[A-Za-z0-9._-]+@[A-Za-z0-9.-]+$') { throw 'Give the server as user@address.' }
if (-not $OutDir) { $OutDir = Join-Path $Workspace 'backups' }
New-Item -ItemType Directory -Force $OutDir | Out-Null
$user = $Server.Split('@')[0]
$file = Join-Path $OutDir "blockquest-$(Get-Date -Format 'yyyy-MM-dd_HHmmss').tar.gz"

& ssh -t $Server "sudo bash /opt/blockquest/bq-backup.sh --for $user"
if ($LASTEXITCODE -ne 0) { throw 'The backup failed on the server.' }
& scp -q "${Server}:bq-backup.tar.gz" $file
$copied = $LASTEXITCODE -eq 0
if ($copied) {
    $there = (& ssh $Server 'sha256sum bq-backup.tar.gz').Split(' ')[0]
    $copied = $there -eq (Get-FileHash $file -Algorithm SHA256).Hash
}
& ssh $Server 'rm -f bq-backup.tar.gz'
if (-not $copied) { throw "The copy didn't arrive whole: $file" }
Write-Host "Backup: $file ($([math]::Round((Get-Item $file).Length / 1MB, 1)) MB). It holds secrets: keep it private."
