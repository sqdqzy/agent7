# Needs to run in an ADMIN PowerShell (right-click PowerShell -> Run as administrator)
# Purpose: point the Win7 VM back to the base disk and disable automatic checkpoints,
#          so Hyper-V no longer tries to build a differencing chain on a broken parent link.
$ErrorActionPreference = 'Stop'

$vmName = 'Win7-Ult-x86'
$base   = 'D:\HyperV\Win7-Ult-x86\Win7-Ult-x86.vhdx'
$child  = 'D:\HyperV\Win7-Ult-x86\Win7-Ult-x86_CC1821CF-C45C-4C00-8CC6-6411B0ACDD4D.avhdx'

$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$pr = New-Object Security.Principal.WindowsPrincipal($id)
if (-not $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host 'Please run this script in an ADMIN PowerShell.' -ForegroundColor Yellow
    exit 1
}

function Step($n, $msg) { Write-Host ("== {0} {1}" -f $n, $msg) -ForegroundColor Cyan }

Write-Host '--- current state ---' -ForegroundColor DarkGray
Get-VM -Name $vmName | Select-Object Name, State, AutomaticCheckpointsEnabled | Format-List
Get-VMHardDiskDrive -VMName $vmName | Select-Object Path | Format-List

if (-not (Test-Path $base)) { throw "Base disk not found: $base" }

$vm = Get-VM -Name $vmName
if ($vm.State -ne 'Off') {
    Step '0/3' 'Stopping the VM ...'
    Stop-VM -Name $vmName -Force
    while ((Get-VM -Name $vmName).State -ne 'Off') { Start-Sleep -Seconds 2 }
}

Step '1/3' 'Disabling automatic checkpoints ...'
Set-VM -Name $vmName -AutomaticCheckpointsEnabled $false

Step '2/3' 'Pointing the VM disk back to the base disk ...'
Set-VMHardDiskDrive -VMName $vmName -ControllerType IDE -ControllerNumber 0 -ControllerLocation 0 -Path $base

Step '3/3' 'Starting the VM ...'
Start-VM -Name $vmName
Start-Sleep -Seconds 5

Write-Host '--- result ---' -ForegroundColor DarkGray
Get-VM -Name $vmName | Select-Object Name, State, AutomaticCheckpointsEnabled | Format-List
Get-VMHardDiskDrive -VMName $vmName | Select-Object Path | Format-List

Write-Host 'Done. The differencing disk is kept on disk (not deleted):' -ForegroundColor Green
Write-Host "  $child"
Write-Host '  D:\HyperV\Win7-Ult-x86\checkpoint-backup.avhdx'
Write-Host 'agent7.exe should be at C:\Users\Public\agent7.exe inside Win7.' -ForegroundColor Green
