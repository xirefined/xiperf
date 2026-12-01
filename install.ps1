# Builds and tests xiperf (build.sh, through WSL), then copies the addon and its DLL into Ashita's addons\xiperf, or
# Windower's (Windower\addons\xiperf: the files windower\MANIFEST lists). Load or reload it in game afterwards:
# /addon reload xiperf (Ashita), //lua reload xiperf (Windower)
#   .\install.ps1 [-Ashita <ashita folder>] [-Windower <Windower folder>] [-AshitaOnly] [-SkipBuild]
# The Ashita folder defaults to XIPERF_ASHITA, the Windower folder to XIPERF_WINDOWER, each from the environment or
# local.env (not committed). With both known, a plain run installs both loaders, from one build with one version;
# -AshitaOnly installs Ashita's alone, -Windower <folder> alone Windower's alone. Install both from one run, never two:
# the version comes from git, and a commit landing between two runs names the second's files with another (ximap's
# install did, 2026-12-01). The version installed is this checkout's build (tools\xiver.py build: 2.50.3 between
# releases): the DLLs are built and named with it, and the entries copied say it.
param([string]$Ashita = $env:XIPERF_ASHITA, [string]$Windower = '', [switch]$AshitaOnly, [switch]$SkipBuild)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$local = Join-Path $here 'local.env'
function Get-Local([string]$key) {   # (a KEY=value line of local.env, unless the environment has it)
    $v = [Environment]::GetEnvironmentVariable($key)
    if (-not $v -and (Test-Path $local)) {
        $m = Select-String -Path $local -Pattern "^$key=(.+)$"
        if ($m) { $v = $m.Matches[0].Groups[1].Value.Trim() }
    }
    return $v
}
if (-not $Ashita) { $Ashita = Get-Local 'XIPERF_ASHITA' }
if ($AshitaOnly -and $Windower) { throw '-AshitaOnly and -Windower together: leave out -AshitaOnly for both, or -Windower for Ashita''s alone' }
$both = $false   # (XIPERF_WINDOWER and no -Windower: both loaders, from this one run)
if (-not $Windower -and -not $AshitaOnly) {
    $w = Get-Local 'XIPERF_WINDOWER'
    if ($w) { $Windower = $w; $both = $true }
}
if (-not $Ashita -and ($AshitaOnly -or -not $Windower)) { throw 'no Ashita folder: pass -Ashita <folder>, or set XIPERF_ASHITA (in local.env or the environment)' }
$lua = Join-Path $here 'addon\xiperf.lua'
# this checkout's build: the release, or between releases the release and a number from git (2.50.3), never committed
# (tools\xiver.py build). The DLLs are named by it (build.sh takes it as XI_VERSION), and the copies installed say it
$ver = "$(python -I (Join-Path $here 'tools\xiver.py') build)".Trim()
if ($LASTEXITCODE -or -not $ver) { throw 'tools\xiver.py build failed: nothing installed' }
function Set-Version([string]$file) {
    python -I (Join-Path $here 'tools\xiver.py') stamp $ver $file
    if ($LASTEXITCODE) { throw "could not put $ver in $file" }
}
if (-not $SkipBuild) {
    $wsl = '/mnt/' + $here.Substring(0, 1).ToLower() + ($here.Substring(2) -replace '\\', '/')
    $env:XI_VERSION = $ver
    if (($env:WSLENV -split ':') -notcontains 'XI_VERSION') { $env:WSLENV = (@($env:WSLENV, 'XI_VERSION') | Where-Object { $_ }) -join ':' }
    wsl.exe bash "$wsl/build.sh"
    if ($LASTEXITCODE -ne 0) { throw 'build or tests failed: nothing installed' }
}
# a file copied in, but a DLL already there and the same left as it is: the game pins the DLL it loaded (a running
# game keeps it, unloaded or not), so it cannot be written over, and need not be
function Copy-In([string]$src, [string]$dest) {
    $to = Join-Path $dest (Split-Path $src -Leaf)
    if ($src -like '*.dll' -and (Test-Path $to) -and (Get-FileHash $src).Hash -eq (Get-FileHash $to).Hash) { return }
    try { Copy-Item $src $to -ErrorAction Stop }
    catch { throw "$to is in use (the game has it loaded) and differs from this build's: close the game, then install again" }
}
if ($Ashita -and (-not $Windower -or $both -or $PSBoundParameters.ContainsKey('Ashita'))) {
    $dll = Join-Path $here "build\xiperf-$ver.dll"
    if (-not (Test-Path $dll)) { throw "no $dll (build first)" }
    $dest = Join-Path $Ashita 'addons\xiperf'
    New-Item -ItemType Directory -Force $dest | Out-Null
    foreach ($f in $lua, (Join-Path $here 'addon\xiperf_core.lua'), (Join-Path $here 'addon\xiperf_native.lua'), (Join-Path $here 'addon\xiperf_ui.lua'),
        (Join-Path $here 'addon\xiupdate.lua'), (Join-Path $here 'addon\xireport.lua'), $dll) { Copy-In $f $dest }
    Set-Version (Join-Path $dest 'xiperf.lua')
    "installed xiperf $ver in $dest"
}
if ($Windower) {
    $dest = Join-Path $Windower 'addons\xiperf'
    New-Item -ItemType Directory -Force $dest | Out-Null
    foreach ($p in Get-Content (Join-Path $here 'windower\MANIFEST')) {
        $p = $p.Trim() -replace '\{ver\}', $ver
        if ($p -eq '') { continue }
        $src = Join-Path $here $p
        if (-not (Test-Path $src)) { throw "no $src (build first)" }
        Copy-In $src $dest
    }
    Set-Version (Join-Path $dest 'xiperf.lua')
    "installed xiperf $ver (Windower) in $dest"
}
