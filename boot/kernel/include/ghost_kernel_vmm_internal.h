#pragma once

#include "ghost_kernel_vmm.h"

extern GhostVmmContext_t g_ghost_vmm_context;

typedef struct {
    UINT64 physical_base;
    UINT64 image_size;
    UINT64 mapped_size;
    UINT64 text_start_offset;
    UINT64 text_end_offset;
    UINT64 data_start_offset;
} GhostVmmKernelSections_t;

extern GhostVmmKernelSections_t g_ghost_vmm_kernel_sections;

UINT32 ghost_vmm_allocate_table(UINT64 *physical_address_out);
UINT32 ghost_vmm_map_page_in_root(
    UINT64 root_physical_address,
    UINT64 virtual_address,
    UINT64 physical_address,
    UINT64 flags);
UINT32 ghost_vmm_map_large_page_in_root(
    UINT64 root_physical_address,
    UINT64 virtual_address,
    UINT64 physical_address,
    UINT64 flags);
VOID ghost_vmm_activate_root(UINT64 root_physical_address);
