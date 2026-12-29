#pragma once

#include "ghost_boot_info.h"

#define GHOST_VMM_KERNEL_BASE 0xFFFFFFFF80000000ULL
#define GHOST_VMM_DIRECT_MAP_BASE 0xFFFF800000000000ULL
#define GHOST_VMM_KERNEL_STACK_BASE 0xFFFF900000001000ULL
#define GHOST_VMM_PAGE_SIZE 4096ULL
#define GHOST_VMM_LARGE_PAGE_SIZE 0x200000ULL

#define GHOST_VMM_FLAG_PRESENT 0x001ULL
#define GHOST_VMM_FLAG_WRITABLE 0x002ULL
#define GHOST_VMM_FLAG_WRITE_THROUGH 0x008ULL
#define GHOST_VMM_FLAG_CACHE_DISABLE 0x010ULL
#define GHOST_VMM_FLAG_GLOBAL 0x100ULL
#define GHOST_VMM_FLAG_NO_EXECUTE 0x8000000000000000ULL

#define GHOST_VMM_SUCCESS 0U
#define GHOST_VMM_ERROR_INVALID 1U
#define GHOST_VMM_ERROR_NO_MEMORY 2U
#define GHOST_VMM_ERROR_CONFLICT 3U
#define GHOST_VMM_ERROR_UNSUPPORTED 4U

typedef struct {
    UINT64 root_physical_address;
    UINT64 physical_address_limit;
    UINT64 ram_address_limit;
    UINT64 page_table_virtual_base;
    UINT64 kernel_virtual_base;
    UINT64 kernel_physical_base;
    UINT64 kernel_image_size;
    UINT64 direct_map_base;
} GhostVmmContext_t;

UINT32 ghost_vmm_initialize(const GhostBootInfo_t *boot_info);
UINT32 ghost_vmm_drop_identity_map(const GhostBootInfo_t *boot_info);
const GhostVmmContext_t *ghost_vmm_context(VOID);
UINT64 ghost_vmm_physical_to_direct(const GhostVmmContext_t *context, UINT64 physical_address);
UINT32 ghost_vmm_map_page(
    const GhostVmmContext_t *context,
    UINT64 virtual_address,
    UINT64 physical_address,
    UINT64 flags);
UINT32 ghost_vmm_unmap_page(
    const GhostVmmContext_t *context,
    UINT64 virtual_address,
    UINT64 *physical_address_out);

__attribute__((noreturn)) VOID ghost_vmm_switch_to_higher_half(
    UINT64 root_physical_address,
    UINT64 entry_point,
    const GhostBootInfo_t *boot_info,
    UINT64 stack_top);
