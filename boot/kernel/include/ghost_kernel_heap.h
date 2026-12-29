#pragma once

#include "ghost_uefi.h"

#define GHOST_HEAP_SUCCESS 0U
#define GHOST_HEAP_ERROR_INVALID 1U
#define GHOST_HEAP_ERROR_NO_MEMORY 2U
#define GHOST_HEAP_ERROR_BAD_POINTER 3U
#define GHOST_HEAP_ERROR_TOO_LARGE 4U
#define GHOST_HEAP_ERROR_NOT_INITIALIZED 5U
#define GHOST_HEAP_ERROR_ARENA_LIMIT 6U
#define GHOST_HEAP_ERROR_CORRUPTION 7U

#define GHOST_HEAP_ARENA_SIZE_BYTES 0x100000ULL
#define GHOST_HEAP_MAX_ARENAS 64U
#define GHOST_HEAP_MAX_ALLOCATION_SIZE (GHOST_HEAP_ARENA_SIZE_BYTES - 16ULL)

typedef struct {
    UINT64 total_bytes;
    UINT64 allocated_bytes;
    UINT64 free_bytes;
    UINT32 arena_count;
    UINT32 allocation_count;
} GhostHeapStats_t;

/* Initialize after PMM and the kernel direct map are ready. */
UINT32 ghost_heap_initialize(VOID);
/* Successful allocations are 16-byte aligned; free only the returned pointer. */
UINT32 ghost_heap_allocate(UINTN size_bytes, VOID **allocation_out);
UINT32 ghost_heap_free(VOID *allocation);
UINT32 ghost_heap_get_stats(GhostHeapStats_t *stats_out);
UINT32 ghost_heap_self_test(VOID);
