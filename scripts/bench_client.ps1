# Stage 1 performance check: the client waits for the world to stream in, then flies a fixed route
# over nearby POIs for -Seconds with vsync off and appends frame-time stats (avg/p50/p95/p99/max,
# frames over 16.7 ms) to cache/logs/bench_stage1.txt.
#   scripts\bench_client.ps1 [-Config Release] [-Seconds 60] [-Driver direct3d12|vulkan] [extra client args...]
param(
    [ValidateSet('Debug', 'Dev', 'Release')][string]$Config = 'Release',
    [int]$Seconds = 60,
    [string]$Driver = '',
    [Parameter(ValueFromRemainingArguments)][string[]]$Rest = @()
)
. "$PSScriptRoot\common.ps1"
$exe = Join-Path (Get-BinDir $Config 'Client') 'Client.exe'
if (-not (Test-Path $exe)) { throw "Client not built for $Config - run scripts\build.ps1 -Config $Config" }
$clientArgs = @('--bench', $Seconds)
if ($Driver) { $clientArgs += @('--gpu-driver', $Driver) }
$ErrorActionPreference = 'Continue'
& $exe @clientArgs @Rest 2>&1 | Out-Null
Get-Content (Join-Path $CacheDir 'logs\bench_stage1.txt') -Tail 5
