# Needs to run in an ADMIN PowerShell (right-click PowerShell -> Run as administrator)
# Injects a file into the Win7 guest by mounting the VM's TOP-LEVEL virtual disk.
# IMPORTANT: always inject into the top-level disk (Win7-Ult-x86-run.vhdx), never into a
#            disk that is used as a differencing-disk parent, or the parent ID drifts
#            and the chain breaks again.
param(
    [Parameter(Mandatory = $true)][string]$Source,
    [Parameter(Mandatory = $false)][string]$GuestPath = 'Users\Public\agent7.exe'
)

$ErrorActionPreference = 'Stop'
$vmName = 'Win7-32'
$disk   = 'D:\HyperV\Win7-Ult-x86\Win7-Ult-x86-run.vhdx'

$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$pr = New-Object Security.Principal.WindowsPrincipal($id)
if (-not $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host 'Please run this script in an ADMIN PowerShell.' -ForegroundColor Yellow
    exit 1
}
if (-not (Test-Path $Source)) { throw "Source file not found: $Source" }
if (-not (Test-Path $disk))   { throw "Virtual disk not found: $disk" }

# remember which drive letters existed before mounting
$before = @(Get-Volume | Where-Object { $_.DriveLetter } | ForEach-Object { $_.DriveLetter })

$vm = Get-VM -Name $vmName -ErrorAction SilentlyContinue
if ($vm -and $vm.State -ne 'Off') {
    Write-Host 'Stopping the VM ...' -ForegroundColor Cyan
    Stop-VM -Name $vmName -Force
    while ((Get-VM -Name $vmName).State -ne 'Off') { Start-Sleep -Seconds 2 }
}

Write-Host 'Mounting the top-level disk ...' -ForegroundColor Cyan
Mount-VHD -Path $disk
try {
    $after = @(Get-Volume | Where-Object { $_.DriveLetter } | ForEach-Object { $_.DriveLetter })
    $new = @($after | Where-Object { $before -notcontains $_ })
    if ($new.Count -eq 0) { throw 'Could not detect the mounted drive letter.' }
    $root = $new[0] + ':\'
    Write-Host "   mounted at $root" -ForegroundColor DarkGray

    $target = Join-Path $root $GuestPath
    $dir = Split-Path $target -Parent
    if (-not (Test-Path $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
    Copy-Item -Path $Source -Destination $target -Force
    $len = (Get-Item $target).Length
    Write-Host "Injected: $target  ($len bytes)" -ForegroundColor Green
}
finally {
    Write-Host 'Dismounting ...' -ForegroundColor Cyan
    Dismount-VHD -Path $disk
}

$vm = Get-VM -Name $vmName -ErrorAction SilentlyContinue
if ($vm) {
    Write-Host 'Starting the VM ...' -ForegroundColor Cyan
    Start-VM -Name $vmName
    Get-VM -Name $vmName | Select-Object Name, State | Format-List
}
