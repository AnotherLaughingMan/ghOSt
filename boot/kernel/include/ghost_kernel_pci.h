#pragma once

#include "ghost_kernel_iommu.h"

#define GHOST_PCI_SUCCESS 0U
#define GHOST_PCI_ERROR_INVALID 1U
#define GHOST_PCI_ERROR_NOT_FOUND 2U
#define GHOST_PCI_ERROR_VMM 3U
#define GHOST_PCI_ERROR_HARDWARE 4U
#define GHOST_PCI_ERROR_DMA_ISOLATION 5U

typedef struct {
    UINT32 buses_scanned;
    UINT32 functions_seen;
    UINT32 bus_masters_cleared;
} GhostPciQuiesceStats_t;

UINT32 ghost_pci_quiesce_bus_masters(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    GhostPciQuiesceStats_t *stats_out);
UINT32 ghost_pci_set_bus_master(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    const GhostIommuDevice_t *device,
    UINT8 enabled);
