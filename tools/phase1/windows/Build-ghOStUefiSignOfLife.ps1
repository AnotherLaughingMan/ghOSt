param(
    [string]$ManifestPath = ([System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\phase0\windows\toolchain.manifest.json'))),

    [string]$OutputRoot = ([System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\..\out\phase1\uefi-sign-of-life'))),

    [string]$Configuration = 'debug',

    [switch]$TestExceptionHandlers,

    [switch]$TestGeneralProtectionHandler,

    [switch]$TestPageFaultHandler,

    [switch]$TestStackGuardHandler,

    [switch]$TestWriteProtectHandler,

    [switch]$TestExecuteProtectHandler,

    [switch]$TestHeapExhaustion
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$testModeCount = 0

foreach ($testMode in @(
    $TestExceptionHandlers,
    $TestGeneralProtectionHandler,
    $TestPageFaultHandler,
    $TestStackGuardHandler,
    $TestWriteProtectHandler,
    $TestExecuteProtectHandler,
    $TestHeapExhaustion
)) {
    if ($testMode) {
        ++$testModeCount
    }
}

if ($testModeCount -gt 1) {
    throw 'Choose only one kernel test mode per build.'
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

function Invoke-CheckedNativeCommand {
    param(
        [string]$ExecutablePath,
        [string[]]$Arguments
    )

    & $ExecutablePath @Arguments

    if ($LASTEXITCODE -ne 0) {
        throw "Command failed with exit code $LASTEXITCODE`: $ExecutablePath"
    }
}

if (-not (Test-Path -LiteralPath $ManifestPath)) {
    throw "Manifest not found: $ManifestPath"
}

$repositoryRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\..'))
$manifest = Get-Content -LiteralPath $ManifestPath -Raw | ConvertFrom-Json

$clangPath = Get-ManifestToolPath -Manifest $manifest -ToolName 'clang'
$nasmPath = Get-ManifestToolPath -Manifest $manifest -ToolName 'nasm'
$llvmBinPath = Split-Path -Parent $clangPath
$ldLldPath = Join-Path $llvmBinPath 'ld.lld.exe'
$lldLinkPath = Join-Path $llvmBinPath 'lld-link.exe'
$llvmObjcopyPath = Join-Path $llvmBinPath 'llvm-objcopy.exe'

if (-not (Test-Path -LiteralPath $lldLinkPath)) {
    throw "Required linker path not found: $lldLinkPath"
}

if (-not (Test-Path -LiteralPath $ldLldPath)) {
    throw "Required stage0 linker path not found: $ldLldPath"
}

if (-not (Test-Path -LiteralPath $llvmObjcopyPath)) {
    throw "Required objcopy path not found: $llvmObjcopyPath"
}

$includeDirectory = Join-Path $repositoryRoot 'boot\uefi\include'
$kernelIncludeDirectory = Join-Path $repositoryRoot 'boot\kernel\include'
$kernelStage0Directory = Join-Path $repositoryRoot 'boot\kernel\stage0'
$kernelStage0AssemblyPath = Join-Path $kernelStage0Directory 'kernel_stage0.asm'
$kernelLogoAssemblyPath = Join-Path $kernelStage0Directory 'kernel_logo.asm'
$kernelLogoAssetDirectory = Join-Path $kernelStage0Directory 'assets'
$kernelLogoAssetPath = Join-Path $kernelLogoAssetDirectory 'ghost_logo_64x64.rgba'
$kernelStage0CPath = Join-Path $kernelStage0Directory 'kernel_stage0.c'
$kernelStage0LinkerScriptPath = Join-Path $kernelStage0Directory 'kernel_stage0.ld'
$kernelArchitectureDirectory = Join-Path $repositoryRoot 'boot\kernel\arch\x86_64'
$kernelInterruptsAssemblyPath = Join-Path $kernelArchitectureDirectory 'kernel_interrupts.asm'
$kernelInterruptsCPath = Join-Path $kernelArchitectureDirectory 'kernel_interrupts.c'
$kernelConsoleCPath = Join-Path $kernelArchitectureDirectory 'kernel_console.c'
$kernelVmmAssemblyPath = Join-Path $kernelArchitectureDirectory 'kernel_vmm.asm'
$kernelVmmCPath = Join-Path $kernelArchitectureDirectory 'kernel_vmm.c'
$kernelVmmBootstrapCPath = Join-Path $kernelArchitectureDirectory 'kernel_vmm_bootstrap.c'
$kernelAcpiCPath = Join-Path $kernelArchitectureDirectory 'kernel_acpi.c'
$kernelApicCPath = Join-Path $kernelArchitectureDirectory 'kernel_apic.c'
$kernelXhciCPath = Join-Path $kernelArchitectureDirectory 'kernel_xhci.c'
$kernelPciCPath = Join-Path $kernelArchitectureDirectory 'kernel_pci.c'
$kernelIommuCPath = Join-Path $kernelArchitectureDirectory 'kernel_iommu.c'
$kernelIommuVtdCPath = Join-Path $kernelArchitectureDirectory 'kernel_iommu_vtd.c'
$kernelIommuAmdViCPath = Join-Path $kernelArchitectureDirectory 'kernel_iommu_amdvi.c'
$kernelApicIoCPath = Join-Path $kernelArchitectureDirectory 'kernel_apic_io.c'
$ghostPmmDirectory = Join-Path $repositoryRoot 'boot\kernel\mm'
$ghostPmmCPath = Join-Path $ghostPmmDirectory 'ghost_pmm.c'
$kernelHeapCPath = Join-Path $ghostPmmDirectory 'ghost_heap.c'
$kernelVersionHeaderPath = Join-Path $kernelIncludeDirectory 'ghost_version.h'
$versionConsistencyScriptPath = Join-Path $repositoryRoot 'tools\phase1\windows\Test-ghOStVersionConsistency.ps1'
$sourceDirectory = Join-Path $repositoryRoot 'boot\uefi\src'

if (-not (Test-Path -LiteralPath $sourceDirectory)) {
    throw "UEFI source directory not found: $sourceDirectory"
}

if (-not (Test-Path -LiteralPath $kernelStage0AssemblyPath)) {
    throw "Kernel stage0 assembly source not found: $kernelStage0AssemblyPath"
}

if (-not (Test-Path -LiteralPath $kernelLogoAssemblyPath) -or
    -not (Test-Path -LiteralPath $kernelLogoAssetPath)) {
    throw "Kernel logo assembly source or RGBA asset not found under: $kernelLogoAssetDirectory"
}

if (-not (Test-Path -LiteralPath $kernelStage0CPath)) {
    throw "Kernel stage0 C source not found: $kernelStage0CPath"
}

if (-not (Test-Path -LiteralPath $kernelStage0LinkerScriptPath)) {
    throw "Kernel stage0 linker script not found: $kernelStage0LinkerScriptPath"
}

foreach ($kernelSourcePath in @(
    $kernelInterruptsAssemblyPath,
    $kernelInterruptsCPath,
    $kernelConsoleCPath,
    $kernelVmmAssemblyPath,
    $kernelVmmCPath,
    $kernelVmmBootstrapCPath,
    $kernelAcpiCPath,
    $kernelApicCPath,
    $kernelXhciCPath,
    $kernelPciCPath,
    $kernelIommuCPath,
    $kernelIommuVtdCPath,
    $kernelIommuAmdViCPath,
    $kernelApicIoCPath
)) {
    if (-not (Test-Path -LiteralPath $kernelSourcePath)) {
        throw "Kernel architecture source not found: $kernelSourcePath"
    }
}

if (-not (Test-Path -LiteralPath $ghostPmmCPath)) {
    throw "Ghost PMM C source not found: $ghostPmmCPath"
}

if (-not (Test-Path -LiteralPath $kernelHeapCPath)) {
    throw "Kernel heap C source not found: $kernelHeapCPath"
}

if (-not (Test-Path -LiteralPath $kernelVersionHeaderPath)) {
    throw "Kernel version header not found: $kernelVersionHeaderPath"
}

if (-not (Test-Path -LiteralPath $versionConsistencyScriptPath)) {
    throw "Version consistency script not found: $versionConsistencyScriptPath"
}

$sourcePaths = @(Get-ChildItem -LiteralPath $sourceDirectory -Filter '*.c' | Sort-Object Name | Select-Object -ExpandProperty FullName)

if ($sourcePaths.Count -eq 0) {
    throw "No UEFI source files found under: $sourceDirectory"
}

$configurationRoot = Join-Path $OutputRoot $Configuration
$objectDirectory = Join-Path $configurationRoot 'obj'
$binaryDirectory = Join-Path $configurationRoot 'bin'
$espRoot = Join-Path $configurationRoot 'esp'
$efiBootDirectory = Join-Path $espRoot 'EFI\BOOT'
$kernelPayloadEspDirectory = Join-Path $espRoot 'ghOSt'

New-Item -ItemType Directory -Path $objectDirectory -Force | Out-Null
New-Item -ItemType Directory -Path $binaryDirectory -Force | Out-Null
New-Item -ItemType Directory -Path $efiBootDirectory -Force | Out-Null
New-Item -ItemType Directory -Path $kernelPayloadEspDirectory -Force | Out-Null

$efiPath = Join-Path $binaryDirectory 'ghost-sign-of-life.efi'
$pdbPath = Join-Path $binaryDirectory 'ghost-sign-of-life.pdb'
$kernelPayloadElfPath = Join-Path $binaryDirectory 'kernel.elf'
$kernelPayloadBinaryPath = Join-Path $binaryDirectory 'kernel.bin'
$legacyKernelPayloadBinaryPath = Join-Path $binaryDirectory 'kernel-stage0.bin'
$kernelStage0AssemblyObjectPath = Join-Path $objectDirectory 'kernel_stage0_asm.o'
$kernelLogoAssemblyObjectPath = Join-Path $objectDirectory 'kernel_logo.o'
$kernelStage0CObjectPath = Join-Path $objectDirectory 'kernel_stage0_c.o'
$kernelInterruptsAssemblyObjectPath = Join-Path $objectDirectory 'kernel_interrupts_asm.o'
$kernelVmmAssemblyObjectPath = Join-Path $objectDirectory 'kernel_vmm_asm.o'
$kernelInterruptsCObjectPath = Join-Path $objectDirectory 'kernel_interrupts_c.o'
$kernelConsoleCObjectPath = Join-Path $objectDirectory 'kernel_console_c.o'
$kernelVmmCObjectPath = Join-Path $objectDirectory 'kernel_vmm_c.o'
$kernelVmmBootstrapCObjectPath = Join-Path $objectDirectory 'kernel_vmm_bootstrap_c.o'
$kernelAcpiCObjectPath = Join-Path $objectDirectory 'kernel_acpi_c.o'
$kernelApicCObjectPath = Join-Path $objectDirectory 'kernel_apic_c.o'
$kernelXhciCObjectPath = Join-Path $objectDirectory 'kernel_xhci_c.o'
$kernelPciCObjectPath = Join-Path $objectDirectory 'kernel_pci_c.o'
$kernelIommuCObjectPath = Join-Path $objectDirectory 'kernel_iommu_c.o'
$kernelIommuVtdCObjectPath = Join-Path $objectDirectory 'kernel_iommu_vtd_c.o'
$kernelIommuAmdViCObjectPath = Join-Path $objectDirectory 'kernel_iommu_amdvi_c.o'
$kernelApicIoCObjectPath = Join-Path $objectDirectory 'kernel_apic_io_c.o'
$ghostPmmCObjectPath = Join-Path $objectDirectory 'ghost_pmm_c.o'
$kernelHeapCObjectPath = Join-Path $objectDirectory 'ghost_heap_c.o'
$espBootPath = Join-Path $efiBootDirectory 'BOOTX64.EFI'
$kernelPayloadEspPath = Join-Path $kernelPayloadEspDirectory 'kernel.bin'
$legacyKernelPayloadEspPath = Join-Path $kernelPayloadEspDirectory 'kernel-stage0.bin'
$startupScriptPath = Join-Path $espRoot 'startup.nsh'

$objectPaths = @()

Write-Host 'Building ghOSt UEFI sign-of-life artifact.'
Write-Host "Compiler: $clangPath"
Write-Host "Assembler: $nasmPath"
Write-Host "Stage0 linker: $ldLldPath"
Write-Host "Linker: $lldLinkPath"
Write-Host "Sources: $($sourcePaths.Count)"

& $versionConsistencyScriptPath -RepositoryRoot $repositoryRoot

Remove-Item -LiteralPath $legacyKernelPayloadBinaryPath -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $legacyKernelPayloadEspPath -Force -ErrorAction SilentlyContinue

$stage0AssemblyArgs = @(
    '-f', 'elf64',
    $kernelStage0AssemblyPath,
    '-o', $kernelStage0AssemblyObjectPath
)

Invoke-CheckedNativeCommand -ExecutablePath $nasmPath -Arguments $stage0AssemblyArgs

$kernelLogoAssemblyArgs = @(
    '-f', 'elf64',
    ('-I' + $kernelLogoAssetDirectory + '\'),
    $kernelLogoAssemblyPath,
    '-o', $kernelLogoAssemblyObjectPath
)

Invoke-CheckedNativeCommand -ExecutablePath $nasmPath -Arguments $kernelLogoAssemblyArgs

$stage0CompileArgs = @(
    '--target=x86_64-unknown-none-elf',
    '-ffreestanding',
    '-fno-builtin',
    '-fpie',
    '-fno-stack-protector',
    '-mno-red-zone',
    '-std=c11',
    '-Wall',
    '-Wextra',
    '-Werror',
    '-O2',
    '-g',
    '-I', $includeDirectory,
    '-I', $kernelIncludeDirectory,
    '-c', $kernelStage0CPath,
    '-o', $kernelStage0CObjectPath
)

if ($TestExceptionHandlers) {
    $stage0CompileArgs += '-DGHOST_TEST_EXCEPTION_HANDLERS=1'
}

if ($TestGeneralProtectionHandler) {
    $stage0CompileArgs += '-DGHOST_TEST_GENERAL_PROTECTION_HANDLER=1'
}

if ($TestPageFaultHandler) {
    $stage0CompileArgs += '-DGHOST_TEST_PAGE_FAULT_HANDLER=1'
}

if ($TestStackGuardHandler) {
    $stage0CompileArgs += '-DGHOST_TEST_STACK_GUARD_HANDLER=1'
}

if ($TestWriteProtectHandler) {
    $stage0CompileArgs += '-DGHOST_TEST_WRITE_PROTECT_HANDLER=1'
}

if ($TestExecuteProtectHandler) {
    $stage0CompileArgs += '-DGHOST_TEST_EXECUTE_PROTECT_HANDLER=1'
}

if ($TestHeapExhaustion) {
    $stage0CompileArgs += '-DGHOST_HEAP_TEST_EXHAUSTION=1'
}

Invoke-CheckedNativeCommand -ExecutablePath $clangPath -Arguments $stage0CompileArgs

$ghostPmmCompileArgs = @(
    '--target=x86_64-unknown-none-elf',
    '-ffreestanding',
    '-fno-builtin',
    '-fpie',
    '-fno-stack-protector',
    '-mno-red-zone',
    '-std=c11',
    '-Wall',
    '-Wextra',
    '-Werror',
    '-O2',
    '-g',
    '-I', $includeDirectory,
    '-I', $kernelIncludeDirectory,
    '-c', $ghostPmmCPath,
    '-o', $ghostPmmCObjectPath
)

$kernelHeapCompileArgs = @(
    '--target=x86_64-unknown-none-elf',
    '-ffreestanding',
    '-fno-builtin',
    '-fpie',
    '-fno-stack-protector',
    '-mno-red-zone',
    '-std=c11',
    '-Wall',
    '-Wextra',
    '-Werror',
    '-O2',
    '-g',
    '-I', $includeDirectory,
    '-I', $kernelIncludeDirectory,
    '-c', $kernelHeapCPath,
    '-o', $kernelHeapCObjectPath
)

if ($TestHeapExhaustion) {
    $kernelHeapCompileArgs += '-DGHOST_HEAP_TEST_EXHAUSTION=1'
}

Invoke-CheckedNativeCommand -ExecutablePath $clangPath -Arguments $ghostPmmCompileArgs
Invoke-CheckedNativeCommand -ExecutablePath $clangPath -Arguments $kernelHeapCompileArgs

$kernelInterruptsAssemblyArgs = @(
    '-f', 'elf64',
    $kernelInterruptsAssemblyPath,
    '-o', $kernelInterruptsAssemblyObjectPath
)

Invoke-CheckedNativeCommand -ExecutablePath $nasmPath -Arguments $kernelInterruptsAssemblyArgs

$kernelVmmAssemblyArgs = @(
    '-f', 'elf64',
    $kernelVmmAssemblyPath,
    '-o', $kernelVmmAssemblyObjectPath
)

Invoke-CheckedNativeCommand -ExecutablePath $nasmPath -Arguments $kernelVmmAssemblyArgs

$kernelArchitectureCompileArgs = @(
    '--target=x86_64-unknown-none-elf',
    '-ffreestanding',
    '-fno-builtin',
    '-fpie',
    '-fno-stack-protector',
    '-mno-red-zone',
    '-std=c11',
    '-Wall',
    '-Wextra',
    '-Werror',
    '-O2',
    '-g',
    '-I', $includeDirectory,
    '-I', $kernelIncludeDirectory
)

if ($TestExceptionHandlers) {
    $kernelArchitectureCompileArgs += '-DGHOST_TEST_EXCEPTION_HANDLERS=1'
}

if ($TestGeneralProtectionHandler) {
    $kernelArchitectureCompileArgs += '-DGHOST_TEST_GENERAL_PROTECTION_HANDLER=1'
}

if ($TestPageFaultHandler) {
    $kernelArchitectureCompileArgs += '-DGHOST_TEST_PAGE_FAULT_HANDLER=1'
}

$kernelInterruptsCompileArgs = $kernelArchitectureCompileArgs + @(
    '-c', $kernelInterruptsCPath,
    '-o', $kernelInterruptsCObjectPath
)
$kernelConsoleCompileArgs = $kernelArchitectureCompileArgs + @(
    '-c', $kernelConsoleCPath,
    '-o', $kernelConsoleCObjectPath
)
$kernelVmmCompileArgs = $kernelArchitectureCompileArgs + @(
    '-c', $kernelVmmCPath,
    '-o', $kernelVmmCObjectPath
)
$kernelVmmBootstrapCompileArgs = $kernelArchitectureCompileArgs + @(
    '-c', $kernelVmmBootstrapCPath,
    '-o', $kernelVmmBootstrapCObjectPath
)
$kernelAcpiCompileArgs = $kernelArchitectureCompileArgs + @(
    '-c', $kernelAcpiCPath,
    '-o', $kernelAcpiCObjectPath
)
$kernelApicCompileArgs = $kernelArchitectureCompileArgs + @(
    '-c', $kernelApicCPath,
    '-o', $kernelApicCObjectPath
)
$kernelApicIoCompileArgs = $kernelArchitectureCompileArgs + @(
    '-c', $kernelApicIoCPath,
    '-o', $kernelApicIoCObjectPath
)
$kernelXhciCompileArgs = $kernelArchitectureCompileArgs + @(
    '-c', $kernelXhciCPath,
    '-o', $kernelXhciCObjectPath
)
$kernelPciCompileArgs = $kernelArchitectureCompileArgs + @(
    '-c', $kernelPciCPath,
    '-o', $kernelPciCObjectPath
)
$kernelIommuCompileArgs = $kernelArchitectureCompileArgs + @(
    '-c', $kernelIommuCPath,
    '-o', $kernelIommuCObjectPath
)
$kernelIommuVtdCompileArgs = $kernelArchitectureCompileArgs + @(
    '-c', $kernelIommuVtdCPath,
    '-o', $kernelIommuVtdCObjectPath
)
$kernelIommuAmdViCompileArgs = $kernelArchitectureCompileArgs + @(
    '-c', $kernelIommuAmdViCPath,
    '-o', $kernelIommuAmdViCObjectPath
)

Invoke-CheckedNativeCommand -ExecutablePath $clangPath -Arguments $kernelInterruptsCompileArgs
Invoke-CheckedNativeCommand -ExecutablePath $clangPath -Arguments $kernelConsoleCompileArgs
Invoke-CheckedNativeCommand -ExecutablePath $clangPath -Arguments $kernelVmmCompileArgs
Invoke-CheckedNativeCommand -ExecutablePath $clangPath -Arguments $kernelVmmBootstrapCompileArgs
Invoke-CheckedNativeCommand -ExecutablePath $clangPath -Arguments $kernelAcpiCompileArgs
Invoke-CheckedNativeCommand -ExecutablePath $clangPath -Arguments $kernelApicCompileArgs
Invoke-CheckedNativeCommand -ExecutablePath $clangPath -Arguments $kernelApicIoCompileArgs
Invoke-CheckedNativeCommand -ExecutablePath $clangPath -Arguments $kernelXhciCompileArgs
Invoke-CheckedNativeCommand -ExecutablePath $clangPath -Arguments $kernelPciCompileArgs
Invoke-CheckedNativeCommand -ExecutablePath $clangPath -Arguments $kernelIommuCompileArgs
Invoke-CheckedNativeCommand -ExecutablePath $clangPath -Arguments $kernelIommuVtdCompileArgs
Invoke-CheckedNativeCommand -ExecutablePath $clangPath -Arguments $kernelIommuAmdViCompileArgs

$stage0LinkArgs = @(
    '-T', $kernelStage0LinkerScriptPath,
    '-nostdlib',
    '-static',
    '--gc-sections',
    '-o', $kernelPayloadElfPath,
    $kernelStage0AssemblyObjectPath,
    $kernelLogoAssemblyObjectPath,
    $kernelStage0CObjectPath,
    $ghostPmmCObjectPath,
    $kernelHeapCObjectPath,
    $kernelInterruptsAssemblyObjectPath,
    $kernelVmmAssemblyObjectPath,
    $kernelInterruptsCObjectPath,
    $kernelConsoleCObjectPath,
    $kernelVmmCObjectPath,
    $kernelVmmBootstrapCObjectPath,
    $kernelAcpiCObjectPath,
    $kernelApicCObjectPath,
    $kernelApicIoCObjectPath,
    $kernelXhciCObjectPath,
    $kernelPciCObjectPath,
    $kernelIommuCObjectPath,
    $kernelIommuVtdCObjectPath,
    $kernelIommuAmdViCObjectPath
)

Invoke-CheckedNativeCommand -ExecutablePath $ldLldPath -Arguments $stage0LinkArgs

$stage0ObjcopyArgs = @(
    '-O', 'binary',
    $kernelPayloadElfPath,
    $kernelPayloadBinaryPath
)

Invoke-CheckedNativeCommand -ExecutablePath $llvmObjcopyPath -Arguments $stage0ObjcopyArgs

foreach ($sourcePath in $sourcePaths) {
    $objectPath = Join-Path $objectDirectory ([System.IO.Path]::GetFileNameWithoutExtension($sourcePath) + '.obj')
    $compileArgs = @(
        '--target=x86_64-pc-win32-coff',
        '-ffreestanding',
        '-fno-builtin',
        '-fno-stack-protector',
        '-fshort-wchar',
        '-mno-red-zone',
        '-std=c11',
        '-Wall',
        '-Wextra',
        '-Werror',
        '-O2',
        '-g',
        '-I', $includeDirectory,
        '-c', $sourcePath,
        '-o', $objectPath
    )

    Invoke-CheckedNativeCommand -ExecutablePath $clangPath -Arguments $compileArgs
    $objectPaths += $objectPath
}

$linkArgs = @(
    '/machine:x64',
    '/subsystem:efi_application',
    '/dll',
    '/entry:efi_main',
    '/nodefaultlib',
    '/incremental:no',
    '/opt:ref',
    '/opt:icf',
    '/debug:full',
    "/out:$efiPath",
    "/pdb:$pdbPath"
) + $objectPaths

Invoke-CheckedNativeCommand -ExecutablePath $lldLinkPath -Arguments $linkArgs

Copy-Item -LiteralPath $efiPath -Destination $espBootPath -Force
Copy-Item -LiteralPath $kernelPayloadBinaryPath -Destination $kernelPayloadEspPath -Force

$startupScriptContent = @(
    'echo -off',
    'map -r',
    'if exist fs0:\EFI\BOOT\BOOTX64.EFI then',
    '  echo ghOSt startup.nsh launching fs0:\EFI\BOOT\BOOTX64.EFI',
    '  fs0:\EFI\BOOT\BOOTX64.EFI',
    '  goto done',
    'endif',
    'if exist fs1:\EFI\BOOT\BOOTX64.EFI then',
    '  echo ghOSt startup.nsh launching fs1:\EFI\BOOT\BOOTX64.EFI',
    '  fs1:\EFI\BOOT\BOOTX64.EFI',
    '  goto done',
    'endif',
    'echo ghOSt startup.nsh could not find EFI\BOOT\BOOTX64.EFI',
    'map -r',
    'goto done',
    ':done',
    'exit'
) -join "`r`n"

Set-Content -LiteralPath $startupScriptPath -Value $startupScriptContent -NoNewline

Write-Host ''
Write-Host 'Build outputs:'
Write-Host "EFI artifact: $efiPath"
Write-Host "ESP staging root: $espRoot"
Write-Host "Fallback boot path: $espBootPath"
Write-Host "Kernel payload binary: $kernelPayloadBinaryPath"
Write-Host "Kernel payload: $kernelPayloadEspPath"
Write-Host "Startup script: $startupScriptPath"