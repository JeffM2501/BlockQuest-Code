# Build the packages people download (docs/PACKAGING.md): the game's zip, the server's zip, and with
# -Linux the server's archive for Linux. They land in ..\releases\VERSION, the files to read crash
# reports with beside them.
#   scripts\package.ps1 [-MasterUrl https://auth.example.com] [-Linux] [-SkipTests] [-Force]
# -MasterUrl   the Master Server the game signs in with (default: packaging\release.json)
# -Linux       also build the Linux server, in WSL (-Distro names the installation)
# -SkipTests   for trying the script; not for a release
# -Force       replace the packages of this version. Only while nobody has them.
param(
    [string]$MasterUrl = '',
    [switch]$Linux,
    [string]$Distro = 'Ubuntu-24.04',
    [switch]$SkipTests,
    [switch]$Force,
    [string]$OutDir = ''
)
. "$PSScriptRoot\common.ps1"
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem

function Write-Text([string]$File, [string]$Text) {
    [IO.File]::WriteAllText($File, $Text, (New-Object Text.UTF8Encoding $false))
}
# PowerShell 5.1 makes an error of anything a program writes to standard error: ask for the exit code only.
function Invoke-Program([string]$What, [scriptblock]$Do) {
    $ErrorActionPreference = 'Continue'
    & $Do
    if ($LASTEXITCODE -ne 0) { throw "$What failed ($LASTEXITCODE)" }
}

# ---- what is being released ----
$header = Get-Content (Join-Path $CodeDir 'src\shared\bq\core\Version.h') -Raw
$version = (@('MAJOR', 'MINOR', 'PATCH') | ForEach-Object {
        if ($header -notmatch "#define BQ_VERSION_$_ (\d+)") { throw "Version.h: no BQ_VERSION_$_" }
        $Matches[1]
    }) -join '.'
if (-not $MasterUrl) { $MasterUrl = (Get-Content (Join-Path $CodeDir 'packaging\release.json') -Raw | ConvertFrom-Json).master }
if ($MasterUrl -and $MasterUrl -notmatch '^https://[^/]' -and $MasterUrl -notmatch '^http://(127\.0\.0\.1|localhost)(:|/|$)') {
    throw "-MasterUrl must start with https:// (sign-ins go through it): $MasterUrl"
}
if (-not $OutDir) { $OutDir = Join-Path $Workspace "releases\$version" }
if (Test-Path $OutDir) {
    if (-not $Force) { throw "$OutDir exists. Raise the version in src\shared\bq\core\Version.h, or pass -Force if nobody has these packages yet." }
}
$commits = foreach ($repo in $CodeDir, $AssetsDir) {
    $dirty = if (git -C $repo status --porcelain) { ' + uncommitted changes' } else { '' }
    "$(Split-Path $repo -Leaf) $(git -C $repo rev-parse HEAD)$dirty"
}
Write-Host "BlockQuest $version" -ForegroundColor Cyan
$commits | ForEach-Object { Write-Host "  $_" }
Write-Host "  Master Server: $(if ($MasterUrl) { $MasterUrl } else { 'none, so no sign-in' })"
if ("$commits" -match 'uncommitted') { Write-Warning 'This package has uncommitted changes in it: fine for a try, not for a release.' }

# ---- build and test ----
Invoke-Program 'The check of the notes for players' { python "$PSScriptRoot\latest.py" --check }
Invoke-Program 'The licence check' { python "$PSScriptRoot\licences.py" --check }
& "$PSScriptRoot\build.ps1" -Config Release -Target Cooker, Server, Client
if ($SkipTests) { Write-Warning 'Tests skipped.' }
else {
    & "$PSScriptRoot\run_tests.ps1" -Config Dev -Parallel 6
    if ($LASTEXITCODE -ne 0) { throw 'Tests failed: no package.' }
}

# ---- put the folders together ----
# Everything is made in a new folder and only moved to its place once it has been tried.
# A failed run's folder stays for a look, until the next run.
if (Test-Path (Join-Path $CacheDir 'package')) { Remove-Item (Join-Path $CacheDir 'package') -Recurse -Force }
$work = Join-Path $CacheDir "package\$version-$PID"
New-Item -ItemType Directory -Force $work | Out-Null
$out = Join-Path $work 'out'
$symbols = Join-Path $work 'symbols'
New-Item -ItemType Directory -Force $out, $symbols | Out-Null

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$crt = & $vswhere -latest -prerelease -products * -find 'VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT' | Sort-Object | Select-Object -Last 1
$dumpbin = & $vswhere -latest -prerelease -products * -find 'VC\Tools\MSVC\*\bin\Hostx64\x64\dumpbin.exe' | Sort-Object | Select-Object -Last 1
if (-not $crt -or -not $dumpbin) { throw 'The Visual C++ runtime or dumpbin.exe was not found: install the "Desktop development with C++" workload.' }

# Part of every Windows 10 and 11. Anything else a program needs must be in its folder.
$windowsDlls = 'advapi32', 'bcrypt', 'dbghelp', 'dxgi', 'gdi32', 'imm32', 'kernel32', 'ole32', 'oleaut32', 'setupapi', 'shell32', 'user32', 'version', 'winhttp', 'winmm', 'ws2_32'

function New-Package([string]$Who, [string]$Exe, [string]$ExeName, [string[]]$Files, [hashtable]$Config) {
    $name = if ($Who -eq 'client') { "BlockQuest-$version" } else { "BlockQuest-Server-$version-windows" }
    $dir = Join-Path $work $name
    New-Item -ItemType Directory $dir | Out-Null
    Copy-Item $Exe (Join-Path $dir $ExeName)
    foreach ($f in $Files + @('msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll' | ForEach-Object { Join-Path $crt $_ }) + (Join-Path $CacheDir 'packs\game.bqpak')) { Copy-Item $f $dir }
    Write-Text (Join-Path $dir 'bq.config.json') (($Config | ConvertTo-Json) + "`r`n")
    $readme = (Get-Content (Join-Path $CodeDir "packaging\README-$Who.txt") -Raw).Replace('{version}', $version) -replace "`r?`n", "`r`n"
    Write-Text (Join-Path $dir 'README.txt') $readme
    Invoke-Program 'Writing the licences' { python "$PSScriptRoot\licences.py" $Who (Join-Path $dir 'LICENSES.txt') --system windows }

    # Nothing given away may name the computer or the person it was built on.
    foreach ($f in Get-ChildItem $dir -File) {
        $text = [Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes($f.FullName))
        foreach ($own in $Workspace, $env:USERPROFILE) {
            foreach ($form in $own, $own.Replace('\', '/')) { if ($text.IndexOf($form, [StringComparison]::OrdinalIgnoreCase) -ge 0) { throw "$($f.Name) contains the folder name $form" } }
        }
    }
    foreach ($f in Get-ChildItem $dir -Include *.exe, *.dll -Recurse) {
        $needs = & $dumpbin -nologo -dependents $f.FullName | Where-Object { $_ -match '^\s+(\S+)\.dll\s*$' } | ForEach-Object { $Matches[1].ToLower() }
        if (-not $needs) { throw "dumpbin found nothing that $($f.Name) needs" }
        foreach ($n in $needs) {
            if ($n -notlike 'api-ms-win-*' -and $n -notin $windowsDlls -and -not (Test-Path (Join-Path $dir "$n.dll"))) { throw "$($f.Name) needs $n.dll, which is not in the package" }
        }
    }
    $zip = Join-Path $out "$name.zip"
    [IO.Compression.ZipFile]::CreateFromDirectory($dir, $zip, 'Optimal', $true)
    # For crash reports: the program as given away, and its .pdb.
    Copy-Item (Join-Path $dir $ExeName) $symbols
    Copy-Item ([IO.Path]::ChangeExtension($Exe, '.pdb')) $symbols
    return $zip
}

$clientConfig = [ordered]@{ packs = '.'; cache = '{user}/BlockQuest' }
if ($MasterUrl) { $clientConfig.master = $MasterUrl.TrimEnd('/') }
$clientDir = Get-BinDir 'Release' 'Client'
$clientZip = New-Package 'client' (Join-Path $clientDir 'Client.exe') 'BlockQuest.exe' @(Join-Path $clientDir 'SDL3.dll') $clientConfig
$serverZip = New-Package 'server' (Join-Path (Get-BinDir 'Release' 'Server') 'Server.exe') 'Server.exe' @() ([ordered]@{ packs = '.'; cache = 'data' })

# ---- try them, as someone who downloaded them ----
# From the zips, in a folder with a space and letters from other alphabets, with none of our settings.
function Test-Package([string]$Zip, [string]$ExeName, [string[]]$Arguments, [string]$App, [string[]]$MustLog) {
    $place = Join-Path $work ("try $App " + [char]0xE9 + [char]0xDF + [char]0x5192)
    [IO.Compression.ZipFile]::ExtractToDirectory($Zip, $place)
    $dir = (Get-ChildItem $place -Directory | Select-Object -First 1).FullName
    $files = Join-Path $place ('files ' + [char]0xFC)
    $saved = $env:BQ_CACHE_DIR, $env:BQ_ASSETS_DIR, $env:BQ_SERVER_SECRET
    $env:BQ_CACHE_DIR = $env:BQ_ASSETS_DIR = $env:BQ_SERVER_SECRET = $null
    try {
        $p = Start-Process (Join-Path $dir $ExeName) -ArgumentList ($Arguments + "--cache `"$files`"") -WorkingDirectory $env:SystemRoot -PassThru -WindowStyle Hidden
        $null = $p.Handle # or ExitCode stays empty
        Start-Sleep -Seconds 3
        $p.Refresh()
        $strangers = if (-not $p.HasExited) { $p.Modules | Where-Object { $_.ModuleName -match '^(msvcp\d|vcruntime\d|SDL3)' -and $_.FileName -notlike "$dir\*" } }
        if (-not $p.WaitForExit(90000)) { $p.Kill(); throw "The packaged $App did not end by itself" }
    }
    finally { $env:BQ_CACHE_DIR, $env:BQ_ASSETS_DIR, $env:BQ_SERVER_SECRET = $saved }
    if ($strangers) { throw "The packaged $App used $($strangers.FileName -join ', ')" }
    $log = Get-ChildItem (Join-Path $files "$App\logs") -Filter *.log -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $log) { throw "The packaged $App ended with $($p.ExitCode) and wrote no log" }
    $text = [IO.File]::ReadAllText($log.FullName)
    if ($p.ExitCode -ne 0 -or $text -match '(?m)^\[[^\]]*\] ERROR') { throw "The packaged $App ended with $($p.ExitCode). Its log:`n$text" }
    foreach ($m in $MustLog) { if (-not $text.Contains($m)) { throw "The packaged $App did not log '$m'. Its log:`n$text" } }
    Write-Host "Tried the packaged ${App}: OK"
}
Test-Package $clientZip 'BlockQuest.exe' @('--hidden', '--quit-after 8', '--no-discord', '--master-url=') 'client' @("BlockQuest client $version", 'packaged: assets from')
Test-Package $serverZip 'Server.exe' @('--bind 127.0.0.1', '--port 27391', '--run-seconds 5', '--no-console') 'server' @("BlockQuest server $version", 'packaged: assets from', 'saving to')

# ---- Linux ----
if ($Linux) {
    $script = (wsl -d $Distro -- wslpath -a ($PSScriptRoot -replace '\\', '/')) + '/package.sh'
    $wslOut = wsl -d $Distro -- wslpath -a ($out -replace '\\', '/')
    $wslPack = wsl -d $Distro -- wslpath -a ((Join-Path $CacheDir 'packs\game.bqpak') -replace '\\', '/')
    $linuxArgs = @('--pack', $wslPack, '--out', $wslOut)
    if ($SkipTests) { $linuxArgs += '--skip-tests' }
    # The same pack as the Windows packages; the build goes in the Linux home folder, which is faster.
    Invoke-Program 'The Linux package' { wsl -d $Distro -- bash $script --wsl @linuxArgs }
}

# ---- done: move it to its place ----
Write-Text (Join-Path $symbols 'build.txt') ((@("BlockQuest $version", "made $((Get-Date).ToUniversalTime().ToString('yyyy-MM-dd HH:mm')) UTC", "Master Server: $MasterUrl") + $commits) -join "`r`n")
$sums = Get-ChildItem $out -File | Sort-Object Name | ForEach-Object { "$((Get-FileHash $_.FullName -Algorithm SHA256).Hash.ToLower())  $($_.Name)" }
Write-Text (Join-Path $out 'SHA256SUMS.txt') (($sums -join "`n") + "`n")
# What the Master Server is given, once the packages can be downloaded (docs/UPDATES.md).
Invoke-Program 'Writing latest.json' { python "$PSScriptRoot\latest.py" (Join-Path $out 'latest.json') }
$keep = New-Item -ItemType Directory (Join-Path $out 'symbols (keep, do not publish)')
Copy-Item "$symbols\*" $keep
if (Test-Path $OutDir) { Remove-Item $OutDir -Recurse -Force }
New-Item -ItemType Directory -Force (Split-Path $OutDir) | Out-Null
Move-Item $out $OutDir
Remove-Item $work -Recurse -Force

Write-Host "`nPackages in ${OutDir}:" -ForegroundColor Green
Get-ChildItem $OutDir -File | ForEach-Object { Write-Host ('  {0,-46} {1,6:N1} MB' -f $_.Name, ($_.Length / 1MB)) }
Write-Host 'Keep the symbols folder: without it, players'' crash reports can''t be read.'
