#include "ghost_kernel_heap.h"
#include "ghost_kernel_vmm.h"
#include "ghost_pmm.h"

#define GHOST_HEAP_ARENA_ORDER 8U
#define GHOST_HEAP_ARENA_SIZE GHOST_HEAP_ARENA_SIZE_BYTES
#define GHOST_HEAP_MIN_ORDER 5U
#define GHOST_HEAP_MAX_ORDER 20U
#define GHOST_HEAP_ORDER_COUNT (GHOST_HEAP_MAX_ORDER - GHOST_HEAP_MIN_ORDER + 1U)
#define GHOST_HEAP_ALLOCATION_MAGIC 0x47484F5354484541ULL

typedef struct GhostHeapFreeBlock {
    struct GhostHeapFreeBlock *previous;
    struct GhostHeapFreeBlock *next;
} GhostHeapFreeBlock_t;

typedef struct {
    UINT64 magic;
    UINT32 order;
    UINT32 arena_index;
} GhostHeapAllocationHeader_t;

typedef struct {
    UINT64 physical_base;
    UINT8 *virtual_base;
    GhostHeapFreeBlock_t *free_lists[GHOST_HEAP_ORDER_COUNT];
    UINT8 active;
} GhostHeapArena_t;

_Static_assert(sizeof(GhostHeapFreeBlock_t) == 16U, "heap free-block layout mismatch");
_Static_assert(sizeof(GhostHeapAllocationHeader_t) == 16U, "heap allocation header layout mismatch");

static GhostHeapArena_t s_arenas[GHOST_HEAP_MAX_ARENAS];
static UINT64 s_allocated_bytes;
static UINT32 s_arena_count;
static UINT32 s_arena_slots;
static UINT32 s_allocation_count;
static UINT8 s_initialized;

static UINT32 order_to_index(UINT32 order)
{
    return order - GHOST_HEAP_MIN_ORDER;
}

static UINT64 order_to_size(UINT32 order)
{
    return 1ULL << order;
}

static VOID insert_free_block(
    GhostHeapArena_t *arena,
    UINT32 order,
    GhostHeapFreeBlock_t *block)
{
    GhostHeapFreeBlock_t *head;

    head = arena->free_lists[order_to_index(order)];
    block->previous = (GhostHeapFreeBlock_t *)0;
    block->next = head;

    if (head != (VOID *)0) {
        head->previous = block;
    }

    arena->free_lists[order_to_index(order)] = block;
}

static VOID remove_free_block(
    GhostHeapArena_t *arena,
    UINT32 order,
    GhostHeapFreeBlock_t *block)
{
    if (block->previous != (VOID *)0) {
        block->previous->next = block->next;
    }
    else {
        arena->free_lists[order_to_index(order)] = block->next;
    }

    if (block->next != (VOID *)0) {
        block->next->previous = block->previous;
    }
}

static GhostHeapFreeBlock_t *find_free_block(
    GhostHeapArena_t *arena,
    UINT32 order,
    UINT8 *virtual_address)
{
    GhostHeapFreeBlock_t *block;

    block = arena->free_lists[order_to_index(order)];

    while (block != (VOID *)0) {
        if ((UINT8 *)block == virtual_address) {
            return block;
        }

        block = block->next;
    }

    return (GhostHeapFreeBlock_t *)0;
}

static UINT32 add_arena(VOID)
{
    const GhostVmmContext_t *vmm_context;
    UINT64 physical_base;
    UINT64 virtual_base;
    UINT32 index;

    if (s_arena_count >= GHOST_HEAP_MAX_ARENAS) {
        return GHOST_HEAP_ERROR_ARENA_LIMIT;
    }

    physical_base = ghost_pmm_alloc_contiguous_pages(GHOST_HEAP_ARENA_ORDER);

    if (physical_base == 0ULL) {
        return GHOST_HEAP_ERROR_NO_MEMORY;
    }

    vmm_context = ghost_vmm_context();
    virtual_base = ghost_vmm_physical_to_direct(vmm_context, physical_base);

    if (virtual_base == 0ULL) {
        ghost_pmm_free_contiguous_pages(physical_base, GHOST_HEAP_ARENA_ORDER);
        return GHOST_HEAP_ERROR_CORRUPTION;
    }

    for (index = 0; index < s_arena_slots; ++index) {
        if (s_arenas[index].active == 0U) {
            break;
        }
    }

    if (index == s_arena_slots) {
        ++s_arena_slots;
    }

    s_arenas[index].physical_base = physical_base;
    s_arenas[index].virtual_base = (UINT8 *)(UINTN)virtual_base;
    s_arenas[index].active = 1U;

    for (UINT32 order = GHOST_HEAP_MIN_ORDER; order <= GHOST_HEAP_MAX_ORDER; ++order) {
        s_arenas[index].free_lists[order_to_index(order)] = (GhostHeapFreeBlock_t *)0;
    }

    insert_free_block(
        &s_arenas[index],
        GHOST_HEAP_MAX_ORDER,
        (GhostHeapFreeBlock_t *)(UINTN)virtual_base);
    ++s_arena_count;
    return GHOST_HEAP_SUCCESS;
}

UINT32 ghost_heap_initialize(VOID)
{
    UINT32 status;

    if (s_initialized) {
        return GHOST_HEAP_SUCCESS;
    }

    status = add_arena();

    if (status != GHOST_HEAP_SUCCESS) {
        return status;
    }

    s_initialized = 1U;
    return GHOST_HEAP_SUCCESS;
}

static UINT32 find_block_order(UINTN size_bytes, UINT32 *order_out)
{
    UINT64 required_size;
    UINT32 order;

    if (size_bytes == 0U) {
        return GHOST_HEAP_ERROR_INVALID;
    }

    if ((UINT64)size_bytes > GHOST_HEAP_MAX_ALLOCATION_SIZE ||
        (UINT64)size_bytes > (~0ULL - sizeof(GhostHeapAllocationHeader_t))) {
        return GHOST_HEAP_ERROR_TOO_LARGE;
    }

    required_size = (UINT64)size_bytes + sizeof(GhostHeapAllocationHeader_t);
    order = GHOST_HEAP_MIN_ORDER;

    while (order <= GHOST_HEAP_MAX_ORDER && order_to_size(order) < required_size) {
        ++order;
    }

    if (order > GHOST_HEAP_MAX_ORDER) {
        return GHOST_HEAP_ERROR_TOO_LARGE;
    }

    *order_out = order;
    return GHOST_HEAP_SUCCESS;
}

static UINT32 allocate_from_arenas(UINT32 requested_order, VOID **allocation_out)
{
    GhostHeapAllocationHeader_t *header;
    GhostHeapArena_t *arena;
    GhostHeapFreeBlock_t *block;
    GhostHeapFreeBlock_t *split_buddy;
    UINT32 arena_index;
    UINT32 order;

    for (arena_index = 0; arena_index < s_arena_slots; ++arena_index) {
        if (s_arenas[arena_index].active == 0U) {
            continue;
        }

        arena = &s_arenas[arena_index];

        for (order = requested_order; order <= GHOST_HEAP_MAX_ORDER; ++order) {
            block = arena->free_lists[order_to_index(order)];

            if (block == (VOID *)0) {
                continue;
            }

            remove_free_block(arena, order, block);

            while (order > requested_order) {
                --order;
                split_buddy = (GhostHeapFreeBlock_t *)((UINT8 *)block + order_to_size(order));
                insert_free_block(arena, order, split_buddy);
            }

            header = (GhostHeapAllocationHeader_t *)block;
            header->magic = GHOST_HEAP_ALLOCATION_MAGIC;
            header->order = order;
            header->arena_index = arena_index;
            s_allocated_bytes += order_to_size(order);
            ++s_allocation_count;
            *allocation_out = (UINT8 *)block + sizeof(GhostHeapAllocationHeader_t);
            return GHOST_HEAP_SUCCESS;
        }
    }

    return GHOST_HEAP_ERROR_NO_MEMORY;
}

UINT32 ghost_heap_allocate(UINTN size_bytes, VOID **allocation_out)
{
    UINT32 order;
    UINT32 status;

    if (allocation_out == (VOID *)0) {
        return GHOST_HEAP_ERROR_INVALID;
    }

    *allocation_out = (VOID *)0;

    if (!s_initialized) {
        return GHOST_HEAP_ERROR_NOT_INITIALIZED;
    }

    status = find_block_order(size_bytes, &order);

    if (status != GHOST_HEAP_SUCCESS) {
        return status;
    }

    for (;;) {
        status = allocate_from_arenas(order, allocation_out);

        if (status == GHOST_HEAP_SUCCESS) {
            return GHOST_HEAP_SUCCESS;
        }

        status = add_arena();

        if (status != GHOST_HEAP_SUCCESS) {
            return status;
        }
    }
}

UINT32 ghost_heap_free(VOID *allocation)
{
    GhostHeapAllocationHeader_t *header;
    GhostHeapArena_t *arena;
    GhostHeapFreeBlock_t *buddy;
    UINT64 allocation_address;
    UINT64 block_offset;
    UINT64 block_size;
    UINT64 buddy_offset;
    UINT32 arena_index;
    UINT32 order;

    if (!s_initialized) {
        return GHOST_HEAP_ERROR_NOT_INITIALIZED;
    }

    if (allocation == (VOID *)0) {
        return GHOST_HEAP_ERROR_INVALID;
    }

    allocation_address = (UINT64)(UINTN)allocation;

    for (arena_index = 0; arena_index < s_arena_slots; ++arena_index) {
        if (s_arenas[arena_index].active == 0U) {
            continue;
        }

        if (allocation_address >= (UINT64)(UINTN)s_arenas[arena_index].virtual_base +
                                      sizeof(GhostHeapAllocationHeader_t) &&
            allocation_address < (UINT64)(UINTN)s_arenas[arena_index].virtual_base +
                                     GHOST_HEAP_ARENA_SIZE) {
            break;
        }
    }

    if (arena_index == s_arena_slots) {
        return GHOST_HEAP_ERROR_BAD_POINTER;
    }

    arena = &s_arenas[arena_index];
    header = (GhostHeapAllocationHeader_t *)((UINT8 *)allocation - sizeof(GhostHeapAllocationHeader_t));

    if (header->magic != GHOST_HEAP_ALLOCATION_MAGIC ||
        header->arena_index != arena_index ||
        header->order < GHOST_HEAP_MIN_ORDER ||
        header->order > GHOST_HEAP_MAX_ORDER) {
        return GHOST_HEAP_ERROR_BAD_POINTER;
    }

    order = header->order;
    block_size = order_to_size(order);
    block_offset = (UINT64)(UINTN)header - (UINT64)(UINTN)arena->virtual_base;

    if ((block_offset & (block_size - 1ULL)) != 0ULL ||
        block_offset > GHOST_HEAP_ARENA_SIZE - block_size) {
        return GHOST_HEAP_ERROR_BAD_POINTER;
    }

    header->magic = 0ULL;
    s_allocated_bytes -= block_size;
    --s_allocation_count;
    buddy_offset = block_offset;

    while (order < GHOST_HEAP_MAX_ORDER) {
        GhostHeapFreeBlock_t *block;

        buddy_offset = block_offset ^ order_to_size(order);
        buddy = find_free_block(
            arena,
            order,
            arena->virtual_base + buddy_offset);

        if (buddy == (VOID *)0) {
            break;
        }

        remove_free_block(arena, order, buddy);

        if (buddy_offset < block_offset) {
            block_offset = buddy_offset;
        }

        ++order;
        block = (GhostHeapFreeBlock_t *)(arena->virtual_base + block_offset);
        block->previous = (GhostHeapFreeBlock_t *)0;
        block->next = (GhostHeapFreeBlock_t *)0;
    }

    if (order == GHOST_HEAP_MAX_ORDER && arena_index != 0U && block_offset == 0ULL) {
        UINT32 pmm_status;

        pmm_status = ghost_pmm_free_contiguous_pages(
            arena->physical_base,
            GHOST_HEAP_ARENA_ORDER);

        if (pmm_status != GHOST_PMM_SUCCESS) {
            insert_free_block(
                arena,
                order,
                (GhostHeapFreeBlock_t *)(arena->virtual_base + block_offset));
            return GHOST_HEAP_ERROR_CORRUPTION;
        }

        for (UINT32 free_order = GHOST_HEAP_MIN_ORDER; free_order <= GHOST_HEAP_MAX_ORDER; ++free_order) {
            arena->free_lists[order_to_index(free_order)] = (GhostHeapFreeBlock_t *)0;
        }

        arena->physical_base = 0ULL;
        arena->virtual_base = (UINT8 *)0;
        arena->active = 0U;
        --s_arena_count;
        return GHOST_HEAP_SUCCESS;
    }

    insert_free_block(arena, order, (GhostHeapFreeBlock_t *)(arena->virtual_base + block_offset));
    return GHOST_HEAP_SUCCESS;
}

UINT32 ghost_heap_get_stats(GhostHeapStats_t *stats_out)
{
    if (!s_initialized) {
        return GHOST_HEAP_ERROR_NOT_INITIALIZED;
    }

    if (stats_out == (VOID *)0) {
        return GHOST_HEAP_ERROR_INVALID;
    }

    stats_out->total_bytes = (UINT64)s_arena_count * GHOST_HEAP_ARENA_SIZE;
    stats_out->allocated_bytes = s_allocated_bytes;
    stats_out->free_bytes = stats_out->total_bytes - stats_out->allocated_bytes;
    stats_out->arena_count = s_arena_count;
    stats_out->allocation_count = s_allocation_count;
    return GHOST_HEAP_SUCCESS;
}

UINT32 ghost_heap_self_test(VOID)
{
    static const UINTN request_sizes[] = {
        1U,
        31U,
        257U,
        4097U
    };
    VOID *allocations[sizeof(request_sizes) / sizeof(request_sizes[0])];
    VOID *growth_allocations[2];
    GhostHeapStats_t initial_stats;
    GhostHeapStats_t final_stats;
    UINT8 *bytes;
    UINTN index;
    UINT32 status;

    status = ghost_heap_get_stats(&initial_stats);

    if (status != GHOST_HEAP_SUCCESS) {
        return status;
    }

    if (initial_stats.allocated_bytes != 0ULL || initial_stats.allocation_count != 0U) {
        return GHOST_HEAP_ERROR_INVALID;
    }

    for (index = 0; index < sizeof(request_sizes) / sizeof(request_sizes[0]); ++index) {
        status = ghost_heap_allocate(request_sizes[index], &allocations[index]);

        if (status != GHOST_HEAP_SUCCESS) {
            while (index > 0U) {
                UINT32 free_status;

                --index;
                free_status = ghost_heap_free(allocations[index]);

                if (free_status != GHOST_HEAP_SUCCESS) {
                    return free_status;
                }
            }

            return status;
        }

        if (((UINTN)allocations[index] & 0xFULL) != 0ULL) {
            return GHOST_HEAP_ERROR_CORRUPTION;
        }

        bytes = (UINT8 *)allocations[index];
        bytes[0] = (UINT8)index;

        if (request_sizes[index] == 1U) {
            bytes[0] = (UINT8)(0xA0U + index);
        }
        else {
            bytes[request_sizes[index] - 1U] = (UINT8)(0xA0U + index);
        }
    }

    for (index = 0; index < sizeof(request_sizes) / sizeof(request_sizes[0]); ++index) {
        bytes = (UINT8 *)allocations[index];

        if ((request_sizes[index] == 1U && bytes[0] != (UINT8)(0xA0U + index)) ||
            (request_sizes[index] > 1U &&
             (bytes[0] != (UINT8)index ||
              bytes[request_sizes[index] - 1U] != (UINT8)(0xA0U + index)))) {
            return GHOST_HEAP_ERROR_CORRUPTION;
        }
    }

    for (index = sizeof(request_sizes) / sizeof(request_sizes[0]); index > 0U; --index) {
        status = ghost_heap_free(allocations[index - 1U]);

        if (status != GHOST_HEAP_SUCCESS) {
            return status;
        }
    }

    status = ghost_heap_get_stats(&final_stats);

    if (status != GHOST_HEAP_SUCCESS ||
        final_stats.allocated_bytes != 0ULL ||
        final_stats.free_bytes != final_stats.total_bytes ||
        final_stats.allocation_count != 0U) {
        return GHOST_HEAP_ERROR_CORRUPTION;
    }

    status = ghost_heap_allocate(GHOST_HEAP_MAX_ALLOCATION_SIZE, &growth_allocations[0]);

    if (status != GHOST_HEAP_SUCCESS) {
        return status;
    }

    status = ghost_heap_allocate(GHOST_HEAP_MAX_ALLOCATION_SIZE, &growth_allocations[1]);

    if (status != GHOST_HEAP_SUCCESS) {
        UINT32 free_status;

        free_status = ghost_heap_free(growth_allocations[0]);

        if (free_status != GHOST_HEAP_SUCCESS) {
            return free_status;
        }

        return status;
    }

    status = ghost_heap_free(growth_allocations[1]);

    if (status != GHOST_HEAP_SUCCESS) {
        return status;
    }

    status = ghost_heap_free(growth_allocations[0]);

    if (status != GHOST_HEAP_SUCCESS) {
        return status;
    }

    status = ghost_heap_get_stats(&initial_stats);

    if (status != GHOST_HEAP_SUCCESS ||
        initial_stats.arena_count != final_stats.arena_count ||
        initial_stats.allocated_bytes != 0ULL ||
        initial_stats.free_bytes != initial_stats.total_bytes ||
        initial_stats.allocation_count != 0U) {
        return GHOST_HEAP_ERROR_CORRUPTION;
    }

#if defined(GHOST_HEAP_TEST_EXHAUSTION)
    {
        VOID *arena_allocations[GHOST_HEAP_MAX_ARENAS];
        VOID *overflow_allocation;
        UINT32 allocated_arenas;

        for (allocated_arenas = 0; allocated_arenas < GHOST_HEAP_MAX_ARENAS; ++allocated_arenas) {
            status = ghost_heap_allocate(
                GHOST_HEAP_MAX_ALLOCATION_SIZE,
                &arena_allocations[allocated_arenas]);

            if (status != GHOST_HEAP_SUCCESS) {
                while (allocated_arenas > 0U) {
                    UINT32 free_status;

                    --allocated_arenas;
                    free_status = ghost_heap_free(arena_allocations[allocated_arenas]);

                    if (free_status != GHOST_HEAP_SUCCESS) {
                        return free_status;
                    }
                }

                return status;
            }
        }

        status = ghost_heap_allocate(GHOST_HEAP_MAX_ALLOCATION_SIZE, &overflow_allocation);

        if (status != GHOST_HEAP_ERROR_ARENA_LIMIT || overflow_allocation != (VOID *)0) {
            return GHOST_HEAP_ERROR_CORRUPTION;
        }

        while (allocated_arenas > 0U) {
            --allocated_arenas;
            status = ghost_heap_free(arena_allocations[allocated_arenas]);

            if (status != GHOST_HEAP_SUCCESS) {
                return status;
            }
        }

        status = ghost_heap_get_stats(&final_stats);

        if (status != GHOST_HEAP_SUCCESS ||
            final_stats.arena_count != initial_stats.arena_count ||
            final_stats.allocated_bytes != 0ULL ||
            final_stats.free_bytes != final_stats.total_bytes ||
            final_stats.allocation_count != 0U) {
            return GHOST_HEAP_ERROR_CORRUPTION;
        }
    }
#endif

    return GHOST_HEAP_SUCCESS;
}
