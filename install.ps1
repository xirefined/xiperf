# Builds and tests xiperf (build.sh, through WSL), then copies the addon and its DLL into Ashita's addons\xiperf.
# Load or reload it in game afterwards: /addon reload xiperf
#   .\install.ps1 [-Ashita <ashita folder>] [-SkipBuild]
# The Ashita folder defaults to XIPERF_ASHITA, from the environment or local.env (not committed).
param([string]$Ashita = $env:XIPERF_ASHITA, [switch]$SkipBuild)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$local = Join-Path $here 'local.env'
if (-not $Ashita -and (Test-Path $local)) {
    $m = Select-String -Path $local -Pattern '^XIPERF_ASHITA=(.+)$'
    if ($m) { $Ashita = $m.Matches[0].Groups[1].Value.Trim() }
}
if (-not $Ashita) { throw 'no Ashita folder: pass -Ashita <folder>, or set XIPERF_ASHITA (in local.env or the environment)' }
$lua = Join-Path $here 'addon\xiperf.lua'
$ver = (Select-String -Path $lua -Pattern "^addon.version\s*=\s*'([^']+)'").Matches[0].Groups[1].Value
if (-not $SkipBuild) {
    $wsl = '/mnt/' + $here.Substring(0, 1).ToLower() + ($here.Substring(2) -replace '\\', '/')
    wsl.exe bash "$wsl/build.sh"
    if ($LASTEXITCODE -ne 0) { throw 'build or tests failed: nothing installed' }
}
$dll = Join-Path $here "build\xiperf-$ver.dll"
if (-not (Test-Path $dll)) { throw "no $dll (build first)" }
$dest = Join-Path $Ashita 'addons\xiperf'
New-Item -ItemType Directory -Force $dest | Out-Null
Copy-Item $lua, (Join-Path $here 'addon\xiperf_ui.lua'), (Join-Path $here 'addon\xiupdate.lua'), (Join-Path $here 'addon\xireport.lua'), $dll $dest
"installed xiperf $ver in $dest"
