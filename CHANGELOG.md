# ghOSt Changelog

All notable changes to the ghOSt project are documented in this file.

ghOSt uses **OS-style versioning** (`MAJOR.MINOR.PATCH`), not semantic versioning.
The kernel/OS and the GUI/UX shell are versioned on **separate tracks** — the kernel is the
core and gets built first. The UX comes later, much later. We build the highways first
before the traffic comes.
See the [Development Bible](docs/DEVELOPMENT_BIBLE.md) Section 16 for the full versioning architecture.

> **Pre-release note:** ghOSt is in early development. All `0.x.y` versions are pre-release.
> Version `1.0.0` will mark the first stable public release.

---

## Kernel / OS Changelog

### [Unreleased] — Kernel

#### Added

- Single source-of-truth kernel version header added at `/boot/kernel/include/ghost_version.h` with compile-time constants and `GHOST_VERSION_STRING`.
- Kernel-owned x86-64 GDT/TSS and IDT exception stubs, including a dedicated double-fault IST stack and fatal exception diagnostics.
- Early COM1 output mirrored to QEMU debugcon, plus build-time breakpoint and general-protection fault injection for exception-handler smoke tests.
- UEFI loader now grows its page-backed kernel allocation to cover the validated in-memory image size, including larger BSS regions.
- Physical memory initialization now reserves page zero and places the PMM bitmap at a non-null physical address.
- Initial 4-level x86-64 paging now builds a RAM direct map and higher-half kernel alias, rebases PMM and descriptor-table pointers, removes RAM identity mappings, and exercises 4 KiB map/unmap operations.
- Page-aligned linker sections enforce NX/W^X with CR0.WP: kernel text is RX, rodata is R/NX, and data/BSS/direct RAM are RW/NX; unsupported NX CPUs fail closed.
- Exception smoke-test builds exercise breakpoint, general-protection, null-page, text-write, and NX-alias execution faults after identity-map removal; page-fault logs include CR2.
- A COM1 diagnostic monitor accepts bounded command lines for `help`, `version`, `meminfo`, `vmm`, `ticks`, and `halt`, using APIC-routed IRQ4 when available and polling otherwise.
- UEFI hands off the ACPI RSDP; the kernel validates MADT, initializes the BSP LAPIC/x2APIC, masks the PIC and unrelated IOAPIC pins, routes COM1 IRQ4, and enables a PIT-calibrated 100 Hz LAPIC timer.
- PMM now allocates aligned contiguous page runs, and a lazy buddy heap grows in 1 MiB arenas (64 MiB maximum), reclaims empty extra arenas, and exposes stats through the monitor `heap` command.
- ACPI MCFG parsing and root-bus PCIe ECAM scanning now locate and reset an xHCI controller; QEMU can optionally attach its xHCI model for the smoke test.
- ACPI DMAR/IVRS discovery parsers now validate IOMMU unit metadata and DMAR device scopes; PCI bus mastering is cleared before backend initialization.
- PCIe MCFG enumeration now clears and readback-verifies Bus Master Enable across all advertised buses before device initialization.
- Intel VT-d and AMD-Vi now enable strict per-device translation and pass one-page map/unmap QEMU smoke tests; PCI bus mastering requires a live mapping, and interrupt remapping remains disabled.
- AMD-Vi coalesces QEMU's compatible IVHD type 0x10/0x11 descriptors; unsupported entry forms fail closed.
- xHCI now maps rings, contexts, and the keyboard report buffer through the IOMMU, resets a connected root port, enables/address a slot, and configures HID boot protocol. Fixed an off-by-one Input Context endpoint index that left the keyboard ring unconfigured; QEMU now completes HID report transfers into the serial monitor.
- The kernel clears stale UEFI pixels and draws an interactive framebuffer text monitor, mirroring the serial prompt and command output in QEMU.
- The runtime kernel stack now uses a dedicated high-half mapping with an unmapped lower guard page; a QEMU fault test verifies the guard traps.

#### Changed

- Stage0 boot banner now prints the kernel version directly from the version header (`ghOSt kernel v0.1.0`), and the Phase 1 build script now enforces/version-wires that header into stage0 compilation.
- Phase 1 builds now use position-independent kernel code and stop immediately when a native compiler, assembler, or linker command fails.

### [0.1.0] — Kernel — 2026-04-06

#### Added

- Project foundation: repository initialized with core documentation.
- **Development Bible** (`/docs/DEVELOPMENT_BIBLE.md`) — canonical design reference covering architecture, philosophy, and roadmap.
- **LICENSE** (`/LICENSE`) — project licensed under GPL-3.0-or-later.
- **ADR-0001** (`/docs/decisions/ADR-0001-license-selection.md`) — license decision and rationale.
- **ADR-0002** (`/docs/decisions/ADR-0002-kernel-architecture-microkernel.md`) — kernel architecture decision and rationale.
- **ADR-0003** (`/docs/decisions/ADR-0003-toolchain-selection.md`) — toolchain selection and rationale.
- **ADR-0004** (`/docs/decisions/ADR-0004-uefi-boot-approach.md`) — early UEFI boot approach decision and rationale.
- **Phase 0 Windows Setup** (`/docs/PHASE0_WINDOWS_SETUP.md`) — low-risk Windows bootstrap guidance for Clang/LLD, NASM, QEMU, and OVMF.
- **Phase 0 Windows Scripts** (`/tools/phase0/windows/`) — PowerShell helpers and a manifest for explicit-path toolchain validation and QEMU/OVMF launch.
- **Scratch Image Boot Helper** (`/tools/phase0/windows/New-ghOStScratchImageAndBoot.ps1`) — one-command raw image creation plus safe QEMU/OVMF launch for early boot testing.
- **Minimal UEFI Sign-of-Life Source** (`/boot/uefi/`) — first repo-local x86-64 UEFI application and minimal internal header layer for early bring-up.
- **Phase 1 UEFI Build Script** (`/tools/phase1/windows/Build-ghOStUefiSignOfLife.ps1`) — emits a PE/COFF `.efi` artifact with Clang + `lld-link` and stages `EFI/BOOT/BOOTX64.EFI`.
- **UEFI Image Packager** (`/tools/phase1/windows/New-ghOStUefiImage.ps1`) — creates a real GPT/FAT32 bootable `.img` from the staged ESP directory using `diskpart` and `qemu-img`.
- **LLDB Debug Launcher** (`/tools/phase1/windows/Start-ghOStGdb.ps1`) — attaches LLDB to the QEMU GDB stub with the `.efi` symbol file pre-loaded.
- **Phase 1 Bring-up Guide** (`/docs/PHASE1_BRINGUP.md`) — exact build, boot, debug, and image-packaging workflow for Phase 1.
- **LLM Instructions** (`/LLM-instructions.md`) — project guidance for AI coding assistants.
- **README** (`/README.md`) — project landing page with mission, technology summary, and documentation links.
- `.gitignore` configured for build artifacts, IDE files, and local-only documents.
- Dual deployment profile architecture defined: **Minimal Rescue** (floppy/USB CLI) and **Full Install** (desktop/server GUI).
- x86-64 native architecture with planned 32-bit compatibility subsystem (Full Install only).
- UEFI boot requirement established; Secure Boot and TPM optional by design.
- Language boundaries formalized: Assembly + C (kernel), C++ / HTML / CSS / JS / TS (UX), JSON (config).
- Memory discipline rules codified for C and Assembly kernel code.
- Privacy and anti-censorship principles established: no telemetry, no mandatory accounts, local-first, local AI only by default.
- COM (Component Object Model) support planned as long-term Full Install milestone.
- 13-phase development roadmap (Phase 0–12) with dependency graph.
- Versioning architecture defined: OS-style `MAJOR.MINOR.PATCH` with separate kernel and UX tracks.
- Changelog (`/CHANGELOG.md`) and issue tracking (`/docs/ISSUES.md`) introduced.

#### Changed

- License selected: **GPL-3.0-or-later**. The project now uses strong copyleft to protect user sovereignty, privacy, and anti-censorship goals.
- System servicing design expanded with manifest requirements, slot health-state rules, phased implementation milestones, and concrete desktop/server/recovery update UX flows.
- Kernel architecture decision made: ghOSt now explicitly targets a microkernel, with drivers and filesystem logic expected to live in user-space servers by default.
- Phase 0 QEMU launcher now matches the documented Phase 1 workflow: it can boot either a raw disk image or a staged ESP directory, capture debugcon output, and expose the QEMU GDB stub.
- Phase 1 staged-ESP boot flow now emits `startup.nsh` so the ghOSt sign-of-life app still launches when OVMF drops to the internal shell before selecting the fallback boot path.
- Phase 1 UEFI sign-of-life loader now acquires the UEFI memory map and logs usable RAM regions plus a usable-after-exit summary during QEMU/OVMF bring-up.
- Phase 1 UEFI sign-of-life loader now locates GOP, logs framebuffer resolution and base/size, and writes a small framebuffer test pattern when the pixel layout is directly usable.
- Phase 1 UEFI bring-up now includes an early physical memory manager: `ghost_pmm_init()` walks the final UEFI memory map, classifies reclaimable regions (EfiConventionalMemory, EfiBootServicesCode, EfiBootServicesData), builds a 4 KiB-granular bitmap covering the physical RAM address space, and marks the bitmap's own pages as used. `ghost_pmm_alloc_page()` and `ghost_pmm_free_page()` are fully functional; stage0 calls PMM init and emits `kernel_stage0 pmm_ok` with page statistics before halting.
- The loader now zero-fills the kernel payload BSS region (the gap between file size and image_size in the header) and validates against the allocated page-aligned size rather than the raw file size, correctly handling flat-binary payloads that carry a `.bss` section.
- Phase 1 UEFI sign-of-life loader now opens a staged ESP payload, reads `ghOSt\kernel-stage0.bin` into loader-owned memory, and validates its `GHOSTKRN-STAGE0` marker under QEMU/OVMF.
- Phase 1 UEFI bring-up now uses a split loader layout with a small `efi_main` entry file plus a dedicated loader module that prepares a ghOSt-owned boot-info handoff struct from the loaded payload, GOP state, and latest UEFI memory map.
- Phase 1 UEFI bring-up now assembles a repo-owned raw `kernel-stage0.bin` payload with NASM, resolves its entry address from a tiny stage-0 header, exits boot services cleanly, and jumps into the payload under QEMU/OVMF.
- Phase 1 UEFI bring-up now builds `kernel-stage0.bin` through an ELF-linked stage-0 pipeline with an assembly entry shim plus a freestanding C initialization stub, keeping the raw payload contract while making early kernel entry headless-safe.
- Phase 1 UEFI image packaging on Windows now stages the ESP through a fixed temporary VHD created by `diskpart` and converts that VHD into the final raw `.img`, fixing both the broken raw-image attach path and the sparse-VHD attachment limitation.
- Phase 1 packaged-image validation can now pass a `DebugConPath` directly through `New-ghOStUefiImage.ps1 -Boot`, making post-`ExitBootServices()` verification available without a separate manual QEMU launch.
- Phase 1 UEFI bring-up now replaces the temporary `GHOSTKRN-STAGE0` header with the first ghOSt kernel image header, stages the payload as `ghOSt\kernel.bin`, and validates an explicit x86-64 boot-info entry ABI before jumping into the kernel image.
- Phase 1 UEFI bring-up now makes loader-to-kernel ownership explicit in `GhostBootInfo_t`: the kernel takes ownership of the payload buffer, final memory-map snapshot, and early stack after the jump, while framebuffer metadata is marked as borrowed MMIO and the final exit-ready map state is logged before `ExitBootServices()`.
- Phase 1 packaged-image validation is now deterministic in headless QEMU runs: the launcher can reset OVMF vars from template, redirect serial output to a file, and boot the freshly generated raw disk image without depending on interactive shell behavior.
- Toolchain direction decided: ghOSt will standardize on Clang + LLD + NASM (Intel syntax) as the primary Phase 0 development stack.
- UEFI approach decided: ghOSt will use a minimal from-scratch UEFI application and loader path for early bring-up, keeping EDK2 as an optional later reference rather than the default boot framework.
- QEMU/OVMF bring-up now reaches the first ghOSt UEFI sign-of-life application through a repo-local staged ESP path, with debug output captured via QEMU debugcon.

---

## GUI / UX Shell Changelog

### [Unreleased] — UX Shell

#### Added

- Start new UX changelog entries here for the next UX version increment.

### [0.1.0] — UX Shell — 2026-04-06

#### Added

- Dark mode established as default theme; theme architecture defined (JSON + CSS tokens, hot-swap, schema versioning).
- GPU-accelerated UX rendering architecture defined with mandatory software fallback.
- UX version display planned for **System → Help → About** dialog (shows both kernel and UX versions).

---

## Release History

- **Kernel/OS v0.1.0** (2026-04-06): First tracked release cut from the initial bring-up stream.
- **UX Shell v0.1.0** (2026-04-06): Initial UX-track release marker established (planning-only track so far).

---

## Legend

| Tag            | Meaning                                          |
| -------------- | ------------------------------------------------ |
| **Added**      | New features or capabilities.                    |
| **Changed**    | Modifications to existing functionality.         |
| **Deprecated** | Features marked for future removal.              |
| **Removed**    | Features removed in this version.                |
| **Fixed**      | Bug fixes.                                       |
| **Security**   | Changes addressing vulnerabilities or hardening. |
