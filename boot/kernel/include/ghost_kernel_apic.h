#pragma once

#include "ghost_kernel_acpi.h"

#define GHOST_APIC_SUCCESS 0U
#define GHOST_APIC_ERROR_INVALID 1U
#define GHOST_APIC_ERROR_UNSUPPORTED 2U
#define GHOST_APIC_ERROR_NO_MEMORY 3U
#define GHOST_APIC_ERROR_TIMER_CALIBRATION 4U

UINT32 ghost_apic_initialize(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context);
UINT8 ghost_apic_timer_ready(VOID);
UINT8 ghost_apic_uart_irq_ready(VOID);
UINT8 ghost_apic_x2apic_enabled(VOID);
UINT64 ghost_apic_timer_ticks(VOID);
VOID ghost_apic_timer_interrupt(VOID);
VOID ghost_apic_uart_interrupt(VOID);
VOID ghost_apic_spurious_interrupt(VOID);
