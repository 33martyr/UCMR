# Puts a PS3 package made by the launcher's PS3 package maker into RPCS3, for a test.
# Usage: right-click > Run with PowerShell, or:
#   powershell -ExecutionPolicy Bypass -File rpcs3-install-package.ps1 "<the unpacked package folder>" "<RPCS3 folder>"
# The unpacked package folder is <out>\<CONTENT ID>, which the maker writes when its request has "unpacked": true
# (the launcher writes the .pkg only; RPCS3 installs that with File > Install Packages).
# Saves what it replaces in backup-rpcs3\<TITLE ID>\ and sets RPCS3's "PSN status" to Disconnected for that game
# only (so the package's own RPCN client signs in, not RPCS3's). rpcs3-restore-package.ps1 undoes all of it.
param(
    [Parameter(Mandatory = $true)][string]$Package,
    [Parameter(Mandatory = $true)][string]$Rpcs3
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
if (Get-Process rpcs3 -ErrorAction SilentlyContinue) { throw 'Close RPCS3 first.' }
$title = Get-ChildItem $Package -Directory | Where-Object { Test-Path (Join-Path $_.FullName 'USRDIR\EBOOT.BIN') } | Select-Object -First 1
if (-not $title) { throw "No <TITLE ID>\USRDIR\EBOOT.BIN in $Package" }
$id = $title.Name
$game = Join-Path $Rpcs3 "dev_hdd0\game\$id\USRDIR"
if (-not (Test-Path (Join-Path $game 'EBOOT.BIN'))) { throw "RPCS3 has no installed update for $id ($game)" }
$bak = Join-Path $here "backup-rpcs3\$id"
if (Test-Path $bak) { throw "A test package is already installed for $id; run rpcs3-restore-package.ps1 first." }
New-Item -ItemType Directory -Force $bak | Out-Null

Copy-Item (Join-Path $game 'EBOOT.BIN') (Join-Path $bak 'EBOOT.BIN')
if (Test-Path (Join-Path $game 'ucmr')) { Copy-Item (Join-Path $game 'ucmr') (Join-Path $bak 'ucmr') -Recurse }
$cfg = Join-Path $Rpcs3 "config\custom_configs\config_$id.yml"
if (Test-Path $cfg) { Copy-Item $cfg (Join-Path $bak "config_$id.yml") } else { New-Item -ItemType File (Join-Path $bak 'no-custom-config') | Out-Null }

Copy-Item (Join-Path $title.FullName 'USRDIR\EBOOT.BIN') (Join-Path $game 'EBOOT.BIN') -Force
if (Test-Path (Join-Path $title.FullName 'USRDIR\ucmr')) {
    New-Item -ItemType Directory -Force (Join-Path $game 'ucmr') | Out-Null
    Copy-Item (Join-Path $title.FullName 'USRDIR\ucmr\*') (Join-Path $game 'ucmr') -Force
}
if (Test-Path $cfg) {
    $text = Get-Content $cfg
    if ($text -match 'PSN status:') { $text = $text -replace 'PSN status: .*$', 'PSN status: Disconnected' }
    else { Write-Warning "No 'PSN status' line in $cfg; set Network > PSN status to Disconnected for $id by hand." }
    $text | Set-Content -Encoding ascii $cfg
} else {
    Write-Warning "$id has no custom config: in RPCS3 right-click the game > Create custom configuration, set Network > PSN status to Disconnected."
}
"Installed the package for $id. The layer's log: $game\ucmr\ps3net.log"
