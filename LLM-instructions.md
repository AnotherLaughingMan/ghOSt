# ghOSt LLM Instructions

## 1) Project Mission

ghOSt is a custom open-source operating system project with two target profiles:

- Name usage: write the project name as **ghOSt**.
- Pronunciation: say it as **"Ghost OS"**.

- **Minimal Rescue Profile** (floppy/USB): tiny bootable environment for quick CLI operations.
- **Full Install Profile** (full PC): complete OS experience for normal desktop/server usage.

Initial focus:

- Build a reliable, modular kernel core that supports both profiles.
- Prioritize bootability and size constraints for the Minimal Rescue Profile (floppy-capable image where feasible, and USB thumb drive boot support).
- For the Minimal Rescue Profile, load only a minimal bootable environment with a CLI-like command interface for quick operations.
- Keep architecture modular so advanced features can be added later without rewriting core systems.

Long-term direction:

- Add a fully customizable graphical UX (browser-like shell experience).
- Avoid hardcoded UX decisions unless absolutely necessary.
- Deliver a Full Install Profile capable of broad application compatibility, including full COM support as a long-term target.
- Prioritize user autonomy, censorship resistance, and privacy-preserving access patterns.

---

## 2) Language & Component Boundaries

Use the following language boundaries unless explicitly changed in project decisions.

### Kernel / Low-level boot-critical code

- Primary languages: **Assembly** and **C**.
- ghOSt uses a **microkernel**. Keep the privileged kernel minimal; drivers, filesystems, and higher-level services belong in user-space servers unless a documented exception is required.
- Primary toolchain direction: **Clang + LLD + NASM (Intel syntax)** unless a later ADR supersedes it.
- Keep low-level routines minimal, explicit, and performance-aware.
- Prefer static allocation patterns in early boot and kernel-critical paths.
- Treat memory management as a first-class concern in all C/Assembly code.

### UX / Higher-level shell (future)

- Supported technologies: **C++**, **TypeScript**, **JavaScript**, **HTML**, and **CSS** (depending on selected runtime/tooling path).
- UX must be customizable and driven by configuration.

### Configuration

- Configuration format: **JSON**.
- Store system, boot, and UX behavior in JSON where practical.
- Define schemas/validation as soon as config surface expands.

---

## 3) Platform & Boot Requirements

Current targets:

- **Native architecture: 64-bit (x86-64).**
- **Built-in 32-bit compatibility subsystem** for running 32-bit applications on the 64-bit kernel (Full Install only). Name TBD — not "WoW" or any Windows branding.
- **UEFI support is required**.
- **Secure Boot is optional** (design should not block future support).
- **TPM integration is optional** (design should not block future support).

Storage/boot media goals:

- Support boot from small media profiles:
  - Floppy-sized image target (where practical for minimal build artifacts).
  - USB thumb drive boot support (important).
  - Minimal runtime target: command-line UX only (no graphical stack on minimal media profiles).

Deployment profile intent:

- **Minimal Rescue Profile**
  - Purpose: quick operations (for example, formatting drives, diagnostics, recovery tasks).
  - UX scope: CLI-like command environment only.
  - Feature scope: essential services only; avoid heavy subsystems.

- **Full Install Profile**
  - Purpose: daily-use operating system on full PC hardware — desktop and server.
  - UX scope: full graphical UX and richer runtime capabilities (desktop); serial-console headless operation (server).
  - Compatibility scope: target broad app support, including COM support as a planned major milestone.
  - Server-class features: IOMMU (DMA isolation), NUMA-aware allocation, x2APIC, ECC monitoring, hardware watchdog, multi-queue NICs, network boot (PXE/HTTP Boot). See Bible Section 5.4.

Implementation guidance:

- Keep boot path deterministic and debuggable.
- Separate bootloader concerns from kernel initialization concerns.
- Keep early hardware assumptions explicit and documented.
- Keep minimal-media boot payload focused on shell/command execution and essential system services only.
- Keep profile-specific feature gates explicit so Minimal Rescue remains lean while Full Install can expand.
- The kernel must boot to a working shell with no GPU present (headless/server mode). No code path may panic on missing framebuffer.

---

## 4) Kernel Engineering Principles

1. **Small first, then scale**
   - Favor tiny, testable subsystems.
   - Do not introduce heavy abstractions early.

2. **Performance and size awareness**
   - Measure binary size impact for kernel/boot changes.
   - Keep hot paths simple and predictable.

3. **Deterministic behavior**
   - Prefer explicit initialization over implicit defaults.
   - Fail fast with clear diagnostics in debug builds.

4. **Modularity for future growth**
   - Keep interfaces narrow and clean.
   - Avoid coupling kernel internals to UX implementation details.

5. **No unnecessary hardcoding**
   - Especially for UX and user-facing behavior.
   - Use JSON-driven configuration whenever practical.

6. **Memory discipline by default**
   - Avoid unbounded stack usage; keep stack frames small and predictable.
   - Use fixed-size buffers only with explicit bounds checks.
   - Validate pointer assumptions before dereference in C paths.
   - Keep ownership/lifetime rules simple and documented for each subsystem.
   - Zero or sanitize sensitive memory when no longer needed.

7. **No scaffolding in kernel space**
   - Every kernel function committed must be **fully implemented** — not stubbed, not scaffolded, not "to be completed later."
   - No TODO stubs, no empty function bodies, no partial implementations in kernel code.
   - If a capability doesn't exist yet, the code for it should not exist yet. Remove it rather than committing a placeholder.
   - Stubs in userland are acceptable when clearly marked and feature-gated. The kernel gets no such leniency.
   - See Development Bible Section 4.8 for the full rationale.

### Memory Rules for C and Assembly (Required)

- No dynamic allocation in early boot unless explicitly justified and reviewed.
- Prefer static or region/arena-based allocation for deterministic behavior.
- Every copy/move operation must be length-aware and bounds-checked.
- Avoid implicit integer narrowing in size/offset calculations.
- Treat all external input (firmware tables, disk structures, device data) as untrusted.
- Add lightweight debug checks for overflows/underflows in debug builds where feasible.
- Document memory layout assumptions (alignment, packing, page boundaries) near the code.

### C Coding Style (Required)

- 4 spaces, no tabs. 100-column soft limit, 120 hard limit.
- `snake_case` for functions, `PascalCase_t` for types, `UPPER_SNAKE_CASE` for macros/constants.
- `g_` prefix for globals, `s_` prefix for statics.
- `#pragma once` for header guards.
- Include order: project headers → freestanding libc → third-party. Alphabetized.
- Allman braces for functions, K&R for control flow.
- Avoid god functions. Split large routines into small, named helpers with one clear responsibility each.
- Keep control flow readable. If a function is becoming hard to scan or reason about, break it apart before adding more branches.
- Keep source files to a reasonable size. Target **600 lines or less per code file** unless there is a clearly documented reason to exceed it.
- If a file starts approaching that limit, split it by responsibility rather than continuing to append unrelated logic.
- See Development Bible Section 7.4 for the full table.

### Error Handling (Required)

- Functions that can fail return a typed error enum (`ghost_status_t`), never bare `int`.
- Callers must check return values. Unchecked returns are defects.
- Use `GHOST_ASSERT()` for invariants in debug builds.
- Kernel panic is reserved for truly unrecoverable states.
- Errors crossing subsystem boundaries must be translated to the receiving subsystem's error vocabulary.

### Logging

- All kernel/driver code must use structured logging with subsystem tags (e.g., `[MM]`, `[USB]`).
- Log levels: `PANIC`, `ERROR`, `WARN`, `INFO`, `DEBUG`, `TRACE`.
- Serial output is the primary debug channel from first instruction to framebuffer up.
- Release builds: `INFO` and above only.

### Text Encoding

- **UTF-8 everywhere.** All strings, filenames, config values, log output, and APIs use UTF-8.
- No UCS-2 or UTF-16 internally. No BOM required or emitted.

### Driver Code Rules (Required)

- **Read Bible Section 5.3 before writing or reviewing any AHCI code.** The pitfall catalog exists to prevent repeat bugs.
- All drivers follow the **register-probe-attach** model (Bible Section 5.1). No driver may touch hardware before probe.
- PCI enumeration must be correct and complete before any PCI-based driver is attempted (Bible Section 5.2).
- **PCIe is the native bus.** Use ECAM (via MCFG ACPI table) for config space access. Legacy CF8h/CFCh is a fallback only. Parse capability linked lists; never hard-code capability offsets.
- All DMA buffers must be allocated through the kernel's aligned DMA allocator — never via stack or general-purpose `malloc`.
- DMA structures must be pinned (non-swappable) for the lifetime of the operation.
- Every issued hardware command must have a **watchdog timeout**. Never block indefinitely on device completion.
- Error recovery must include full port/device reset. Partial recovery is a bug waiting to happen.
- Prefer **MSI/MSI-X** interrupts over legacy INTx for all PCI devices.
- AHCI-specific: always use **PI register** (not CAP.NP) for port enumeration. Check for IDE mode. Verify 64-bit DMA. See Bible Section 5.3.2 for the full pitfall table.

---

## 5) Repository Organization (Planned)

As the repo grows, prefer this high-level layout:

- `/boot/` - bootloader, startup assembly, UEFI entry
- `/kernel/` - kernel core in C/Assembly
- `/hal/` - hardware abstraction layer (if/when introduced)
- `/drivers/` - early and optional hardware drivers
- `/config/` - JSON configs and schemas
- `/tools/` - build tooling, image scripts, utility scripts
- `/docs/` - architecture notes, Development Bible, decisions, specs
- `/docs/decisions/` - Architecture Decision Records (ADRs)
- `/ux/` - future customizable UX shell (C++ and/or web stack path: HTML/CSS/JS/TS)

Keep names short, explicit, and stable to reduce churn.

---

## 6) Build & Compatibility Guidance

- Keep the default build path simple and reproducible.
- Support incremental builds where possible.
- Treat warnings as issues in core/boot paths when feasible.
- Preserve compatibility goals for tiny image profiles when adding features.
- When adding dependencies, justify impact on size, complexity, and portability.
- Maintain separate build targets/artifacts for Minimal Rescue and Full Install profiles.
- Do not require Full Install compatibility layers (including COM-related subsystems and the 32-bit compatibility subsystem) in Minimal Rescue builds.
- **Every kernel build must carry a version number.** Unversioned builds are not permitted.
- Version is injected by the build system at compile time — never manually edited in source.
- Update `CHANGELOG.md` with every version bump. No silent increments.
- Tag every release in git (`v{X.Y.Z}` for kernel, `vUX-{X.Y.Z}` for UX shell).
- All CI stages must pass before merging to `main`. Broken main is not acceptable.
- Every bug fix must include a regression test.

### Versioning Rules

- ghOSt uses **OS-style versioning** (`MAJOR.MINOR.PATCH`), not semver.
- Kernel/OS and GUI/UX shell are versioned on **separate tracks**.
- `0.x.y` = pre-release. `1.0.0` = first stable release.
- Kernel version is printed on boot (serial + console) and queryable via syscall.
- UX shell version is displayed in the **System → Help → About** dialog alongside the kernel version.
- See Development Bible Section 16 for the full versioning architecture.

---

## 7) Configuration Rules (JSON)

When introducing JSON configs:

- Define clear ownership for each config file.
- Document defaults and required keys.
- Add versioning strategy for config evolution (e.g., `schemaVersion`).
- Validate configs early during load/boot where applicable.
- Keep config human-readable and minimally verbose.

Do not bury critical behavior in undocumented magic values.

---

## 8) Security Posture (Current + Future)

Current:

- UEFI baseline support.

Future-ready (optional now):

- Secure Boot compatibility path.
- TPM-aware capabilities.

Guidance:

- Keep security-sensitive boundaries explicit.
- Avoid introducing patterns that would block signing, trust chains, or measured boot in later phases.
- Kernel/security work should default to a hardening mindset: NX/W^X, validated user-copy boundaries, stack protection, guard pages, and least-privilege by default.

### Privacy, Censorship Resistance, and Identity Principles

- Design for user control and freedom of expression by minimizing centralized control points.
- Prefer privacy-preserving defaults and local-first operation where practical.
- Minimize mandatory identity collection and avoid unnecessary age/identity verification dependencies in core OS design.
- **Local accounts only.** No cloud accounts are required for any OS functionality. Cloud services are never preconfigured or assumed.
- **Local AI only by default.** Any future AI features must run on-device. Cloud AI is disabled by default and requires explicit user configuration.
- **Parental controls may exist only as local, opt-in, owner-controlled policy.** No remote blacklists, mandatory age verification, or vendor-enforced content restrictions.
- Keep compliance-sensitive controls modular and policy-driven so deployments can adapt to jurisdictional requirements without hardcoding intrusive behavior into the kernel.
- Treat user data protection as a core objective: secure storage, clear key ownership boundaries, and least-privilege access patterns.
- Built-in security features must be honest about their scope: open feeds and signatures help with known threats; true 0-days require hardening, sandboxing, heuristics, and fast patching rather than magical databases.
- System updates must be signed, recoverable, and user-controlled. Prefer staged/atomic install with rollback over in-place mutation for kernel and boot-critical changes.

---

## 9) UX Vision (Future)

Target UX direction:

- Browser-like graphical environment.
- Highly customizable behavior and appearance.
- Support web-style UI technologies (HTML/CSS/JS/TS) where practical.
- Configuration-first design (JSON), minimal hardcoded UX logic.
- **Dark mode is the default theme.** Light mode is supported but not the default.
- Theme system must be fully configuration-driven (JSON + CSS). No hardcoded themes.
- **GPU-accelerated rendering** where available — compositing, 2D effects, animated backgrounds, transitions.
- Software rendering is the mandatory fallback. Core UX must never require GPU acceleration to function.

When implementing UX later:

- Separate rendering/input/runtime from policy/config.
- Keep extension/customization surfaces intentional and documented.
- All visual styling (colors, fonts, spacing, icons) must come from the active theme, never from compiled defaults.
- Design the compositor and rendering pipeline with GPU acceleration as a first-class path.
- Every GPU-accelerated effect must have a software-rendered fallback.
- Target 60 fps for composited desktop; progressively drop effects to maintain frame budget.
- Any future family-safety / parental-control UX must be transparent, local-only, and subordinate to the device owner's policy rather than any third-party censorship regime.
- Any built-in security UX must minimize warning fatigue, explain risk in plain language, and give users actionable remediation rather than opaque alerts.
- Any future update UX must clearly separate security patches, kernel updates, and feature updates, and must never hide reboot requirements or force third-party-controlled policy.

---

## 10) AI Assistant Working Rules for This Repo

When generating or editing code:

- Use the canonical project stylization **ghOSt** in docs and user-facing text.
- Treat the spoken/read-aloud name as **"Ghost OS"**.
- Respect language boundaries (Assembly/C for core, C++/TS for UX).
- For UX, allow C++, TypeScript, JavaScript, HTML, and CSS based on architecture decisions.
- Prefer minimal, focused changes over broad refactors.
- Do not add unnecessary dependencies.
- Do not hardcode user-facing UX behavior unless required.
- For C/Assembly changes, call out memory impact (stack, heap/arena, and buffer boundaries).
- Include/update documentation for architecture-impacting changes.
- Keep comments technical and concise; avoid noise.
- For risky changes, propose a small phased path first.

When requirements are ambiguous:

- Choose the simplest design that preserves future extensibility.
- Document assumptions in `/docs/`.
- Consult the Development Bible (`/docs/DEVELOPMENT_BIBLE.md`) for authoritative design guidance. The Bible takes precedence over ad-hoc decisions.

---

## 11) Architecture Decision Tracking

As ghOSt grows, capture major decisions in lightweight ADR-style notes under `/docs/decisions/`.

Each decision should include:

- Context
- Decision
- Alternatives considered
- Consequences
- Status (proposed/accepted/superseded)

This keeps long-term evolution clear as contributors join.

---

## 12) Living Document Policy

This file is a living baseline. The **Development Bible** (`/docs/DEVELOPMENT_BIBLE.md`) is the canonical, comprehensive design authority for ghOSt. These LLM instructions provide working rules for AI assistance; the Bible provides the full project philosophy, architecture, and contribution standards.

Rules for updates:

- Keep sections concise and practical.
- Add new constraints before adding implementation-specific details.
- Prefer explicit requirements over vague preferences.
- Preserve backward context when changing direction (note date/reason).

Suggested cadence:

- Update this document whenever architecture, boot targets, language boundaries, or UX strategy changes.
