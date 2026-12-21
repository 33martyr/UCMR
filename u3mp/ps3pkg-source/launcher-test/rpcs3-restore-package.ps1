# Undoes rpcs3-install-package.ps1 for every title it installed: the original EBOOT.BIN, the ucmr folder and the
# game's RPCS3 custom config come back from backup-rpcs3\<TITLE ID>\.
#   powershell -ExecutionPolicy Bypass -File rpcs3-restore-package.ps1 "<RPCS3 folder>"
param([Parameter(Mandatory = $true)][string]$Rpcs3)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
if (Get-Process rpcs3 -ErrorAction SilentlyContinue) { throw 'Close RPCS3 first.' }
$root = Join-Path $here 'backup-rpcs3'
if (-not (Test-Path $root)) { 'Nothing to restore.'; return }
foreach ($b in Get-ChildItem $root -Directory) {
    $id = $b.Name
    $game = Join-Path $Rpcs3 "dev_hdd0\game\$id\USRDIR"
    Copy-Item (Join-Path $b.FullName 'EBOOT.BIN') (Join-Path $game 'EBOOT.BIN') -Force
    if (Test-Path (Join-Path $game 'ucmr')) { Remove-Item (Join-Path $game 'ucmr') -Recurse -Force }
    if (Test-Path (Join-Path $b.FullName 'ucmr')) { Copy-Item (Join-Path $b.FullName 'ucmr') (Join-Path $game 'ucmr') -Recurse }
    $saved = Join-Path $b.FullName "config_$id.yml"
    if (Test-Path $saved) { Copy-Item $saved (Join-Path $Rpcs3 "config\custom_configs\config_$id.yml") -Force }
    Remove-Item $b.FullName -Recurse -Force
    "Restored $id"
}
