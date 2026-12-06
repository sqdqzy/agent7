# Needs to run in an ADMIN PowerShell (right-click PowerShell -> Run as administrator)
#
# Rebuilds the Win7 32-bit test VM from scratch.
#
# Background / lessons from the 2026-12-06 session:
#   - The old VM "Win7-Ult-x86" is unusable: its differencing disk (auto checkpoint)
#     has a broken parent link (0xC03A000E) and the VMMS has a suspended background
#     disk-merge job that blocks every disk change on that VM.
#   - The guest is NOT booted from the hard disk: the Hyper-V Gen1 BIOS boot order is
#     {CD, IDE, LegacyNetworkAdapter, Floppy} and the Win7 install ISO was attached.
#     The differencing disk held an in-progress Windows installation.
#   - A fresh install from the ISO is the reliable path.
#
# Usage:
#   .\new-vm.ps1                 # create + attach ISO + start (installer waits for a keypress)
#   .\new-vm.ps1 -NoIso          # create without any ISO (headless disk only)
param([switch]$NoIso)

$ErrorActionPreference = 'Stop'

$vmName = 'Win7-32'
$cfgDir = 'D:\HyperV\Win7-32'
$srcVhd = 'D:\HyperV\Win7-Ult-x86\Win7-Ult-x86.vhdx'
$liveVhd = 'D:\HyperV\Win7-Ult-x86\Win7-Ult-x86-run.vhdx'
$win7Iso = 'D:\迅雷下载\cn_windows_7_ultimate_with_sp1_x86_dvd_u_677486.iso'

$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$pr = New-Object Security.Principal.WindowsPrincipal($id)
if (-not $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host 'Please run this script in an ADMIN PowerShell.' -ForegroundColor Yellow
    exit 1
}

function Step($n, $msg) { Write-Host ("== {0} {1}" -f $n, $msg) -ForegroundColor Cyan }

if (Get-VM -Name $vmName -ErrorAction SilentlyContinue) {
    Write-Host "VM '$vmName' already exists. Remove it first with: Remove-VM -Name $vmName -Force" -ForegroundColor Red
    exit 1
}
if (-not (Test-Path $srcVhd)) { throw "Base disk not found: $srcVhd" }

Step '1/6' "Copying the base disk to $liveVhd (about 6.4 GB) ..."
if (-not (Test-Path $liveVhd)) { Copy-Item -Path $srcVhd -Destination $liveVhd -Force }
Write-Host ('   done: {0} GB on disk' -f [math]::Round((Get-Item $liveVhd).Length / 1GB, 2)) -ForegroundColor Green

Step '2/6' "Creating VM '$vmName' (Generation 1 / BIOS) ..."
# NOTE: -Path is the CONFIG STORE directory; the disk goes into -VHDPath.
$null = New-VM -Name $vmName -Generation 1 -MemoryStartupBytes 2147483648 -VHDPath $liveVhd -Path $cfgDir
Set-VMProcessor -VMName $vmName -Count 2
Set-VMMemory -VMName $vmName -DynamicMemoryEnabled $false
Set-VM -Name $vmName -AutomaticCheckpointsEnabled $false
Set-VM -Name $vmName -AutomaticStopAction ShutDown
Write-Host '   created' -ForegroundColor Green

Step '3/6' 'Adding the network adapters ...'
Add-VMNetworkAdapter -VMName $vmName -Name 'LegacyAdapter' -SwitchName 'Default Switch' -IsLegacy $true
Add-VMNetworkAdapter -VMName $vmName -Name 'ShareNIC'     -SwitchName 'VMInt'
Write-Host '   done' -ForegroundColor Green

if (-not $NoIso) {
    Step '4/6' 'Attaching the Windows 7 SP1 x86 install ISO to both DVD positions ...'
    if (Test-Path $win7Iso) {
        Set-VMDvdDrive -VMName $vmName -ControllerNumber 1 -ControllerLocation 0 -Path $win7Iso
        Add-VMDvdDrive -VMName $vmName -ControllerNumber 0 -ControllerLocation 1 -Path $win7Iso
        Write-Host '   done (the guest stops at "Press any key to boot from CD/DVD")' -ForegroundColor Yellow
    } else {
        Write-Host "   ISO not found: $win7Iso" -ForegroundColor Red
    }
} else {
    Step '4/6' 'Skipping ISO (NoIso) ...'
}

Step '5/6' 'Starting the VM ...'
Start-VM -Name $vmName
Start-Sleep -Seconds 5

Step '6/6' 'Summary ...'
Get-VM -Name $vmName | Select-Object Name, State, Generation, @{n='RAM_MB';e={[math]::Round($_.MemoryStartup/1MB)}}, ProcessorCount, AutomaticCheckpointsEnabled | Format-List
Get-VMHardDiskDrive -VMName $vmName | Select-Object Path, ControllerType, ControllerNumber, ControllerLocation | Format-List
Get-VMDvdDrive -VMName $vmName | Select-Object Path, ControllerNumber, ControllerLocation | Format-Table -AutoSize

Write-Host 'NEXT: open the console (Hyper-V Manager -> Win7-32 -> Connect) and press a key,' -ForegroundColor Green
Write-Host '      then run the Windows 7 installation onto the 20 GB disk.' -ForegroundColor Green
Write-Host '      Afterwards inject the app with tools\inject-file.ps1 -Source <agent7.exe>' -ForegroundColor Green
