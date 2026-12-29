#pragma once

#include "ghost_kernel_apic.h"

UINT32 ghost_apic_map_mmio_page(
    const GhostVmmContext_t *vmm_context,
    UINT64 virtual_address,
    UINT64 physical_address);
UINT32 ghost_apic_ioapic_initialize(
    const GhostVmmContext_t *vmm_context,
    const GhostAcpiMadtInfo_t *madt);
UINT32 ghost_apic_ioapic_configure_uart(
    const GhostAcpiMadtInfo_t *madt,
    UINT32 apic_id);
VOID ghost_apic_ioapic_unmask_uart(VOID);
UINT8 ghost_apic_ioapic_uart_ready(VOID);
