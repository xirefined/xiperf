# Builds and tests fastdxt (build.sh, through WSL), then copies the addon and its DLL into Ashita's addons\fastdxt.
# Load or reload it in game afterwards: /addon reload fastdxt
#   .\install.ps1 [-Ashita <ashita folder>] [-SkipBuild]
param([string]$Ashita = 'C:\Games\FFXI\ashita', [switch]$SkipBuild)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$lua = Join-Path $here 'addon\fastdxt.lua'
$ver = (Select-String -Path $lua -Pattern "^addon.version\s*=\s*'([^']+)'").Matches[0].Groups[1].Value
if (-not $SkipBuild) {
    $wsl = '/mnt/' + $here.Substring(0, 1).ToLower() + ($here.Substring(2) -replace '\\', '/')
    wsl.exe bash "$wsl/build.sh"
    if ($LASTEXITCODE -ne 0) { throw 'build or tests failed: nothing installed' }
}
$dll = Join-Path $here "build\fastdxt-$ver.dll"
if (-not (Test-Path $dll)) { throw "no $dll (build first)" }
$dest = Join-Path $Ashita 'addons\fastdxt'
New-Item -ItemType Directory -Force $dest | Out-Null
Copy-Item $lua, $dll $dest
"installed fastdxt $ver in $dest"
