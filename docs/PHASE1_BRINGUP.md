# ghOSt Phase 1 Bring-up Guide

This document describes the exact build, boot, and debug workflow for the
Phase 1 ghOSt UEFI bring-up milestone. It covers:

- building the first UEFI sign-of-life artifact;
- booting it in QEMU with the staged-ESP fast-path;
- packaging it into a real bootable `.img`;
- attaching a debugger via LLDB and the QEMU GDB stub.

---

## Prerequisites

The Phase 0 Windows toolchain must already be installed and passing the verifier.
Run the verifier if you are unsure:

```powershell
pwsh -File .\tools\phase0\windows\Test-Phase0Toolchain.ps1
```

All scripts below are run from the repository root (`C:\Projects\C\GhostOS`).
All output goes under `out\phase1\uefi-sign-of-life\` (git-ignored).

---

## Step 1: Build the UEFI sign-of-life artifact

```powershell
pwsh -File .\tools\phase1\windows\Build-ghOStUefiSignOfLife.ps1
```

On success the script prints:

```
Building ghOSt UEFI sign-of-life artifact.
Compiler: C:\Dev\Tools\llvm\bin\clang.exe
Assembler: C:\Dev\Tools\nasm\nasm.exe
Stage0 linker: C:\Dev\Tools\llvm\bin\ld.lld.exe
Linker:   C:\Dev\Tools\llvm\bin\lld-link.exe

Build outputs:
EFI artifact:    out\phase1\uefi-sign-of-life\debug\bin\ghost-sign-of-life.efi
ESP staging root: out\phase1\uefi-sign-of-life\debug\esp
Fallback boot path: out\phase1\uefi-sign-of-life\debug\esp\EFI\BOOT\BOOTX64.EFI
Kernel payload binary: out\phase1\uefi-sign-of-life\debug\bin\kernel.bin
```

Source files involved:

| File                             | Role                                                          |
| -------------------------------- | ------------------------------------------------------------- |
| `boot\uefi\include\ghost_uefi.h` | Minimal internal UEFI type and protocol definitions           |
| `boot\uefi\src\sign_of_life.c`   | First UEFI application; emits banner via debugcon and console |

Compiler flags summary (see the script for the full list):

| Flag                            | Purpose                                                        |
| ------------------------------- | -------------------------------------------------------------- |
| `--target=x86_64-pc-win32-coff` | Emit PE/COFF for UEFI                                          |
| `-ffreestanding -fno-builtin`   | No libc, no runtime assumptions                                |
| `-mno-red-zone`                 | Required for UEFI; firmware interrupts use the stack red zone  |
| `-fshort-wchar`                 | `wchar_t` = 2 bytes, matching UEFI `CHAR16`                    |
| `-fno-stack-protector`          | No stack canary; no runtime support for it in firmware context |

Linker flags summary:

| Flag                         | Purpose                                                               |
| ---------------------------- | --------------------------------------------------------------------- |
| `/subsystem:efi_application` | Mark the PE as a UEFI application                                     |
| `/entry:efi_main`            | Set the UEFI entry point                                              |
| `/nodefaultlib`              | No CRT imports                                                        |
| `/dll`                       | Required for UEFI PE ABI; produces a DLL-style PE with a single entry |

---

## Step 2a: Quick boot via staged ESP (no image file needed)

This is the fastest iteration path. QEMU presents the staging directory as a
FAT volume; OVMF finds `EFI\BOOT\BOOTX64.EFI` and boots it automatically.
The build also emits `startup.nsh` into the ESP root so that, if OVMF drops to
the internal shell first, the shell still auto-launches `BOOTX64.EFI` from the
staged tree.

```powershell
pwsh -File .\tools\phase0\windows\Start-ghOStQemu.ps1 `
    -EspDirectoryPath .\out\phase1\uefi-sign-of-life\debug\esp `
    -DebugConPath .\out\phase1\uefi-sign-of-life\debug\qemu-debug.log `
    -NoGraphic
```

Expected terminal output from the QEMU serial console:

```
BdsDxe: loading Boot0001 "UEFI QEMU QEMU USB HARDDRIVE ..."
BdsDxe: starting Boot0001 "UEFI QEMU QEMU USB HARDDRIVE ..."
ghOSt Phase 1 UEFI sign-of-life
toolchain=clang+lld-link target=x86_64-pc-win32-coff
kernel_payload loaded size=996 bytes
kernel_payload entry_point=0x...
kernel_payload header_ok
kernel_payload abi_ok
kernel_payload ownership=kernel
acpi rsdp=0x... revision=2
gop mode=0 resolution=1280x800 format=BGRR8 ppsl=1280
gop framebuffer_base=0x80000000 framebuffer_size=0x3E8000
memory_map descriptors=... descriptor_size=48 version=1
usable type=Conventional start=0x... pages=... bytes=0x...
usable_after_exit_total=0x... bytes
boot_info revision=2 size=176 flags=0x1F
boot_info kernel_base=0x... kernel_size=0x... kernel_flags=0x1F
boot_info framebuffer_base=0x... framebuffer_size=0x... framebuffer_flags=0x3
boot_info memory_map_base=0x... memory_map_size=0x... map_key=0x... memory_map_flags=0x5
boot_info kernel_stack_base=0x... kernel_stack_size=0x10000 kernel_stack_top=0x... kernel_stack_flags=0xF
boot_info acpi_rsdp=0x... revision=2
exit_boot_services map_ready key=0x... flags=0x7
exit_boot_services ok
kernel_entry jumping
ghOSt kernel v0.1.0
kernel_stage0 entered
kernel_stage0 interrupts_ready
kernel_stage0 boot_info_ok
kernel_stage0 pmm_ok pages_total=131072 pages_usable=<N> pages_free=<N> bitmap_base=0x1000
kernel_stage0 vmm_init
kernel_stage0 vmm_ready root=0x<addr> kernel_virtual=0xFFFFFFFF80000000 direct_map=0xFFFF800000000000
kernel_stage0 higher_half_switch
kernel_stage0 higher_half_ok rip=0xFFFFFFFF8...
kernel_stage0 identity_map_removed
kernel_stage0 stack_guard_ready guard_page=0xFFFF900000000000 stack_top=0xFFFF900000011000
kernel_stage0 vmm_map_unmap_ok
kernel_stage0 pci_dma_quiesced buses=<N> functions=<N> bus_masters_cleared=<N>
kernel_stage0 usb_xhci_unavailable status=2
kernel_stage0 iommu_discovery dmar=status:2 dmar_opt_out=unknown ivrs=status:2 dma_translation=not_initialized
kernel_stage0 iommu_translation_unavailable status=2 bus_master=off
kernel_stage0 pmm_after_vmm pages_free=<N>
kernel_stage0 heap_ready
kernel_stage0 framebuffer_ok
kernel_stage0 apic_ready mode=<xapic|x2apic> timer_hz=100 uart_irq=on
kernel_stage0 monitor_ready
ghOSt diagnostic monitor; type help
ghOSt>
```

The same banner, kernel-payload summary, GOP summary, and memory-map summary also appear in
`qemu-debug.log` via the QEMU `isa-debugcon` device wired to port `0x402`.
Descriptor counts, framebuffer addresses, and resolution values are
machine-specific; do not expect an exact byte-for-byte match with the sample
above. The current loader also opens `\ghOSt\kernel.bin` from the ESP,
copies it into loader-owned pool memory, validates its first real ghOSt kernel
image header, resolves the payload entry address, validates the loader-to-kernel
entry ABI, and prepares a boot-info handoff
structure that captures the loaded payload address, entry point, framebuffer
details, the latest UEFI memory map buffer plus map key, and a dedicated
loader-owned kernel stack. The handoff now makes ownership explicit: after the
jump, the kernel owns the loaded payload buffer, the final memory-map buffer,
and the early kernel stack, while the framebuffer descriptor is only a borrowed
MMIO description and must not be freed or repurposed as normal RAM. The loader
then writes a tiny checkerboard test
pattern into the top-left corner of the GOP framebuffer when the firmware
exposes a direct 32-bit RGB/BGR layout. After a final memory-map refresh, the
loader marks that map as the final exit-ready snapshot, successfully calls
`ExitBootServices()`, and transfers control into
`kernel.bin`, the first ghOSt-owned kernel image format built from an assembly
entry shim plus a
freestanding C initialization stub. The payload switches to the provided kernel
stack immediately, validates the boot-info contract, remains headless-safe when
no framebuffer is present, paints a framebuffer block when GOP data exists, and
then halts.

---

## Step 2b: Package into a real bootable `.img`

Use this when you need a proper disk image file (e.g., for VMware or future
hardware testing).

> **Requires elevation.** `diskpart` needs administrator access to attach a
> virtual disk. Run the terminal as Administrator.

```powershell
pwsh -File .\tools\phase1\windows\New-ghOStUefiImage.ps1
```

The script:

1. Creates a temporary fixed-size 64 MiB VHD staging disk via `diskpart`.
2. Attaches that VHD as a virtual disk with `diskpart`.
3. Initializes GPT, creates a 60 MiB EFI System Partition (FAT32), and
   assigns it a temporary drive letter `Z:`.
4. Copies the full staged ESP tree, including `EFI\BOOT\BOOTX64.EFI`,
   `ghOSt\kernel.bin`, and `startup.nsh`.
5. Removes the drive letter, detaches the staging VHD, and converts it into
   the final raw `.img`.

Output:

```
out\phase1\uefi-sign-of-life\debug\ghost-uefi.img
```

Boot the resulting image:

```powershell
pwsh -File .\tools\phase0\windows\Start-ghOStQemu.ps1 `
    -DiskImagePath .\out\phase1\uefi-sign-of-life\debug\ghost-uefi.img `
    -DebugConPath .\out\phase1\uefi-sign-of-life\debug\qemu-debug.log `
    -NoGraphic
```

Optionally, add `-Boot` to `New-ghOStUefiImage.ps1` to build and boot in one
command. If you want direct post-`ExitBootServices()` validation from the
packaged image path, pass `-DebugConPath` through that same command:

```powershell
pwsh -File .\tools\phase1\windows\New-ghOStUefiImage.ps1 `
  -Boot `
  -NoGraphic `
  -DebugConPath .\out\phase1\uefi-sign-of-life\debug\logs\qemu-packaged-debugcon.log
```

In this headless packaged-image path, the launcher now resets the OVMF vars
store from the bundled template before booting the freshly generated disk image
and redirects serial output to `out\phase1\uefi-sign-of-life\debug\ghost-uefi.serial.log`.
That avoids stale NVRAM boot entries and removes terminal input from the UEFI
shell path, making packaged-image validation deterministic instead of depending
on `startup.nsh` running inside an interactive `stdio` session.

Treat the `debugcon` log as the authoritative source for post-handoff
validation; a successful packaged-image run will continue with
`exit_boot_services ok`, `kernel_entry jumping`, and the `kernel_stage0 ...`
markers. The serial log should now begin with a direct fixed-disk boot such as
`BdsDxe: loading Boot0001 "UEFI QEMU HARDDISK ..."` followed by the ghOSt
loader banner, rather than dropping to the internal shell first.

Dry-run the full sequence first to preview what will happen:

```powershell
pwsh -File .\tools\phase1\windows\New-ghOStUefiImage.ps1 -DryRun
```

---

## Step 3: Attach LLDB for source-level debugging

Launch QEMU with the GDB stub open and execution halted at reset:

```powershell
pwsh -File .\tools\phase0\windows\Start-ghOStQemu.ps1 `
    -EspDirectoryPath .\out\phase1\uefi-sign-of-life\debug\esp `
    -NoGraphic `
    -Gdb `
    -GdbWait
```

The `-GdbWait` flag adds `-S` so QEMU pauses before executing the first
firmware instruction. QEMU will print nothing and wait.

In a second terminal, attach LLDB:

```powershell
pwsh -File .\tools\phase1\windows\Start-ghOStGdb.ps1
```

LLDB loads the `.efi` symbol file and connects to `localhost:1234`. Useful
LLDB commands once attached:

```
# Set a breakpoint on the ghOSt entry point
breakpoint set --name efi_main

# Resume execution
continue

# Inspect a variable
frame variable system_table

# Print the next few instructions
disassemble --count 10
```

> **Note on symbol addressing:** UEFI loads `.efi` images at a runtime
> base address chosen by firmware, not the link-time base. The first time you
> hit `efi_main`, LLDB may show the correct source line if ASLR happens to
> match, but rebasing the module manually is necessary for fully accurate
> symbol resolution. A helper for this will be added in a later milestone.

---

## Expected sign-of-life output

The `qemu-debug.log` file should begin with:

```
ghOSt Phase 1 UEFI sign-of-life
toolchain=clang+lld-link target=x86_64-pc-win32-coff
kernel_payload loaded size=
kernel_payload entry_point=
kernel_payload header_ok
kernel_payload abi_ok
acpi rsdp=
gop mode=
gop framebuffer_base=
memory_map descriptors=
usable_after_exit_total=
boot_info revision=
boot_info kernel_base=
boot_info framebuffer_base=
boot_info memory_map_base=
boot_info kernel_stack_base=
boot_info acpi_rsdp=
exit_boot_services ok
kernel_entry jumping
kernel_stage0 entered
kernel_stage0 boot_info_ok
kernel_stage0 pmm_init
kernel_stage0 pmm_ok pages_total=131072 pages_usable=<N> pages_free=<N> bitmap_base=0x<addr>
kernel_stage0 vmm_init
kernel_stage0 vmm_ready root=0x<addr> kernel_virtual=0xFFFFFFFF80000000 direct_map=0xFFFF800000000000
kernel_stage0 higher_half_switch
kernel_stage0 higher_half_ok rip=0xFFFFFFFF8...
kernel_stage0 identity_map_removed
kernel_stage0 stack_guard_ready guard_page=0xFFFF900000000000 stack_top=0xFFFF900000011000
kernel_stage0 vmm_map_unmap_ok
kernel_stage0 pmm_after_vmm pages_free=<N>
kernel_stage0 framebuffer_ok
kernel_stage0 apic_ready mode=<xapic|x2apic> timer_hz=100 uart_irq=on
kernel_stage0 monitor_ready
ghOSt diagnostic monitor; type help
ghOSt>
```

`pages_total` equals the highest physical RAM address divided by 4096. On the
512 MiB QEMU machine this is 131072. `pages_free` is slightly less than
`pages_usable` because the bitmap occupies a few pages of EfiConventionalMemory
and physical page zero is reserved. The bitmap base must be nonzero because
zero is the PMM's allocation-failure sentinel.

### Verify the runtime stack guard

Build and boot the intentional guard-page fault test:

```powershell
pwsh -File .\tools\phase1\windows\Build-ghOStUefiSignOfLife.ps1 `
    -Configuration debug-stack-guard `
    -TestStackGuardHandler
pwsh -File .\tools\phase0\windows\Start-ghOStQemu.ps1 `
    -EspDirectoryPath .\out\phase1\uefi-sign-of-life\debug-stack-guard\esp `
    -NoGraphic
```

The serial output should report `kernel_stage0 stack_guard_ready`, then the
intentional test should fault with `vector=14` and `cr2=0xFFFF900000000000`.
The kernel stack is mapped at `0xFFFF900000001000`; the preceding page is left
unmapped. Close QEMU after the test halts.

The kernel writes diagnostics to both QEMU debugcon and COM1 (115200 8N1), and
uses APIC-routed COM1 IRQ4 for monitor input when available, with a polled
fallback. The kernel installs its own GDT, TSS, and exception IDT before PMM
initialization. It discovers ACPI through the UEFI configuration-table handoff,
parses MADT, masks the legacy PIC and all IOAPIC pins, then routes COM1 IRQ4 and
enables a calibrated 100 Hz local-APIC timer. Other device IRQs remain masked.
QEMU currently reports `mode=xapic`; x2APIC is selected when CPUID advertises
support.

The framebuffer shows the supplied ghOSt logo during kernel bring-up and keeps
a smaller mark in the diagnostic-console header. The compact 64x64 RGBA asset
is generated from `boot\kernel\stage0\assets\Ghost-New-Modern-02.png` with:

```powershell
python .\tools\phase1\Convert-ghOStLogoAsset.py
```

Run the converter after replacing the source image and before rebuilding.

### Run the serial diagnostic monitor

The QEMU display now shows the diagnostic text monitor and mirrors its output
to COM1. To open the GUI **and a separate PowerShell window** for that serial
mirror, run this from the repository root:

```powershell
pwsh -NoProfile -File .\tools\phase0\windows\Start-ghOStQemuPreview.ps1
```

The new PowerShell window stays open while QEMU is running. Type `help` there
and press Enter; the command and response appear in both the PowerShell window
and QEMU display. QEMU does not open a PowerShell window by itself. To use the
original launcher directly, run it from an already-open PowerShell terminal
without `-SerialLogPath`:

```powershell
pwsh -File .\tools\phase0\windows\Start-ghOStQemu.ps1 `
    -EspDirectoryPath .\out\phase1\uefi-sign-of-life\debug\esp `
    -NoGraphic
```

Type `help`, `version`, `meminfo`, `vmm`, `heap`, `usb`, `ticks`, or `halt` in the
integrated terminal. The `heap` command reports arena, allocation, and free
byte counts. The kernel heap uses PMM-backed 1 MiB buddy arenas, allocated
lazily up to 64 arenas (64 MiB). It retains its initial arena and returns other
fully coalesced arenas to the PMM. The normal boot smoke test exercises
splitting, coalescing, alignment, and arena growth. A separate QEMU build can
exercise the arena limit:

```powershell
pwsh -File .\tools\phase1\windows\Build-ghOStUefiSignOfLife.ps1 `
    -Configuration debug-heap-exhaustion `
    -TestHeapExhaustion
```

Boot the `debug-heap-exhaustion` ESP and check for
`kernel_stage0 heap_capacity_test_ok`. This test temporarily fills the heap to
its 64-arena cap, checks the next allocation fails with the limit status, then
frees the blocks and returns the extra arenas to the PMM. This is a temporary
kernel diagnostic monitor, not the planned user-mode shell. When APIC
initialization succeeds, `ticks` reports the calibrated 100 Hz local-APIC
timer count.

### Verify the runtime stack guard

Build and boot the intentional guard-page fault test:

```powershell
pwsh -File .\tools\phase1\windows\Build-ghOStUefiSignOfLife.ps1 `
    -Configuration debug-stack-guard `
    -TestStackGuardHandler
pwsh -File .\tools\phase0\windows\Start-ghOStQemu.ps1 `
    -EspDirectoryPath .\out\phase1\uefi-sign-of-life\debug-stack-guard\esp `
    -NoGraphic
```

Expect `kernel_stage0 stack_guard_ready`, followed by a test page fault with
`vector=14` and `cr2=0xFFFF900000000000`. The active stack starts at
`0xFFFF900000001000`; the preceding page is intentionally unmapped. Close QEMU
after the expected fault halts the test kernel.

### xHCI controller discovery smoke test

Start the normal staged ESP with QEMU's xHCI controller enabled:

```powershell
pwsh -File .\tools\phase0\windows\Start-ghOStQemu.ps1 `
    -EspDirectoryPath .\out\phase1\uefi-sign-of-life\debug\esp `
    -DebugConPath .\out\phase1\uefi-sign-of-life\debug\xhci.log `
    -NoGraphic `
    -UsbXhci
```

The boot log should contain `kernel_stage0 usb_xhci_ready` with the PCI BDF,
vendor/device IDs, HCI version, port count, `pci_command`, and `bus_master=off`.
The monitor's `usb` command reports the controller and PCI command state. This
milestone scans all ACPI MCFG buses and clears/readback-verifies PCI Bus Master
enable, then scans PCIe segment 0, bus 0 for xHCI and resets that controller.
With IOMMU enabled, it maps controller command/event rings, resets a connected
root port, enables a slot, addresses the USB device, fetches its configuration
descriptors, and selects HID boot protocol. It maps the controller's DMA pages
before enabling PCI bus mastering, then leaves that bit on only while the live
IOMMU mappings are installed. Keyboard report polling is connected to the
monitor input path. Controller interrupts remain disabled.

To attach QEMU's boot-protocol HID keyboard behind the IOMMU:

```powershell
pwsh -File .\tools\phase0\windows\Start-ghOStQemu.ps1 `
    -EspDirectoryPath .\out\phase1\uefi-sign-of-life\debug\esp `
    -NoGraphic `
    -UsbXhci `
    -UsbKeyboard `
    -IntelIommu
```

The log reports `connected_ports=1`, `addressed=1`, and `keyboard_ready=1` when
QEMU's keyboard is enumerated and configured; `keyboard_ready=1` alone does not
prove keypresses are being delivered. Its controller DMA is restricted to the
explicitly mapped rings, contexts, and report buffer. The keyboard endpoint
context was corrected, and a real host-key `help` command was verified through
xHCI into the monitor. Focus the QEMU window and type `help`; the typed command
and response appear on the QEMU display and in the PowerShell serial mirror. To
use the COM1 path instead, type `help` directly in that PowerShell window.

For USB input diagnosis, pass `-QemuTracePath
.\out\phase1\uefi-sign-of-life\debug\usb-input.trace` to the launcher. The
trace records QEMU keyboard events and xHCI transfer outcomes; start typing only
after `monitor_ready` appears in the serial output.

### IOMMU DMA-remapping status (interrupt remapping deferred)

The kernel scans ACPI DMAR/IVRS metadata and attempts the selected DMA-remapping
backend only after PCI Bus Master Enable has been cleared and read back across
all MCFG buses. For QEMU VT-d, add `-IntelIommu` alongside `-UsbXhci`; the log
should include `iommu_dma_translation_ready backend=vtd` and
`iommu_dma_map_test_ok bme=off`. For AMD-Vi, use `-AmdIommu`; the local QEMU
setup discovers two IVHD units and should report
`iommu_dma_translation_ready backend=amdvi` and `iommu_dma_map_test_ok bme=off`.
Unsupported RMRR/IVHD forms fail closed. If a backend is unavailable, the kernel
reports its status and keeps PCI bus mastering off. Interrupt remapping is
deferred, and USB keyboard DMA remains unavailable until its device-specific
mappings are verified.

The smoke test verifies that a device without an active DMA mapping cannot
re-enable PCI Bus Master Enable. It maps one PMM page for xHCI, verifies the
translated context, unmaps and invalidates the page, then returns the page to
PMM. Later xHCI startup installs its ring/context/report mappings and enables
bus mastering only after the translation-ready gate passes.

### Preview without Visual Studio Code

The IDE is not required. Open an ordinary PowerShell terminal, change to the
repository folder, build, then launch QEMU with its display window:

```powershell
Set-Location C:\Projects\C\GhostOS
pwsh -File .\tools\phase1\windows\Build-ghOStUefiSignOfLife.ps1
pwsh -NoProfile -File .\tools\phase0\windows\Start-ghOStQemuPreview.ps1
```

QEMU opens with the framebuffer text monitor, and the new PowerShell window
mirrors its serial prompt and output. Type `help` in either window; USB keys in
the QEMU window and serial input in PowerShell both reach the monitor. This is
a kernel bring-up monitor, not yet a user-mode shell or desktop.

To run it on another Windows machine without the source tree, package a bootable
image on the development machine (packaging requires an elevated terminal),
then copy the image to the target:

```powershell
pwsh -File .\tools\phase1\windows\New-ghOStUefiImage.ps1 `
    -ImagePath .\out\phase1\uefi-sign-of-life\debug\ghost-uefi.img
```

Install QEMU and obtain OVMF firmware on the target. The launcher can boot the
copied image from PowerShell using that machine's manifest and firmware paths:

```powershell
pwsh -File .\tools\phase0\windows\Start-ghOStQemu.ps1 `
    -DiskImagePath D:\ghOSt\ghost-uefi.img `
    -ManifestPath D:\ghOSt\toolchain.manifest.json
```

The staged-ESP fast path also works outside the IDE, but requires copying the
complete `esp` directory. The `.img` is the simpler portable preview artifact.

### VMM smoke test

The normal boot smoke test checks that the kernel executes through its
higher-half alias and that a temporary 4 KiB mapping can be created, accessed
through both aliases, and removed. The kernel first uses identity mappings to
build its replacement tables, then rebases the PMM bitmap and GDT/TSS/IDT
pointers and switches to a root with no RAM identity mappings. Physical page
zero remains unmapped, RAM is available through the direct map, and framebuffer
MMIO remains explicitly mapped with cache-disable attributes.

### Exception-handler tests

Build a separate image that deliberately raises a breakpoint exception:

```powershell
pwsh -File .\tools\phase1\windows\Build-ghOStUefiSignOfLife.ps1 `
    -Configuration debug-exception-test `
    -TestExceptionHandlers
```

Boot the test ESP and check its debugcon or serial log for
`kernel_stage0 higher_half_ok`, then
`kernel_exception vector=3 name=breakpoint error=0x0` followed by
`kernel_exception halted`:

```powershell
pwsh -File .\tools\phase0\windows\Start-ghOStQemu.ps1 `
    -EspDirectoryPath .\out\phase1\uefi-sign-of-life\debug-exception-test\esp `
    -DebugConPath .\out\phase1\uefi-sign-of-life\debug-exception-test\exception.log `
    -SerialLogPath .\out\phase1\uefi-sign-of-life\debug-exception-test\serial.log `
    -NoGraphic `
    -ResetFirmwareState
```

For the CPU-error-code path, build with `-TestGeneralProtectionHandler` and
use a different `-Configuration`:

```powershell
pwsh -File .\tools\phase1\windows\Build-ghOStUefiSignOfLife.ps1 `
    -Configuration debug-gp-test `
    -TestGeneralProtectionHandler
```

Boot `out\phase1\uefi-sign-of-life\debug-gp-test\esp` with the same QEMU
launcher. This raises a non-canonical-address general-protection fault and
should report vector 13.

Build and boot the null-page test to exercise the page-fault error-code path:

```powershell
pwsh -File .\tools\phase1\windows\Build-ghOStUefiSignOfLife.ps1 `
    -Configuration debug-vmm-pf `
    -TestPageFaultHandler

pwsh -File .\tools\phase0\windows\Start-ghOStQemu.ps1 `
    -EspDirectoryPath .\out\phase1\uefi-sign-of-life\debug-vmm-pf\esp `
    -NoGraphic `
    -ResetFirmwareState
```

Expected output includes `kernel_exception vector=14 name=page_fault cr2=0x0`.

### Exercise W^X protections

The kernel text alias is read-only/executable; its direct-map alias is
read-only/non-executable. Data, BSS, stacks, and ordinary RAM are writable and
non-executable. Build a fault-injection image to verify writes to kernel text
fault with a present/write error code:

```powershell
pwsh -File .\tools\phase1\windows\Build-ghOStUefiSignOfLife.ps1 `
    -Configuration debug-wx-write `
    -TestWriteProtectHandler
```

Build another image to attempt execution through the non-executable direct-map
alias:

```powershell
pwsh -File .\tools\phase1\windows\Build-ghOStUefiSignOfLife.ps1 `
    -Configuration debug-wx-execute `
    -TestExecuteProtectHandler
```

Boot the first test image with QEMU:

```powershell
pwsh -File .\tools\phase0\windows\Start-ghOStQemu.ps1 `
    -EspDirectoryPath .\out\phase1\uefi-sign-of-life\debug-wx-write\esp `
    -NoGraphic `
    -ResetFirmwareState
```

Repeat with `debug-wx-execute\esp` to run the NX-alias test. The expected
page-fault error codes are `0x3` for a write to read-only text and `0x11` for
instruction fetch through an NX mapping. The build refuses to produce a test
image when NX is unsupported at runtime; the production kernel stops with an
explicit VMM unsupported-feature diagnostic on CPUs without NX.

If the log file exists but is empty, OVMF did not reach `efi_main`. Check:

- The ESP directory has `EFI\BOOT\BOOTX64.EFI`.
- The OVMF vars file at `%LOCALAPPDATA%\ghOSt\qemu\OVMF_VARS_ghOSt.fd` is
  not corrupted. Delete it to have the launcher recreate it from the template.
- QEMU output on the serial console for prior boot-manager errors.

---

## File map

```
boot/
  kernel/
    arch/
      x86_64/
        kernel_console.c       COM1/debugcon output, UART detection, and line input
        kernel_interrupts.c    GDT, TSS, IDT, and fatal exception reporting
        kernel_interrupts.asm  GDT reload and exception entry stubs
        kernel_vmm.c           4-level page-table operations and map/unmap APIs
        kernel_vmm_bootstrap.c UEFI memory map, direct map, high alias, and W^X
        kernel_vmm.asm         CR3/NX switch to the higher-half entry point
        kernel_acpi.c          ACPI checksum validation and MADT discovery
        kernel_apic.c          BSP LAPIC/x2APIC and timer calibration
        kernel_apic_io.c       IOAPIC masking and MADT-based COM1 IRQ routing
        kernel_apic_io.c       IOAPIC masking and MADT-based COM1 IRQ routing
    include/
      ghost_kernel_console.h   Early kernel console interface
      ghost_kernel_interrupts.h Exception frame and initialization interface
      ghost_kernel_vmm.h      VMM context, address layout, and mapping APIs
      ghost_kernel_vmm_internal.h Internal page-table helpers
      ghost_kernel_acpi.h     Parsed ACPI MADT information
      ghost_kernel_apic.h     APIC initialization and timer interface
      ghost_kernel_apic_internal.h APIC/MMIO helper interfaces
      ghost_kernel_apic_internal.h APIC/MMIO helper interfaces
    mm/
      ghost_pmm.c             Early physical memory manager (bitmap allocator)
    stage0/
      kernel_stage0.asm       Assembly entry shim plus ghOSt kernel image header
      kernel_stage0.c         Freestanding C early kernel initialization stub
      kernel_stage0.ld        Linker script for early ghOSt kernel image layout
  uefi/
    include/
      ghost_boot_info.h       ghOSt-owned firmware-to-kernel handoff structs
      ghost_kernel_image.h    ghOSt kernel image header and entry ABI constants
      ghost_log.h             Shared debugcon, console, and formatting helpers
      ghost_pmm.h             Early PMM interface (init, alloc, free, stats)
      ghost_loader.h          Loader entry shared by the tiny UEFI application
      ghost_uefi.h            Minimal UEFI type and protocol definitions
    src/
      ghost_log.c             Shared debugcon, console, and formatting helpers
      ghost_loader.c          Payload, GOP, memory-map, boot-info, and kernel jump
      sign_of_life.c          Tiny UEFI entry point that calls the loader

tools/
  phase0/
    windows/
      toolchain.manifest.json Explicit tool paths
      Test-Phase0Toolchain.ps1
      Start-ghOStQemu.ps1     QEMU launcher (disk image or ESP directory)
      New-ghOStScratchImageAndBoot.ps1
  phase1/
    windows/
      Build-ghOStUefiSignOfLife.ps1  Compile, assemble, link, and stage BOOTX64.EFI plus kernel payload
      New-ghOStUefiImage.ps1         Package staged ESP into a real .img
      Start-ghOStGdb.ps1             Attach LLDB to the QEMU GDB stub

out/                          (git-ignored)
  phase1/
    uefi-sign-of-life/
      debug/
        bin/
          ghost-sign-of-life.efi     Compiled UEFI application
          ghost-sign-of-life.pdb     Symbol/debug info
          kernel.bin                 Assembled early ghOSt kernel image
        esp/
          ghOSt/
            kernel.bin               Staged kernel payload
        obj/
          sign_of_life.obj           Intermediate object
        esp/
          EFI/BOOT/BOOTX64.EFI      Fallback boot path copy
        ghost-uefi.img              Real packaged disk image (after New-ghOStUefiImage.ps1)
        qemu-debug.log              Debugcon output from last QEMU run
```

---

## Next milestones

The sign-of-life proof now includes the first real post-`ExitBootServices()`
kernel transfer, a freestanding C early kernel initialization stub, the first
ghOSt-owned kernel image header, an explicit ownership-aware firmware-to-
kernel handoff contract, page-backed payload/map/stack placement, and fresh raw
packaged-image validation under QEMU/OVMF.
The sign-of-life proof now also includes an early physical memory manager that
consumes the final UEFI memory map, classifies reclaimable regions
(EfiConventionalMemory, EfiBootServicesCode, EfiBootServicesData), builds a
bitmap allocator over the physical address space of the RAM regions seen in the
map, and exposes `ghost_pmm_alloc_page()` / `ghost_pmm_free_page()` to the
early kernel. On a 512 MiB QEMU machine the PMM reports approximately
`pages_total=131072`, `pages_usable≈129000`, `pages_free≈129000` (minus the few
pages consumed by the bitmap and the reserved null page) via the
`kernel_stage0 pmm_ok` log line.

The kernel now replaces the firmware GDT, loads a kernel TSS, installs fatal
handlers for CPU exception vectors 0–31, and routes exception diagnostics and
ordinary boot logs to COM1 as well as debugcon. Vector 8 uses a dedicated IST
stack. The first VMM installs 4-level page tables, maps RAM with 2 MiB pages
where aligned and 4 KiB pages at edges, installs a 4 KiB higher-half kernel
alias, switches to that alias on a guarded stack mapping, rebases PMM and
descriptor-table pointers, removes RAM identity mappings, and explicitly maps
framebuffer MMIO. It verifies a live 4 KiB map/unmap operation and post-switch
exception reporting. NX is required; kernel text is RX, rodata is R/NX, and
data/BSS/direct RAM are RW/NX. The UEFI loader passes ACPI RSDP in BootInfo
revision 2; the kernel validates MADT and enables a calibrated 100 Hz
LAPIC/x2APIC timer plus COM1 IRQ4. The 8259 PIC and all other IOAPIC device
inputs remain masked.

The runtime kernel stack now has a tested guard page; the existing VMM maps
kernel text RX, rodata R/NX, and mutable sections RW/NX. Remaining hardening
includes stack canaries, user-copy validation, and SMEP/SMAP/UMIP where
supported. The next implementation milestone is external interrupt routing:

1. **External interrupt routing** — add keyboard/storage/device routes,
   implement remaining IRQ handlers and IPIs, and keep legacy PIC inputs masked.
2. **User-mode foundation** — define the process/thread, syscall, and IPC
   contracts needed to move the rescue shell out of the kernel monitor.
3. **Rescue storage and shell** — add GPT/FAT access, a minimal user runtime,
   command execution, and filesystem navigation.

See `docs/DEVELOPMENT_BIBLE.md` Section 17.3 for the full Phase 2 task table.
