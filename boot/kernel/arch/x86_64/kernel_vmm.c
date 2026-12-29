#include "ghost_kernel_vmm_internal.h"
#include "ghost_pmm.h"

#define GHOST_VMM_ENTRY_COUNT 512U
#define GHOST_VMM_ADDRESS_MASK 0x000FFFFFFFFFF000ULL
#define GHOST_VMM_LARGE_ADDRESS_MASK 0x000FFFFFFFE00000ULL
#define GHOST_VMM_LARGE_PAGE_FLAG 0x080ULL
#define GHOST_VMM_ACCESSED_FLAG 0x020ULL
#define GHOST_VMM_DIRTY_FLAG 0x040ULL
#define GHOST_VMM_PAGE_OFFSET_MASK (GHOST_VMM_PAGE_SIZE - 1ULL)
#define GHOST_VMM_LARGE_OFFSET_MASK (GHOST_VMM_LARGE_PAGE_SIZE - 1ULL)
#define GHOST_VMM_MAPPING_FLAG_MASK 0x80000000000001FFULL
#define GHOST_VMM_ALLOWED_MAPPING_FLAGS \
    (GHOST_VMM_FLAG_PRESENT | GHOST_VMM_FLAG_WRITABLE | \
     GHOST_VMM_FLAG_WRITE_THROUGH | GHOST_VMM_FLAG_CACHE_DISABLE | \
     GHOST_VMM_FLAG_GLOBAL | GHOST_VMM_FLAG_NO_EXECUTE)

GhostVmmContext_t g_ghost_vmm_context;
GhostVmmKernelSections_t g_ghost_vmm_kernel_sections;

static UINT64 *table_pointer(UINT64 physical_address)
{
    return (UINT64 *)(UINTN)(g_ghost_vmm_context.page_table_virtual_base + physical_address);
}

static UINT8 is_canonical_address(UINT64 address)
{
    UINT64 upper_bits;

    upper_bits = address >> 48U;

    if ((address & (1ULL << 47U)) == 0ULL) {
        return upper_bits == 0ULL;
    }

    return upper_bits == 0xFFFFULL;
}

UINT32 ghost_vmm_allocate_table(UINT64 *physical_address_out)
{
    UINT64 physical_address;
    UINT64 *entries;
    UINTN index;

    physical_address = ghost_pmm_alloc_page();

    if (physical_address == 0ULL) {
        return GHOST_VMM_ERROR_NO_MEMORY;
    }

    entries = table_pointer(physical_address);

    for (index = 0; index < GHOST_VMM_ENTRY_COUNT; ++index) {
        entries[index] = 0ULL;
    }

    *physical_address_out = physical_address;
    return GHOST_VMM_SUCCESS;
}

static UINT32 get_or_create_table(UINT64 *parent_entry, UINT64 **table_out)
{
    UINT64 child_physical_address;
    UINT32 status;

    if ((*parent_entry & GHOST_VMM_FLAG_PRESENT) != 0ULL) {
        if ((*parent_entry & GHOST_VMM_LARGE_PAGE_FLAG) != 0ULL) {
            return GHOST_VMM_ERROR_CONFLICT;
        }

        *table_out = table_pointer(*parent_entry & GHOST_VMM_ADDRESS_MASK);
        return GHOST_VMM_SUCCESS;
    }

    status = ghost_vmm_allocate_table(&child_physical_address);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    *parent_entry = child_physical_address |
                    GHOST_VMM_FLAG_PRESENT |
                    GHOST_VMM_FLAG_WRITABLE;
    *table_out = table_pointer(child_physical_address);
    return GHOST_VMM_SUCCESS;
}

static UINT32 split_large_page(UINT64 *directory_entry)
{
    UINT64 table_physical_address;
    UINT64 *table_entries;
    UINT64 large_physical_base;
    UINT64 leaf_flags;
    UINTN index;
    UINT32 status;

    if ((*directory_entry & (GHOST_VMM_FLAG_PRESENT | GHOST_VMM_LARGE_PAGE_FLAG)) !=
        (GHOST_VMM_FLAG_PRESENT | GHOST_VMM_LARGE_PAGE_FLAG)) {
        return GHOST_VMM_ERROR_INVALID;
    }

    status = ghost_vmm_allocate_table(&table_physical_address);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    table_entries = table_pointer(table_physical_address);
    large_physical_base = *directory_entry & GHOST_VMM_LARGE_ADDRESS_MASK;
    leaf_flags = *directory_entry &
                 (GHOST_VMM_FLAG_PRESENT |
                  GHOST_VMM_FLAG_WRITABLE |
                  GHOST_VMM_FLAG_WRITE_THROUGH |
                  GHOST_VMM_FLAG_CACHE_DISABLE |
                  GHOST_VMM_FLAG_GLOBAL |
                  GHOST_VMM_ACCESSED_FLAG |
                  GHOST_VMM_DIRTY_FLAG |
                  GHOST_VMM_FLAG_NO_EXECUTE);

    for (index = 0; index < GHOST_VMM_ENTRY_COUNT; ++index) {
        table_entries[index] = large_physical_base +
                               (UINT64)index * GHOST_VMM_PAGE_SIZE |
                               leaf_flags;
    }

    *directory_entry = table_physical_address |
                       GHOST_VMM_FLAG_PRESENT |
                       GHOST_VMM_FLAG_WRITABLE;
    return GHOST_VMM_SUCCESS;
}

UINT32 ghost_vmm_map_page_in_root(
    UINT64 root_physical_address,
    UINT64 virtual_address,
    UINT64 physical_address,
    UINT64 flags)
{
    UINT64 *pml4;
    UINT64 *pdpt;
    UINT64 *page_directory;
    UINT64 *page_table;
    UINT64 *directory_entry;
    UINT64 *page_entry;
    UINT32 status;

    if (root_physical_address == 0ULL ||
        !is_canonical_address(virtual_address) ||
        (virtual_address & GHOST_VMM_PAGE_OFFSET_MASK) != 0ULL ||
        (physical_address & GHOST_VMM_PAGE_OFFSET_MASK) != 0ULL ||
        (physical_address & ~GHOST_VMM_ADDRESS_MASK) != 0ULL ||
        (flags & GHOST_VMM_FLAG_PRESENT) == 0ULL ||
        (flags & ~GHOST_VMM_ALLOWED_MAPPING_FLAGS) != 0ULL) {
        return GHOST_VMM_ERROR_INVALID;
    }

    pml4 = table_pointer(root_physical_address);
    status = get_or_create_table(&pml4[(virtual_address >> 39U) & 0x1FFULL], &pdpt);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    status = get_or_create_table(&pdpt[(virtual_address >> 30U) & 0x1FFULL], &page_directory);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    directory_entry = &page_directory[(virtual_address >> 21U) & 0x1FFULL];

    if ((*directory_entry & GHOST_VMM_LARGE_PAGE_FLAG) != 0ULL) {
        status = split_large_page(directory_entry);

        if (status != GHOST_VMM_SUCCESS) {
            return status;
        }
    }

    status = get_or_create_table(directory_entry, &page_table);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    page_entry = &page_table[(virtual_address >> 12U) & 0x1FFULL];

    if ((*page_entry & GHOST_VMM_FLAG_PRESENT) != 0ULL) {
        if ((*page_entry & GHOST_VMM_ADDRESS_MASK) == physical_address &&
            ((*page_entry & GHOST_VMM_MAPPING_FLAG_MASK) &
             ~(GHOST_VMM_ACCESSED_FLAG | GHOST_VMM_DIRTY_FLAG)) == flags) {
            return GHOST_VMM_SUCCESS;
        }

        return GHOST_VMM_ERROR_CONFLICT;
    }

    *page_entry = physical_address | flags;
    return GHOST_VMM_SUCCESS;
}

UINT32 ghost_vmm_map_large_page_in_root(
    UINT64 root_physical_address,
    UINT64 virtual_address,
    UINT64 physical_address,
    UINT64 flags)
{
    UINT64 *pml4;
    UINT64 *pdpt;
    UINT64 *page_directory;
    UINT64 *directory_entry;
    UINT64 expected_entry;
    UINT32 status;

    if (root_physical_address == 0ULL ||
        !is_canonical_address(virtual_address) ||
        (virtual_address & GHOST_VMM_LARGE_OFFSET_MASK) != 0ULL ||
        (physical_address & GHOST_VMM_LARGE_OFFSET_MASK) != 0ULL ||
        (physical_address & ~GHOST_VMM_LARGE_ADDRESS_MASK) != 0ULL ||
        (flags & GHOST_VMM_FLAG_PRESENT) == 0ULL ||
        (flags & ~GHOST_VMM_ALLOWED_MAPPING_FLAGS) != 0ULL) {
        return GHOST_VMM_ERROR_INVALID;
    }

    pml4 = table_pointer(root_physical_address);
    status = get_or_create_table(&pml4[(virtual_address >> 39U) & 0x1FFULL], &pdpt);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    status = get_or_create_table(&pdpt[(virtual_address >> 30U) & 0x1FFULL], &page_directory);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    directory_entry = &page_directory[(virtual_address >> 21U) & 0x1FFULL];
    expected_entry = physical_address | flags | GHOST_VMM_LARGE_PAGE_FLAG;

    if ((*directory_entry & GHOST_VMM_FLAG_PRESENT) != 0ULL) {
        if ((*directory_entry & GHOST_VMM_LARGE_ADDRESS_MASK) == physical_address &&
            (*directory_entry & (GHOST_VMM_MAPPING_FLAG_MASK | GHOST_VMM_LARGE_PAGE_FLAG)) ==
                (flags | GHOST_VMM_LARGE_PAGE_FLAG)) {
            return GHOST_VMM_SUCCESS;
        }

        return GHOST_VMM_ERROR_CONFLICT;
    }

    *directory_entry = expected_entry;
    return GHOST_VMM_SUCCESS;
}

UINT32 ghost_vmm_map_page(
    const GhostVmmContext_t *context,
    UINT64 virtual_address,
    UINT64 physical_address,
    UINT64 flags)
{
    UINT32 status;

    if (context == (VOID *)0 || physical_address >= context->physical_address_limit) {
        return GHOST_VMM_ERROR_INVALID;
    }

    status = ghost_vmm_map_page_in_root(
        context->root_physical_address,
        virtual_address,
        physical_address,
        flags);

    if (status == GHOST_VMM_SUCCESS) {
        UINT64 active_root;

        __asm__ volatile("mov %%cr3, %0" : "=r"(active_root));

        if ((active_root & GHOST_VMM_ADDRESS_MASK) == context->root_physical_address) {
            __asm__ volatile("invlpg (%0)" : : "r"(virtual_address) : "memory");
        }
    }

    return status;
}

UINT32 ghost_vmm_unmap_page(
    const GhostVmmContext_t *context,
    UINT64 virtual_address,
    UINT64 *physical_address_out)
{
    UINT64 *pml4;
    UINT64 *pdpt;
    UINT64 *page_directory;
    UINT64 *page_table;
    UINT64 *directory_entry;
    UINT64 *page_entry;
    UINT64 active_root;
    UINT32 status;

    if (context == (VOID *)0 ||
        context->root_physical_address == 0ULL ||
        !is_canonical_address(virtual_address) ||
        (virtual_address & GHOST_VMM_PAGE_OFFSET_MASK) != 0ULL) {
        return GHOST_VMM_ERROR_INVALID;
    }

    pml4 = table_pointer(context->root_physical_address);
    if ((pml4[(virtual_address >> 39U) & 0x1FFULL] & GHOST_VMM_FLAG_PRESENT) == 0ULL) {
        return GHOST_VMM_ERROR_INVALID;
    }

    pdpt = table_pointer(pml4[(virtual_address >> 39U) & 0x1FFULL] & GHOST_VMM_ADDRESS_MASK);
    if ((pdpt[(virtual_address >> 30U) & 0x1FFULL] & GHOST_VMM_FLAG_PRESENT) == 0ULL) {
        return GHOST_VMM_ERROR_INVALID;
    }

    if ((pdpt[(virtual_address >> 30U) & 0x1FFULL] & GHOST_VMM_LARGE_PAGE_FLAG) != 0ULL) {
        return GHOST_VMM_ERROR_UNSUPPORTED;
    }

    page_directory = table_pointer(pdpt[(virtual_address >> 30U) & 0x1FFULL] & GHOST_VMM_ADDRESS_MASK);
    directory_entry = &page_directory[(virtual_address >> 21U) & 0x1FFULL];

    if ((*directory_entry & GHOST_VMM_FLAG_PRESENT) == 0ULL) {
        return GHOST_VMM_ERROR_INVALID;
    }

    if ((*directory_entry & GHOST_VMM_LARGE_PAGE_FLAG) != 0ULL) {
        status = split_large_page(directory_entry);

        if (status != GHOST_VMM_SUCCESS) {
            return status;
        }
    }

    page_table = table_pointer(*directory_entry & GHOST_VMM_ADDRESS_MASK);
    page_entry = &page_table[(virtual_address >> 12U) & 0x1FFULL];

    if ((*page_entry & GHOST_VMM_FLAG_PRESENT) == 0ULL) {
        return GHOST_VMM_ERROR_INVALID;
    }

    if (physical_address_out != (VOID *)0) {
        *physical_address_out = *page_entry & GHOST_VMM_ADDRESS_MASK;
    }

    *page_entry = 0ULL;
    __asm__ volatile("mov %%cr3, %0" : "=r"(active_root));

    if ((active_root & GHOST_VMM_ADDRESS_MASK) == context->root_physical_address) {
        __asm__ volatile("invlpg (%0)" : : "r"(virtual_address) : "memory");
    }

    return GHOST_VMM_SUCCESS;
}
