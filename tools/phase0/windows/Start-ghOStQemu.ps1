param(
    [Parameter(Mandatory = $true, ParameterSetName = 'disk')]
    [string]$DiskImagePath,

    [Parameter(Mandatory = $true, ParameterSetName = 'esp')]
    [string]$EspDirectoryPath,

    [string]$ManifestPath = (Join-Path $PSScriptRoot 'toolchain.manifest.json'),

    [string]$StateDirectory = (Join-Path $env:LOCALAPPDATA 'ghOSt\qemu'),

    [string]$DebugConPath,

    [string]$SerialLogPath,

    [string]$QemuTracePath,

    [int]$MemoryMiB = 512,

    [int]$CpuCount = 2,

    [int]$MonitorTcpPort = 0,

    [int]$QmpTcpPort = 0,

    [switch]$NoGraphic,

    [switch]$UsbXhci,

    [switch]$UsbKeyboard,

    [switch]$IntelIommu,

    [switch]$AmdIommu,

    [switch]$Gdb,

    [switch]$GdbWait,

    [switch]$ResetFirmwareState,

    [switch]$DryRun
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if ($IntelIommu -and $AmdIommu) {
    throw 'Select one QEMU IOMMU model per test run.'
}

if ($MonitorTcpPort -lt 0 -or $MonitorTcpPort -gt 65535) {
    throw 'MonitorTcpPort must be 0 (disabled) or a TCP port from 1 through 65535.'
}

if ($QmpTcpPort -lt 0 -or $QmpTcpPort -gt 65535 -or
    ($QmpTcpPort -ne 0 -and $QmpTcpPort -eq $MonitorTcpPort)) {
    throw 'QmpTcpPort must be 0 (disabled) or differ from MonitorTcpPort and be in 1..65535.'
}

if ($UsbKeyboard -and -not $UsbXhci) {
    throw '-UsbKeyboard requires -UsbXhci.'
}

function Get-ManifestToolPath {
    param(
        [object]$Manifest,
        [string]$ToolName
    )

    $tool = $Manifest.tools.$ToolName

    if ($null -eq $tool) {
        throw "Tool '$ToolName' is missing from manifest $ManifestPath"
    }

    if (-not (Test-Path -LiteralPath $tool.path)) {
        throw "Required tool path not found for '$ToolName': $($tool.path)"
    }

    return $tool.path
}

if (-not (Test-Path -LiteralPath $ManifestPath)) {
    throw "Manifest not found: $ManifestPath"
}

if ($PSCmdlet.ParameterSetName -eq 'disk' -and -not $DryRun -and -not (Test-Path -LiteralPath $DiskImagePath)) {
    throw "Disk image not found: $DiskImagePath"
}

if ($PSCmdlet.ParameterSetName -eq 'esp' -and -not (Test-Path -LiteralPath $EspDirectoryPath)) {
    throw "ESP staging directory not found: $EspDirectoryPath"
}

$manifest = Get-Content -LiteralPath $ManifestPath -Raw | ConvertFrom-Json

$qemuPath = Get-ManifestToolPath -Manifest $manifest -ToolName 'qemuSystemX64'
$ovmfCodePath = Get-ManifestToolPath -Manifest $manifest -ToolName 'ovmfCode'
$ovmfVarsTemplatePath = Get-ManifestToolPath -Manifest $manifest -ToolName 'ovmfVarsTemplate'

New-Item -ItemType Directory -Path $StateDirectory -Force | Out-Null

$ovmfVarsPath = Join-Path $StateDirectory 'OVMF_VARS_ghOSt.fd'

if ($ResetFirmwareState) {
    Remove-Item -LiteralPath $ovmfVarsPath -Force -ErrorAction SilentlyContinue
}

if (-not (Test-Path -LiteralPath $ovmfVarsPath)) {
    Copy-Item -LiteralPath $ovmfVarsTemplatePath -Destination $ovmfVarsPath
}

$serialArgument = 'stdio'

if ($SerialLogPath) {
    $serialDirectory = Split-Path -Parent $SerialLogPath

    if ($serialDirectory) {
        New-Item -ItemType Directory -Path $serialDirectory -Force | Out-Null
    }

    $resolvedSerialLogPath = [System.IO.Path]::GetFullPath($SerialLogPath)
    Remove-Item -LiteralPath $resolvedSerialLogPath -Force -ErrorAction SilentlyContinue
    $serialArgument = ('file:' + ($resolvedSerialLogPath -replace '\\', '/'))
}

if ($QemuTracePath) {
    $traceDirectory = Split-Path -Parent $QemuTracePath

    if ($traceDirectory) {
        New-Item -ItemType Directory -Path $traceDirectory -Force | Out-Null
    }

    $resolvedQemuTracePath = [System.IO.Path]::GetFullPath($QemuTracePath)
    Remove-Item -LiteralPath $resolvedQemuTracePath -Force -ErrorAction SilentlyContinue
    $resolvedQemuLogPath = "$resolvedQemuTracePath.qemu.log"
    Remove-Item -LiteralPath $resolvedQemuLogPath -Force -ErrorAction SilentlyContinue
}

$monitorArgument = 'none'

if ($MonitorTcpPort -ne 0) {
    $monitorArgument = "tcp:127.0.0.1:$MonitorTcpPort,server=on,wait=off"
}

$machine = 'q35,accel=tcg,acpi=on'

if ($UsbKeyboard) {
    $machine += ',i8042=off'
}

$arguments = @(
    '-machine', $machine,
    '-m', $MemoryMiB,
    '-smp', $CpuCount,
    '-serial', $serialArgument,
    '-monitor', $monitorArgument,
    '-net', 'none',
    '-boot', 'menu=on',
    '-drive', "if=pflash,format=raw,unit=0,readonly=on,file=$ovmfCodePath",
    '-drive', "if=pflash,format=raw,unit=1,file=$ovmfVarsPath"
)

if ($UsbXhci) {
    $arguments += @('-device', 'qemu-xhci,id=xhci')
}

if ($UsbKeyboard) {
    $arguments += @(
        '-vga', 'none',
        '-device', 'VGA,id=ghOStDisplay',
        '-device', 'usb-kbd,bus=xhci.0,display=ghOStDisplay'
    )
}

if ($QmpTcpPort -ne 0) {
    $arguments += @('-qmp', "tcp:127.0.0.1:$QmpTcpPort,server=on,wait=off")
}

if ($IntelIommu) {
    $arguments += @('-device', 'intel-iommu,caching-mode=on,intremap=off')
}

if ($AmdIommu) {
    $arguments += @('-device', 'amd-iommu,dma-remap=on,intremap=off')
}

if ($MonitorTcpPort -ne 0) {
    Write-Host "QEMU monitor: 127.0.0.1:$MonitorTcpPort"
}

if ($QmpTcpPort -ne 0) {
    Write-Host "QEMU QMP: 127.0.0.1:$QmpTcpPort"
}

if ($PSCmdlet.ParameterSetName -eq 'disk') {
    $arguments += @(
        '-device', 'ahci,id=ahci',
        '-drive', "if=none,id=bootdisk,format=raw,file=$DiskImagePath",
        '-device', 'ide-hd,drive=bootdisk,bus=ahci.0'
    )
}
else {
    $resolvedEspDirectoryPath = (Resolve-Path -LiteralPath $EspDirectoryPath).Path
    $qemuFatPath = ($resolvedEspDirectoryPath -replace '\\', '/')
    $expectedBootPath = Join-Path $resolvedEspDirectoryPath 'EFI\BOOT\BOOTX64.EFI'

    if (-not (Test-Path -LiteralPath $expectedBootPath)) {
        throw "Expected fallback UEFI boot path not found: $expectedBootPath"
    }

    $arguments += @('-drive', "format=raw,file=fat:rw:$qemuFatPath")
}

if ($DebugConPath) {
    $debugConDirectory = Split-Path -Parent $DebugConPath

    if ($debugConDirectory) {
        New-Item -ItemType Directory -Path $debugConDirectory -Force | Out-Null
    }

    $arguments += @(
        '-debugcon', "file:$DebugConPath",
        '-global', 'isa-debugcon.iobase=0x402'
    )
}

if ($QemuTracePath) {
    $traceFile = $resolvedQemuTracePath -replace '\\', '/'
    $qemuLogFile = $resolvedQemuLogPath -replace '\\', '/'
    $arguments += @(
        '-d', 'guest_errors',
        '-D', $qemuLogFile,
        '-trace', "enable=input_event_key_qcode,file=$traceFile",
        '-trace', "enable=usb_xhci_xfer_*,file=$traceFile",
        '-trace', "enable=usb_xhci_ep_*,file=$traceFile",
        '-trace', "enable=usb_xhci_fetch_trb,file=$traceFile",
        '-trace', "enable=usb_xhci_queue_event,file=$traceFile",
        '-trace', "enable=usb_packet_state_*,file=$traceFile",
        '-trace', "enable=address_space_map,file=$traceFile",
        '-trace', "enable=hid_kbd_*,file=$traceFile"
    )
}

if ($Gdb -or $GdbWait) {
    $arguments += @('-gdb', 'tcp::1234')
}

if ($GdbWait) {
    $arguments += @('-S')
}

if ($NoGraphic) {
    $arguments += @('-display', 'none')
}

if ($UsbXhci) {
    Write-Host 'USB xHCI controller: enabled'
}

if ($UsbKeyboard) {
    Write-Host 'USB HID keyboard: attached to xHCI'
}

if ($IntelIommu) {
    Write-Host 'Intel VT-d model: enabled (PCI bus mastering remains gated by ghOSt)'
}

if ($AmdIommu) {
    Write-Host 'AMD-Vi model: enabled (PCI bus mastering remains gated by ghOSt)'
}

Write-Host 'Launching ghOSt QEMU session with software emulation only.'
Write-Host "QEMU: $qemuPath"
Write-Host "OVMF code: $ovmfCodePath"
Write-Host "OVMF vars: $ovmfVarsPath"

if ($PSCmdlet.ParameterSetName -eq 'disk') {
    Write-Host "Disk: $DiskImagePath"
}
else {
    Write-Host "ESP directory: $resolvedEspDirectoryPath"
}

if ($DebugConPath) {
    Write-Host "DebugCon: $DebugConPath"
}

if ($SerialLogPath) {
    Write-Host "Serial: $resolvedSerialLogPath"
}

if ($QemuTracePath) {
    Write-Host "QEMU trace: $resolvedQemuTracePath"
    Write-Host "QEMU guest log: $resolvedQemuLogPath"
}

if ($Gdb -or $GdbWait) {
    Write-Host 'GDB stub: tcp::1234'
}

if ($ResetFirmwareState) {
    Write-Host 'Firmware state: reset from template'
}

if ($DryRun) {
    Write-Host ''
    Write-Host 'Dry run command:'
    Write-Host "$qemuPath $($arguments -join ' ')"
    return
}

& $qemuPath @arguments

if ($LASTEXITCODE -ne 0) {
    throw "QEMU exited with code $LASTEXITCODE."
}