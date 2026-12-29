#include "ghost_kernel_iommu_internal.h"
#include "ghost_kernel_console.h"
#include "ghost_pmm.h"

#define GHOST_AMDVI_PAGE_SIZE 4096ULL
#define GHOST_AMDVI_PAGE_MASK 0x000FFFFFFFFFF000ULL
#define GHOST_AMDVI_DTE_COUNT 65536U
#define GHOST_AMDVI_DTE_BYTES (GHOST_AMDVI_DTE_COUNT * 32ULL)
#define GHOST_AMDVI_RING_BYTES 8192ULL
#define GHOST_AMDVI_RING_MASK (GHOST_AMDVI_RING_BYTES - 1ULL)
#define GHOST_AMDVI_UNIT_LIMIT GHOST_ACPI_MAX_IOMMU_UNITS
#define GHOST_AMDVI_DEVICE_LIMIT 128U
#define GHOST_AMDVI_MAX_MAP_PAGES 65536ULL
#define GHOST_AMDVI_POLL_LIMIT 1000000U
#define GHOST_AMDVI_REGISTER_VIRTUAL_BASE 0xFFFF910000000000ULL
#define GHOST_AMDVI_REGISTER_UNIT_STRIDE 0x10000ULL
#define GHOST_AMDVI_REGISTER_BYTES 0x3000ULL

#define GHOST_AMDVI_REG_DEVICE_TABLE 0x0000U
#define GHOST_AMDVI_REG_COMMAND_BASE 0x0008U
#define GHOST_AMDVI_REG_EVENT_BASE 0x0010U
#define GHOST_AMDVI_REG_CONTROL 0x0018U
#define GHOST_AMDVI_REG_EXT_FEATURES 0x0030U
#define GHOST_AMDVI_REG_COMMAND_HEAD 0x2000U
#define GHOST_AMDVI_REG_COMMAND_TAIL 0x2008U
#define GHOST_AMDVI_REG_EVENT_HEAD 0x2010U
#define GHOST_AMDVI_REG_EVENT_TAIL 0x2018U
#define GHOST_AMDVI_REG_STATUS 0x2020U

#define GHOST_AMDVI_CONTROL_ENABLE (1ULL << 0U)
#define GHOST_AMDVI_CONTROL_EVENT_LOG (1ULL << 2U)
#define GHOST_AMDVI_CONTROL_COHERENT (1ULL << 10U)
#define GHOST_AMDVI_CONTROL_COMMAND (1ULL << 12U)
#define GHOST_AMDVI_STATUS_EVENT_OVERFLOW (1ULL << 0U)
#define GHOST_AMDVI_STATUS_EVENT_RUN (1ULL << 3U)
#define GHOST_AMDVI_STATUS_COMMAND_RUN (1ULL << 4U)

#define GHOST_AMDVI_COMMAND_COMPLETION_WAIT 0x01U
#define GHOST_AMDVI_COMMAND_INVALIDATE_DTE 0x02U
#define GHOST_AMDVI_COMMAND_INVALIDATE_PAGES 0x03U
#define GHOST_AMDVI_COMMAND_INVALIDATE_ALL 0x08U
#define GHOST_AMDVI_COMPLETION_STORE 0x01U
#define GHOST_AMDVI_INVALIDATE_PDE 0x02U

#define GHOST_AMDVI_PTE_PRESENT 0x01ULL
#define GHOST_AMDVI_PTE_NEXT_LEVEL_MASK (0x7ULL << 9U)
#define GHOST_AMDVI_PTE_READ (1ULL << 61U)
#define GHOST_AMDVI_PTE_WRITE (1ULL << 62U)
#define GHOST_AMDVI_DTE_VALID (1ULL << 0U)
#define GHOST_AMDVI_DTE_TRANSLATION_VALID (1ULL << 1U)
#define GHOST_AMDVI_DTE_MODE_4_LEVEL (4ULL << 9U)
#define GHOST_AMDVI_DTE_READ (1ULL << 61U)
#define GHOST_AMDVI_DTE_WRITE (1ULL << 62U)
#define GHOST_AMDVI_IVINFO_DMA_REMAP (1U << 1U)
#define GHOST_AMDVI_IVINFO_EFR_SUPPORTED (1U << 0U)
#define GHOST_AMDVI_EFR_HOST_TRANSLATION_DISABLE (1U << 0U)
#define GHOST_AMDVI_SUPPORTED_IVHD_FLAGS 0xD1U

typedef struct {
    UINT32 words[4];
} GhostAmdviCommand_t;

typedef struct {
    UINT16 segment;
    UINT16 device_id;
    UINT16 domain_id;
    UINT8 unit_index;
    UINT8 published;
    UINT64 root_physical;
    UINT64 mapped_pages;
} GhostAmdviDeviceContext_t;

typedef struct {
    UINT8 includes_all;
    UINT32 device_entry_count;
    GhostAcpiIvrsDeviceEntry_t device_entries[GHOST_ACPI_MAX_IVRS_DEVICE_ENTRIES];
} GhostAmdviCoverage_t;

typedef struct {
    UINT16 segment;
    UINT8 active;
    UINT64 register_physical;
    UINT64 register_virtual;
    UINT64 device_table_physical;
    UINT64 *device_table;
    UINT64 command_physical;
    GhostAmdviCommand_t *command_ring;
    UINT64 event_physical;
    UINT64 semaphore_physical;
    volatile UINT64 *semaphore;
    volatile UINT8 poisoned;
    UINT32 command_tail;
    UINT64 completion_sequence;
    GhostAmdviCoverage_t coverage;
} GhostAmdviUnitState_t;

static GhostVmmContext_t s_vmm_context;
static GhostAmdviUnitState_t s_units[GHOST_AMDVI_UNIT_LIMIT];
static GhostAmdviDeviceContext_t s_devices[GHOST_AMDVI_DEVICE_LIMIT];
static UINT32 s_device_count;
static UINT16 s_next_domain_id;
static UINT64 s_address_limit;
static UINT8 s_initialized;
static UINT8 s_poisoned;
static UINT32 s_lock;
static UINT32 s_unit_count;

static VOID amdvi_lock(VOID)
{
    while (__atomic_exchange_n(&s_lock, 1U, __ATOMIC_ACQUIRE) != 0U) {
        __asm__ volatile("pause" : : : "memory");
    }
}

static VOID amdvi_unlock(VOID)
{
    __atomic_store_n(&s_lock, 0U, __ATOMIC_RELEASE);
}

static UINT64 amdvi_read_register64(const GhostAmdviUnitState_t *unit, UINT32 offset)
{
    return *(volatile UINT64 *)(UINTN)(unit->register_virtual + (UINT64)offset);
}

static VOID amdvi_write_register64(
    const GhostAmdviUnitState_t *unit,
    UINT32 offset,
    UINT64 value)
{
    __asm__ volatile("mfence" : : : "memory");
    *(volatile UINT64 *)(UINTN)(unit->register_virtual + (UINT64)offset) = value;
    __asm__ volatile("mfence" : : : "memory");
}

static VOID amdvi_write_register32(
    const GhostAmdviUnitState_t *unit,
    UINT32 offset,
    UINT32 value)
{
    __asm__ volatile("mfence" : : : "memory");
    *(volatile UINT32 *)(UINTN)(unit->register_virtual + (UINT64)offset) = value;
    __asm__ volatile("mfence" : : : "memory");
}

static UINT8 amdvi_wait_register_mask(
    const GhostAmdviUnitState_t *unit,
    UINT32 offset,
    UINT64 mask,
    UINT8 set)
{
    UINT32 poll;

    for (poll = 0U; poll < GHOST_AMDVI_POLL_LIMIT; ++poll) {
        UINT8 is_set;

        is_set = ((amdvi_read_register64(unit, offset) & mask) != 0ULL) ? 1U : 0U;

        if (is_set == set) {
            return 1U;
        }

        __asm__ volatile("pause" : : : "memory");
    }

    return 0U;
}

static VOID amdvi_zero_memory(VOID *memory, UINT64 byte_count)
{
    UINT8 *bytes;
    UINT64 index;

    bytes = (UINT8 *)memory;

    for (index = 0ULL; index < byte_count; ++index) {
        bytes[index] = 0U;
    }
}

static UINT32 amdvi_allocate_region(
    UINT32 page_order,
    UINT64 address_limit,
    UINT64 *physical_out,
    VOID **virtual_out)
{
    UINT64 page_count;
    UINT64 byte_count;
    UINT64 physical;
    UINT64 virtual_address;

    if (page_order >= 20U || physical_out == (VOID *)0 || virtual_out == (VOID *)0) {
        return GHOST_IOMMU_ERROR_INVALID;
    }

    page_count = 1ULL << page_order;
    byte_count = page_count * GHOST_AMDVI_PAGE_SIZE;
    physical = ghost_pmm_alloc_contiguous_pages(page_order);

    if (physical == 0ULL) {
        return GHOST_IOMMU_ERROR_NO_MEMORY;
    }

    if ((physical & (byte_count - 1ULL)) != 0ULL ||
        physical >= address_limit || byte_count > address_limit - physical ||
        physical > s_vmm_context.ram_address_limit ||
        byte_count - 1ULL > s_vmm_context.ram_address_limit - physical ||
        physical > (~0ULL - s_vmm_context.direct_map_base)) {
        (void)ghost_pmm_free_contiguous_pages(physical, page_order);
        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    virtual_address = ghost_vmm_physical_to_direct(&s_vmm_context, physical);

    if (virtual_address == 0ULL || byte_count - 1ULL > (~0ULL - virtual_address)) {
        (void)ghost_pmm_free_contiguous_pages(physical, page_order);
        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    amdvi_zero_memory((VOID *)(UINTN)virtual_address, byte_count);
    *physical_out = physical;
    *virtual_out = (VOID *)(UINTN)virtual_address;
    return GHOST_IOMMU_SUCCESS;
}

static UINT64 *amdvi_table_from_physical(UINT64 physical)
{
    UINT64 virtual_address;

    if ((physical & (GHOST_AMDVI_PAGE_SIZE - 1ULL)) != 0ULL ||
        (physical & ~GHOST_AMDVI_PAGE_MASK) != 0ULL) {
        return (UINT64 *)0;
    }

    virtual_address = ghost_vmm_physical_to_direct(&s_vmm_context, physical);
    return (virtual_address == 0ULL) ? (UINT64 *)0 : (UINT64 *)(UINTN)virtual_address;
}

static UINT32 amdvi_allocate_page(UINT64 *physical_out, UINT64 **virtual_out)
{
    VOID *virtual_address;
    UINT32 status;

    status = amdvi_allocate_region(
        0U,
        s_vmm_context.physical_address_limit,
        physical_out,
        &virtual_address);

    if (status == GHOST_IOMMU_SUCCESS) {
        *virtual_out = (UINT64 *)virtual_address;
    }

    return status;
}

static UINT8 amdvi_memory_encryption_enabled(VOID)
{
    UINT32 eax;
    UINT32 ebx;
    UINT32 ecx;
    UINT32 edx;
    UINT64 syscfg;

    eax = 0x80000000U;
    ecx = 0U;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));

    if (eax < 0x8000001FU) {
        return 0U;
    }

    eax = 0x8000001FU;
    ecx = 0U;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));

    if ((eax & 1U) == 0U) {
        return 0U;
    }

    eax = 0U;
    edx = 0U;
    ecx = 0xC0010010U;
    __asm__ volatile("rdmsr" : "+a"(eax), "+d"(edx) : "c"(ecx));
    syscfg = ((UINT64)edx << 32U) | (UINT64)eax;
    return ((syscfg & (1ULL << 23U)) != 0ULL) ? 1U : 0U;
}

static UINT16 amdvi_device_id(const GhostIommuDevice_t *device)
{
    return (UINT16)(((UINT16)device->bus << 8U) |
                    ((UINT16)device->device << 3U) |
                    (UINT16)device->function);
}

static UINT8 amdvi_unit_covers(const GhostAmdviCoverage_t *coverage, UINT16 device_id)
{
    UINT32 index;

    if (coverage->includes_all != 0U) {
        return 1U;
    }

    for (index = 0U; index < coverage->device_entry_count; ++index) {
        if (coverage->device_entries[index].type == 2U &&
            coverage->device_entries[index].device_id == device_id) {
            return 1U;
        }
    }

    return 0U;
}

static UINT32 amdvi_find_unit(
    const GhostIommuDevice_t *device,
    UINT16 device_id,
    UINT32 *unit_index_out)
{
    UINT32 unit_index;
    UINT32 match_count;
    UINT32 match_index;

    match_count = 0U;
    match_index = 0U;

    for (unit_index = 0U; unit_index < GHOST_AMDVI_UNIT_LIMIT; ++unit_index) {
        if (s_units[unit_index].active != 0U &&
            s_units[unit_index].segment == device->segment &&
            amdvi_unit_covers(&s_units[unit_index].coverage, device_id) != 0U) {
            ++match_count;
            match_index = unit_index;
        }
    }

    if (match_count == 0U) {
        return GHOST_IOMMU_ERROR_NOT_FOUND;
    }

    if (match_count != 1U) {
        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    *unit_index_out = match_index;
    return GHOST_IOMMU_SUCCESS;
}

static INT64 amdvi_find_device(UINT16 segment, UINT16 device_id)
{
    UINT32 index;

    for (index = 0U; index < s_device_count; ++index) {
        if (s_devices[index].segment == segment &&
            s_devices[index].device_id == device_id) {
            return (INT64)index;
        }
    }

    return -1;
}

static UINT32 amdvi_reserve_device(
    UINT16 segment,
    UINT16 device_id,
    UINT8 unit_index,
    UINT32 *slot_out)
{
    UINT64 root_physical;
    UINT64 *root;
    UINT32 status;

    if (s_device_count >= GHOST_AMDVI_DEVICE_LIMIT || s_next_domain_id == 0U) {
        return GHOST_IOMMU_ERROR_NO_MEMORY;
    }

    status = amdvi_allocate_page(&root_physical, &root);

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    (void)root;
    *slot_out = s_device_count++;
    s_devices[*slot_out].segment = segment;
    s_devices[*slot_out].device_id = device_id;
    s_devices[*slot_out].domain_id = s_next_domain_id++;
    s_devices[*slot_out].unit_index = unit_index;
    s_devices[*slot_out].published = 0U;
    s_devices[*slot_out].root_physical = root_physical;
    s_devices[*slot_out].mapped_pages = 0ULL;
    return GHOST_IOMMU_SUCCESS;
}

static UINT32 amdvi_get_leaf_entry(
    UINT64 root_physical,
    UINT64 iova,
    UINT8 create,
    UINT64 **entry_out)
{
    UINT64 *table;
    UINT64 *entry;
    UINT64 child_physical;
    UINT64 *child_table;
    UINT32 level;
    UINT32 index;
    UINT32 status;

    table = amdvi_table_from_physical(root_physical);

    if (table == (UINT64 *)0) {
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    for (level = 4U; level > 1U; --level) {
        index = (UINT32)((iova >> (12U + (level - 1U) * 9U)) & 0x1FFULL);
        entry = &table[index];

        if ((*entry & GHOST_AMDVI_PTE_PRESENT) == 0ULL) {
            if (create == 0U) {
                return GHOST_IOMMU_ERROR_NOT_FOUND;
            }

            status = amdvi_allocate_page(&child_physical, &child_table);

            if (status != GHOST_IOMMU_SUCCESS) {
                return status;
            }

            *entry = child_physical |
                     GHOST_AMDVI_PTE_PRESENT |
                     ((UINT64)(level - 1U) << 9U) |
                     GHOST_AMDVI_PTE_READ |
                     GHOST_AMDVI_PTE_WRITE;
            table = child_table;
        }
        else {
            if ((*entry & GHOST_AMDVI_PTE_NEXT_LEVEL_MASK) !=
                    ((UINT64)(level - 1U) << 9U) ||
                (*entry & (GHOST_AMDVI_PTE_PRESENT | GHOST_AMDVI_PTE_READ |
                           GHOST_AMDVI_PTE_WRITE)) !=
                    (GHOST_AMDVI_PTE_PRESENT | GHOST_AMDVI_PTE_READ |
                     GHOST_AMDVI_PTE_WRITE)) {
                return GHOST_IOMMU_ERROR_UNSUPPORTED;
            }

            table = amdvi_table_from_physical(*entry & GHOST_AMDVI_PAGE_MASK);

            if (table == (UINT64 *)0) {
                return GHOST_IOMMU_ERROR_HARDWARE;
            }
        }
    }

    index = (UINT32)((iova >> 12U) & 0x1FFULL);
    *entry_out = &table[index];
    return GHOST_IOMMU_SUCCESS;
}

static VOID amdvi_set_command_type(GhostAmdviCommand_t *command, UINT32 type)
{
    command->words[1] |= type << 28U;
}

static VOID amdvi_build_invalidate_dte(
    GhostAmdviCommand_t *command,
    UINT16 device_id)
{
    command->words[0] = (UINT32)device_id;
    command->words[1] = 0U;
    command->words[2] = 0U;
    command->words[3] = 0U;
    amdvi_set_command_type(command, GHOST_AMDVI_COMMAND_INVALIDATE_DTE);
}

static VOID amdvi_build_invalidate_pages(
    GhostAmdviCommand_t *command,
    UINT16 domain_id,
    UINT64 address)
{
    command->words[0] = 0U;
    command->words[1] = (UINT32)domain_id;
    command->words[2] = (UINT32)(address & 0xFFFFFFFFULL) | GHOST_AMDVI_INVALIDATE_PDE;
    command->words[3] = (UINT32)(address >> 32U);
    amdvi_set_command_type(command, GHOST_AMDVI_COMMAND_INVALIDATE_PAGES);
}

static VOID amdvi_build_invalidate_all(GhostAmdviCommand_t *command)
{
    command->words[0] = 0U;
    command->words[1] = 0U;
    command->words[2] = 0U;
    command->words[3] = 0U;
    amdvi_set_command_type(command, GHOST_AMDVI_COMMAND_INVALIDATE_ALL);
}

static VOID amdvi_build_completion_wait(
    GhostAmdviCommand_t *command,
    const GhostAmdviUnitState_t *unit,
    UINT64 sequence)
{
    command->words[0] = (UINT32)unit->semaphore_physical | GHOST_AMDVI_COMPLETION_STORE;
    command->words[1] = (UINT32)(unit->semaphore_physical >> 32U);
    command->words[2] = (UINT32)sequence;
    command->words[3] = (UINT32)(sequence >> 32U);
    amdvi_set_command_type(command, GHOST_AMDVI_COMMAND_COMPLETION_WAIT);
}

static UINT32 amdvi_queue_command(
    GhostAmdviUnitState_t *unit,
    const GhostAmdviCommand_t *command)
{
    UINT32 poll;
    UINT32 next_tail;
    UINT32 head;

    next_tail = (unit->command_tail + (UINT32)sizeof(*command)) &
                (UINT32)GHOST_AMDVI_RING_MASK;

    for (poll = 0U; poll < GHOST_AMDVI_POLL_LIMIT; ++poll) {
        head = amdvi_read_register64(unit, GHOST_AMDVI_REG_COMMAND_HEAD) &
               (UINT32)GHOST_AMDVI_RING_MASK;

        if (next_tail != head) {
            break;
        }

        __asm__ volatile("pause" : : : "memory");
    }

    if (poll == GHOST_AMDVI_POLL_LIMIT) {
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    unit->command_ring[unit->command_tail / sizeof(*command)] = *command;
    __asm__ volatile("mfence" : : : "memory");
    unit->command_tail = next_tail;
    amdvi_write_register32(unit, GHOST_AMDVI_REG_COMMAND_TAIL, next_tail);
    return GHOST_IOMMU_SUCCESS;
}

static UINT32 amdvi_completion_wait(GhostAmdviUnitState_t *unit)
{
    GhostAmdviCommand_t command;
    UINT64 sequence;
    UINT32 poll;
    UINT32 status;

    ++unit->completion_sequence;
    sequence = unit->completion_sequence;
    amdvi_build_completion_wait(&command, unit, sequence);
    status = amdvi_queue_command(unit, &command);

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    for (poll = 0U; poll < GHOST_AMDVI_POLL_LIMIT; ++poll) {
        if (*unit->semaphore >= sequence) {
            status = (UINT32)amdvi_read_register64(unit, GHOST_AMDVI_REG_STATUS);

            if ((status & GHOST_AMDVI_STATUS_EVENT_OVERFLOW) != 0U) {
                return GHOST_IOMMU_ERROR_HARDWARE;
            }

            return GHOST_IOMMU_SUCCESS;
        }

        __asm__ volatile("pause" : : : "memory");
    }

    return GHOST_IOMMU_ERROR_HARDWARE;
}

static UINT32 amdvi_invalidate_dte(
    GhostAmdviUnitState_t *unit,
    UINT16 device_id)
{
    GhostAmdviCommand_t command;
    UINT32 status;

    amdvi_build_invalidate_dte(&command, device_id);
    status = amdvi_queue_command(unit, &command);

    return (status == GHOST_IOMMU_SUCCESS) ? amdvi_completion_wait(unit) : status;
}

static UINT32 amdvi_invalidate_range(
    GhostAmdviUnitState_t *unit,
    UINT16 domain_id,
    UINT64 physical_address,
    UINT64 page_count)
{
    GhostAmdviCommand_t command;
    UINT64 current;
    UINT32 status;

    for (current = physical_address;
         current < physical_address + page_count * GHOST_AMDVI_PAGE_SIZE;
         current += GHOST_AMDVI_PAGE_SIZE) {
        amdvi_build_invalidate_pages(&command, domain_id, current);
        status = amdvi_queue_command(unit, &command);

        if (status != GHOST_IOMMU_SUCCESS) {
            return status;
        }
    }

    return amdvi_completion_wait(unit);
}

static UINT32 amdvi_check_event_status(const GhostAmdviUnitState_t *unit)
{
    UINT64 status;
    UINT64 event_head;
    UINT64 event_tail;

    status = amdvi_read_register64(unit, GHOST_AMDVI_REG_STATUS);
    event_head = amdvi_read_register64(unit, GHOST_AMDVI_REG_EVENT_HEAD) &
                 (UINT32)GHOST_AMDVI_RING_MASK;
    event_tail = amdvi_read_register64(unit, GHOST_AMDVI_REG_EVENT_TAIL) &
                 (UINT32)GHOST_AMDVI_RING_MASK;

    return ((status & GHOST_AMDVI_STATUS_EVENT_OVERFLOW) != 0ULL ||
            event_head != event_tail)
        ? GHOST_IOMMU_ERROR_HARDWARE
        : GHOST_IOMMU_SUCCESS;
}

static UINT8 amdvi_same_coverage(
    const GhostAcpiIvrsUnit_t *left,
    const GhostAcpiIvrsUnit_t *right)
{
    UINT32 index;

    if (left->includes_all_devices != right->includes_all_devices ||
        left->device_entry_count != right->device_entry_count) {
        return 0U;
    }

    for (index = 0U; index < left->device_entry_count; ++index) {
        const GhostAcpiIvrsDeviceEntry_t *left_entry;
        const GhostAcpiIvrsDeviceEntry_t *right_entry;

        left_entry = &left->device_entries[index];
        right_entry = &right->device_entries[index];

        if (left_entry->type != right_entry->type ||
            left_entry->device_id != right_entry->device_id ||
            left_entry->used_device_id != right_entry->used_device_id ||
            left_entry->extended_data != right_entry->extended_data ||
            left_entry->data_setting != right_entry->data_setting ||
            left_entry->handle != right_entry->handle ||
            left_entry->variety != right_entry->variety) {
            return 0U;
        }
    }

    return 1U;
}

static UINT8 amdvi_are_descriptor_pair(
    const GhostAcpiIvrsUnit_t *left,
    const GhostAcpiIvrsUnit_t *right)
{
    return (left->type != right->type &&
            (left->type == 0x10U || left->type == 0x11U) &&
            (right->type == 0x10U || right->type == 0x11U) &&
            left->register_base == right->register_base &&
            left->segment_group == right->segment_group &&
            left->iommu_device_id == right->iommu_device_id &&
            left->capability_offset == right->capability_offset &&
            left->info == right->info &&
            amdvi_same_coverage(left, right) != 0U)
        ? 1U
        : 0U;
}

static UINT32 amdvi_validate_table(
    const GhostAcpiIvrsInfo_t *ivrs,
    UINT8 *logical_unit_indexes,
    UINT32 *logical_unit_count_out)
{
    const GhostAcpiIvrsUnit_t *unit;
    const GhostAcpiIvrsDeviceEntry_t *entry;
    UINT32 index;
    UINT32 entry_index;
    UINT32 other_index;
    UINT32 other_entry_index;
    UINT32 logical_index;
    UINT8 has_all_entry;
    UINT32 supported_info_mask;

    supported_info_mask = (0x7FU << 15U) | (0x7FU << 8U) | (0x3U << 5U) | 0x03U;
    if (ivrs->unit_count == 0U || ivrs->unit_count > GHOST_AMDVI_UNIT_LIMIT ||
        (ivrs->info & ~supported_info_mask) != 0U) {
        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    if ((((ivrs->info >> 15U) & 0x7FU) != 0U &&
         ((ivrs->info >> 15U) & 0x7FU) < 48U) ||
        ((ivrs->info >> 8U) & 0x7FU) < 32U ||
        ((ivrs->info >> 8U) & 0x7FU) > 52U) {
        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    for (index = 0U; index < ivrs->unit_count; ++index) {
        unit = &ivrs->units[index];

        if ((unit->type != 0x10U && unit->type != 0x11U) ||
            unit->device_entry_count > GHOST_ACPI_MAX_IVRS_DEVICE_ENTRIES ||
            unit->register_base == 0ULL ||
            (unit->register_base & (GHOST_AMDVI_PAGE_SIZE - 1ULL)) != 0ULL ||
            (unit->flags & ~GHOST_AMDVI_SUPPORTED_IVHD_FLAGS) != 0U ||
            (unit->type == 0x11U &&
             (((ivrs->info & GHOST_AMDVI_IVINFO_EFR_SUPPORTED) == 0U) ||
              (unit->attributes & GHOST_AMDVI_EFR_HOST_TRANSLATION_DISABLE) != 0U ||
              (unit->attributes & ~GHOST_AMDVI_EFR_HOST_TRANSLATION_DISABLE) != 0U))) {
            return GHOST_IOMMU_ERROR_UNSUPPORTED;
        }

        for (entry_index = 0U; entry_index < unit->device_entry_count; ++entry_index) {
            entry = &unit->device_entries[entry_index];

            if ((entry->type != 1U && entry->type != 2U) ||
                entry->data_setting != 0U || entry->extended_data != 0U ||
                entry->used_device_id != 0U || entry->handle != 0U ||
                entry->variety != 0U) {
                return GHOST_IOMMU_ERROR_UNSUPPORTED;
            }

            if (entry->type == 2U) {
                for (other_entry_index = 0U;
                     other_entry_index < entry_index;
                     ++other_entry_index) {
                    if (unit->device_entries[other_entry_index].type == 2U &&
                        unit->device_entries[other_entry_index].device_id == entry->device_id) {
                        return GHOST_IOMMU_ERROR_UNSUPPORTED;
                    }
                }
            }
        }

        has_all_entry = 0U;

        for (entry_index = 0U; entry_index < unit->device_entry_count; ++entry_index) {
            if (unit->device_entries[entry_index].type == 1U) {
                if (has_all_entry != 0U) {
                    return GHOST_IOMMU_ERROR_UNSUPPORTED;
                }

                has_all_entry = 1U;
            }
        }

        if (unit->includes_all_devices != has_all_entry) {
            return GHOST_IOMMU_ERROR_INVALID;
        }
    }

    logical_index = 0U;
    for (index = 0U; index < ivrs->unit_count; ++index) {
        UINT8 is_duplicate;

        is_duplicate = 0U;

        for (other_index = 0U; other_index < index; ++other_index) {
            const GhostAcpiIvrsUnit_t *previous;

            previous = &ivrs->units[other_index];

            if (previous->register_base != ivrs->units[index].register_base) {
                continue;
            }

            if (amdvi_are_descriptor_pair(previous, &ivrs->units[index]) == 0U) {
                return GHOST_IOMMU_ERROR_UNSUPPORTED;
            }

            is_duplicate = 1U;
            if (ivrs->units[index].type == 0x11U) {
                logical_unit_indexes[logical_index - 1U] = (UINT8)index;
            }

            break;
        }

        if (is_duplicate == 0U) {
            logical_unit_indexes[logical_index++] = (UINT8)index;
        }
    }

    if (logical_index == 0U) {
        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    if ((ivrs->info & GHOST_AMDVI_IVINFO_DMA_REMAP) == 0U) {
        for (index = 0U; index < logical_index; ++index) {
            unit = &ivrs->units[logical_unit_indexes[index]];

            if (unit->type != 0x11U ||
                (ivrs->info & GHOST_AMDVI_IVINFO_EFR_SUPPORTED) == 0U ||
                unit->attributes != 0U) {
                return GHOST_IOMMU_ERROR_UNSUPPORTED;
            }
        }
    }

    for (index = 0U; index < ivrs->unit_count; ++index) {
        unit = &ivrs->units[index];

        for (other_index = index + 1U; other_index < ivrs->unit_count; ++other_index) {
            const GhostAcpiIvrsUnit_t *other;

            if (ivrs->units[index].register_base == ivrs->units[other_index].register_base) {
                continue;
            }

            other = &ivrs->units[other_index];

            if (unit->segment_group != other->segment_group) {
                continue;
            }

            if (unit->includes_all_devices != 0U || other->includes_all_devices != 0U) {
                return GHOST_IOMMU_ERROR_UNSUPPORTED;
            }

            for (entry_index = 0U; entry_index < unit->device_entry_count; ++entry_index) {
                if (unit->device_entries[entry_index].type != 2U) {
                    continue;
                }

                for (other_entry_index = 0U;
                     other_entry_index < other->device_entry_count;
                     ++other_entry_index) {
                    if (other->device_entries[other_entry_index].type == 2U &&
                        other->device_entries[other_entry_index].device_id ==
                            unit->device_entries[entry_index].device_id) {
                        return GHOST_IOMMU_ERROR_UNSUPPORTED;
                    }
                }
            }
        }
    }

    *logical_unit_count_out = logical_index;
    return GHOST_IOMMU_SUCCESS;
}

static UINT32 amdvi_map_registers(
    const GhostAcpiIvrsUnit_t *ivhd,
    UINT32 unit_index,
    const GhostVmmContext_t *vmm_context)
{
    UINT64 virtual_base;
    UINT64 page_offset;
    UINT32 page_index;
    UINT32 entry_index;
    UINT32 status;

    if (ivhd->register_base >= vmm_context->physical_address_limit ||
        GHOST_AMDVI_REGISTER_BYTES >
            vmm_context->physical_address_limit - ivhd->register_base) {
        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    virtual_base = GHOST_AMDVI_REGISTER_VIRTUAL_BASE +
                   (UINT64)unit_index * GHOST_AMDVI_REGISTER_UNIT_STRIDE;

    for (page_index = 0U; page_index < (UINT32)(GHOST_AMDVI_REGISTER_BYTES / GHOST_AMDVI_PAGE_SIZE);
         ++page_index) {
        page_offset = (UINT64)page_index * GHOST_AMDVI_PAGE_SIZE;
        status = ghost_vmm_map_page(
            vmm_context,
            virtual_base + page_offset,
            ivhd->register_base + page_offset,
            GHOST_VMM_FLAG_PRESENT |
                GHOST_VMM_FLAG_WRITABLE |
                GHOST_VMM_FLAG_WRITE_THROUGH |
                GHOST_VMM_FLAG_CACHE_DISABLE |
                GHOST_VMM_FLAG_NO_EXECUTE);

        if (status != GHOST_VMM_SUCCESS) {
            ghost_kernel_console_write_ascii("kernel_amdvi mmio_map_failed physical=");
            ghost_kernel_console_write_u64_hex(ivhd->register_base + page_offset);
            ghost_kernel_console_write_ascii(" virtual=");
            ghost_kernel_console_write_u64_hex(virtual_base + page_offset);
            ghost_kernel_console_write_ascii(" status=");
            ghost_kernel_console_write_u64_decimal(status);
            ghost_kernel_console_write_ascii("\r\n");
            return GHOST_IOMMU_ERROR_HARDWARE;
        }
    }

    s_units[unit_index].register_physical = ivhd->register_base;
    s_units[unit_index].register_virtual = virtual_base;
    s_units[unit_index].segment = ivhd->segment_group;
    s_units[unit_index].coverage.includes_all = ivhd->includes_all_devices;
    s_units[unit_index].coverage.device_entry_count = ivhd->device_entry_count;

    for (entry_index = 0U; entry_index < ivhd->device_entry_count; ++entry_index) {
        s_units[unit_index].coverage.device_entries[entry_index].extended_data =
            ivhd->device_entries[entry_index].extended_data;
        s_units[unit_index].coverage.device_entries[entry_index].device_id =
            ivhd->device_entries[entry_index].device_id;
        s_units[unit_index].coverage.device_entries[entry_index].used_device_id =
            ivhd->device_entries[entry_index].used_device_id;
        s_units[unit_index].coverage.device_entries[entry_index].type =
            ivhd->device_entries[entry_index].type;
        s_units[unit_index].coverage.device_entries[entry_index].data_setting =
            ivhd->device_entries[entry_index].data_setting;
        s_units[unit_index].coverage.device_entries[entry_index].handle =
            ivhd->device_entries[entry_index].handle;
        s_units[unit_index].coverage.device_entries[entry_index].variety =
            ivhd->device_entries[entry_index].variety;
    }

    return GHOST_IOMMU_SUCCESS;
}

static UINT32 amdvi_check_hardware(
    const GhostAcpiIvrsUnit_t *ivhd,
    const GhostAmdviUnitState_t *unit)
{
    UINT64 device_table_base;
    UINT64 control;
    UINT64 status;
    UINT64 command_head;
    UINT64 command_tail;
    UINT64 event_head;
    UINT64 event_tail;
    UINT64 features;

    device_table_base = amdvi_read_register64(unit, GHOST_AMDVI_REG_DEVICE_TABLE);
    control = amdvi_read_register64(unit, GHOST_AMDVI_REG_CONTROL);
    status = amdvi_read_register64(unit, GHOST_AMDVI_REG_STATUS);
    command_head = amdvi_read_register64(unit, GHOST_AMDVI_REG_COMMAND_HEAD);
    command_tail = amdvi_read_register64(unit, GHOST_AMDVI_REG_COMMAND_TAIL);
    event_head = amdvi_read_register64(unit, GHOST_AMDVI_REG_EVENT_HEAD);
    event_tail = amdvi_read_register64(unit, GHOST_AMDVI_REG_EVENT_TAIL);
    features = amdvi_read_register64(unit, GHOST_AMDVI_REG_EXT_FEATURES);

    if (device_table_base != 0ULL ||
        control != 0ULL ||
        status != 0ULL ||
        (command_head & (UINT32)GHOST_AMDVI_RING_MASK) != 0ULL ||
        (command_tail & (UINT32)GHOST_AMDVI_RING_MASK) != 0ULL ||
        (event_head & (UINT32)GHOST_AMDVI_RING_MASK) != 0ULL ||
        (event_tail & (UINT32)GHOST_AMDVI_RING_MASK) != 0ULL ||
        features == ~0ULL) {
        ghost_kernel_console_write_ascii("kernel_amdvi unsupported hw_state devtab=");
        ghost_kernel_console_write_u64_hex(device_table_base);
        ghost_kernel_console_write_ascii(" control=");
        ghost_kernel_console_write_u64_hex(control);
        ghost_kernel_console_write_ascii(" status=");
        ghost_kernel_console_write_u64_hex(status);
        ghost_kernel_console_write_ascii(" cmd_head=");
        ghost_kernel_console_write_u64_hex(command_head);
        ghost_kernel_console_write_ascii(" cmd_tail=");
        ghost_kernel_console_write_u64_hex(command_tail);
        ghost_kernel_console_write_ascii(" event_head=");
        ghost_kernel_console_write_u64_hex(event_head);
        ghost_kernel_console_write_ascii(" event_tail=");
        ghost_kernel_console_write_u64_hex(event_tail);
        ghost_kernel_console_write_ascii(" efr=");
        ghost_kernel_console_write_u64_hex(features);
        ghost_kernel_console_write_ascii("\r\n");
        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    if (ivhd->type == 0x11U && features != ivhd->extended_feature_image) {
        ghost_kernel_console_write_ascii("kernel_amdvi efr_mismatch mmio=");
        ghost_kernel_console_write_u64_hex(features);
        ghost_kernel_console_write_ascii(" ivrs=");
        ghost_kernel_console_write_u64_hex(ivhd->extended_feature_image);
        ghost_kernel_console_write_ascii("\r\n");
        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    return GHOST_IOMMU_SUCCESS;
}

static VOID amdvi_free_region(UINT64 physical, UINT32 page_order)
{
    if (physical != 0ULL) {
        (void)ghost_pmm_free_contiguous_pages(physical, page_order);
    }
}

static VOID amdvi_release_prepared_units(UINT32 unit_count)
{
    UINT32 index;

    for (index = 0U; index < unit_count; ++index) {
        amdvi_free_region(s_units[index].device_table_physical, 9U);
        amdvi_free_region(s_units[index].command_physical, 1U);
        amdvi_free_region(s_units[index].event_physical, 1U);
        amdvi_free_region(s_units[index].semaphore_physical, 0U);
        s_units[index].device_table_physical = 0ULL;
        s_units[index].device_table = (UINT64 *)0;
        s_units[index].command_physical = 0ULL;
        s_units[index].command_ring = (GhostAmdviCommand_t *)0;
        s_units[index].event_physical = 0ULL;
        s_units[index].semaphore_physical = 0ULL;
        s_units[index].semaphore = (volatile UINT64 *)0;
    }
}

static UINT32 amdvi_prepare_unit(
    GhostAmdviUnitState_t *unit,
    UINT64 address_limit)
{
    VOID *virtual_address;
    UINT32 status;

    status = amdvi_allocate_region(
        9U,
        address_limit,
        &unit->device_table_physical,
        &virtual_address);

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    unit->device_table = (UINT64 *)virtual_address;
    status = amdvi_allocate_region(
        1U,
        address_limit,
        &unit->command_physical,
        &virtual_address);

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    unit->command_ring = (GhostAmdviCommand_t *)virtual_address;
    status = amdvi_allocate_region(
        1U,
        address_limit,
        &unit->event_physical,
        &virtual_address);

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    status = amdvi_allocate_region(
        0U,
        address_limit,
        &unit->semaphore_physical,
        &virtual_address);

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    unit->semaphore = (volatile UINT64 *)virtual_address;
    unit->command_tail = 0U;
    unit->completion_sequence = 0ULL;
    return GHOST_IOMMU_SUCCESS;
}

static UINT32 amdvi_program_unit(GhostAmdviUnitState_t *unit)
{
    UINT64 control;

    amdvi_write_register64(
        unit,
        GHOST_AMDVI_REG_DEVICE_TABLE,
        unit->device_table_physical | ((GHOST_AMDVI_DTE_BYTES >> 12U) - 1ULL));
    amdvi_write_register64(
        unit,
        GHOST_AMDVI_REG_COMMAND_BASE,
        unit->command_physical | (9ULL << 56U));
    amdvi_write_register64(
        unit,
        GHOST_AMDVI_REG_EVENT_BASE,
        unit->event_physical | (9ULL << 56U));
    amdvi_write_register32(unit, GHOST_AMDVI_REG_COMMAND_TAIL, 0U);
    amdvi_write_register32(unit, GHOST_AMDVI_REG_EVENT_HEAD, 0U);
    __asm__ volatile("wbinvd" : : : "memory");

    control = GHOST_AMDVI_CONTROL_COMMAND |
              GHOST_AMDVI_CONTROL_EVENT_LOG |
              GHOST_AMDVI_CONTROL_COHERENT;
    amdvi_write_register64(unit, GHOST_AMDVI_REG_CONTROL, control);

    if ((amdvi_read_register64(unit, GHOST_AMDVI_REG_CONTROL) & control) != control) {
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    return GHOST_IOMMU_SUCCESS;
}

static UINT32 amdvi_enable_unit(GhostAmdviUnitState_t *unit)
{
    UINT64 control;

    control = amdvi_read_register64(unit, GHOST_AMDVI_REG_CONTROL);

    if ((control & (GHOST_AMDVI_CONTROL_COMMAND |
                    GHOST_AMDVI_CONTROL_EVENT_LOG |
                    GHOST_AMDVI_CONTROL_COHERENT)) !=
        (GHOST_AMDVI_CONTROL_COMMAND |
         GHOST_AMDVI_CONTROL_EVENT_LOG |
         GHOST_AMDVI_CONTROL_COHERENT)) {
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    control |= GHOST_AMDVI_CONTROL_ENABLE;
    amdvi_write_register64(unit, GHOST_AMDVI_REG_CONTROL, control);

    if (amdvi_wait_register_mask(
            unit,
            GHOST_AMDVI_REG_CONTROL,
            GHOST_AMDVI_CONTROL_ENABLE,
            1U) == 0U) {
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    if (amdvi_wait_register_mask(
            unit,
            GHOST_AMDVI_REG_STATUS,
            GHOST_AMDVI_STATUS_EVENT_RUN,
            1U) == 0U ||
        amdvi_wait_register_mask(
            unit,
            GHOST_AMDVI_REG_STATUS,
            GHOST_AMDVI_STATUS_COMMAND_RUN,
            1U) == 0U) {
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    unit->active = 1U;
    return GHOST_IOMMU_SUCCESS;
}

static UINT32 amdvi_initialize_unit_commands(GhostAmdviUnitState_t *unit)
{
    GhostAmdviCommand_t command;
    UINT32 status;

    amdvi_build_invalidate_all(&command);
    status = amdvi_queue_command(unit, &command);

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    status = amdvi_completion_wait(unit);

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    return amdvi_check_event_status(unit);
}

UINT32 ghost_iommu_amdvi_initialize(
    const GhostAcpiIvrsInfo_t *ivrs,
    const GhostVmmContext_t *vmm_context)
{
    UINT8 logical_unit_indexes[GHOST_AMDVI_UNIT_LIMIT];
    UINT64 address_limit;
    UINT32 index;
    UINT32 logical_unit_count;
    UINT32 status;
    const GhostAcpiIvrsUnit_t *unit;

    if (ivrs == (VOID *)0 || vmm_context == (VOID *)0 ||
        vmm_context->direct_map_base == 0ULL ||
        vmm_context->physical_address_limit == 0ULL ||
        vmm_context->ram_address_limit == 0ULL) {
        return GHOST_IOMMU_ERROR_INVALID;
    }

    if (amdvi_memory_encryption_enabled() != 0U) {
        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    amdvi_lock();

    if (s_initialized != 0U) {
        amdvi_unlock();
        return GHOST_IOMMU_SUCCESS;
    }

    if (s_poisoned != 0U) {
        amdvi_unlock();
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    status = amdvi_validate_table(ivrs, logical_unit_indexes, &logical_unit_count);

    if (status != GHOST_IOMMU_SUCCESS) {
        amdvi_unlock();
        return status;
    }

    s_vmm_context = *vmm_context;
    address_limit = 1ULL << ((ivrs->info >> 8U) & 0x7FU);

    if (address_limit > vmm_context->physical_address_limit) {
        address_limit = vmm_context->physical_address_limit;
    }

    if (address_limit > (1ULL << 48U)) {
        address_limit = 1ULL << 48U;
    }

    s_device_count = 0U;
    s_next_domain_id = 1U;
    s_address_limit = address_limit;
    s_unit_count = logical_unit_count;

    for (index = 0U; index < logical_unit_count; ++index) {
        unit = &ivrs->units[logical_unit_indexes[index]];

        status = amdvi_map_registers(unit, index, vmm_context);

        if (status != GHOST_IOMMU_SUCCESS) {
            amdvi_unlock();
            return status;
        }

        status = amdvi_check_hardware(unit, &s_units[index]);

        if (status != GHOST_IOMMU_SUCCESS) {
            amdvi_unlock();
            return status;
        }
    }

    for (index = 0U; index < logical_unit_count; ++index) {
        status = amdvi_prepare_unit(&s_units[index], address_limit);

        if (status != GHOST_IOMMU_SUCCESS) {
            amdvi_release_prepared_units(logical_unit_count);
            amdvi_unlock();
            return status;
        }
    }

    for (index = 0U; index < logical_unit_count; ++index) {
        status = amdvi_program_unit(&s_units[index]);

        if (status != GHOST_IOMMU_SUCCESS) {
            ghost_kernel_console_write_ascii("kernel_amdvi program_unit_failed index=");
            ghost_kernel_console_write_u64_decimal(index);
            ghost_kernel_console_write_ascii(" status=");
            ghost_kernel_console_write_u64_decimal(status);
            ghost_kernel_console_write_ascii("\r\n");
            s_poisoned = 1U;
            amdvi_unlock();
            return GHOST_IOMMU_ERROR_HARDWARE;
        }
    }

    for (index = 0U; index < logical_unit_count; ++index) {
        status = amdvi_enable_unit(&s_units[index]);

        if (status != GHOST_IOMMU_SUCCESS) {
            ghost_kernel_console_write_ascii("kernel_amdvi enable_unit_failed index=");
            ghost_kernel_console_write_u64_decimal(index);
            ghost_kernel_console_write_ascii(" status=");
            ghost_kernel_console_write_u64_decimal(status);
            ghost_kernel_console_write_ascii("\r\n");
            s_poisoned = 1U;
            amdvi_unlock();
            return GHOST_IOMMU_ERROR_HARDWARE;
        }
    }

    for (index = 0U; index < logical_unit_count; ++index) {
        status = amdvi_initialize_unit_commands(&s_units[index]);

        if (status != GHOST_IOMMU_SUCCESS) {
            ghost_kernel_console_write_ascii("kernel_amdvi command_init_failed index=");
            ghost_kernel_console_write_u64_decimal(index);
            ghost_kernel_console_write_ascii(" status=");
            ghost_kernel_console_write_u64_decimal(status);
            ghost_kernel_console_write_ascii("\r\n");
            s_poisoned = 1U;
            amdvi_unlock();
            return GHOST_IOMMU_ERROR_HARDWARE;
        }
    }

    s_initialized = 1U;
    amdvi_unlock();
    return GHOST_IOMMU_SUCCESS;
}

static UINT32 amdvi_validate_range(
    UINT64 physical_address,
    UINT64 page_count,
    UINT32 permissions,
    UINT64 *end_out)
{
    UINT64 address_limit;
    UINT64 byte_count;

    address_limit = s_address_limit;

    if (physical_address == 0ULL ||
        (physical_address & (GHOST_AMDVI_PAGE_SIZE - 1ULL)) != 0ULL ||
        page_count == 0ULL ||
        permissions == 0U ||
        (permissions & ~(GHOST_IOMMU_DMA_READ | GHOST_IOMMU_DMA_WRITE)) != 0U ||
        page_count > ((~0ULL - physical_address) / GHOST_AMDVI_PAGE_SIZE)) {
        return GHOST_IOMMU_ERROR_INVALID;
    }

    if (page_count > GHOST_AMDVI_MAX_MAP_PAGES) {
        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    byte_count = page_count * GHOST_AMDVI_PAGE_SIZE;

    if (physical_address >= address_limit || byte_count > address_limit - physical_address) {
        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    *end_out = physical_address + byte_count;
    return GHOST_IOMMU_SUCCESS;
}

static UINT64 amdvi_permissions(UINT32 permissions)
{
    UINT64 flags;

    flags = GHOST_AMDVI_PTE_PRESENT;

    if ((permissions & GHOST_IOMMU_DMA_READ) != 0U) {
        flags |= GHOST_AMDVI_PTE_READ;
    }

    if ((permissions & GHOST_IOMMU_DMA_WRITE) != 0U) {
        flags |= GHOST_AMDVI_PTE_WRITE;
    }

    return flags;
}

static UINT32 amdvi_poison_on_invalidation(UINT32 status)
{
    if (status != GHOST_IOMMU_SUCCESS) {
        s_poisoned = 1U;
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    return status;
}

UINT32 ghost_iommu_amdvi_map_identity_pages(
    const GhostIommuDevice_t *device,
    UINT64 physical_address,
    UINT64 page_count,
    UINT32 permissions)
{
    GhostAmdviUnitState_t *unit;
    UINT64 end;
    UINT64 current;
    UINT64 *entry;
    UINT64 desired_flags;
    UINT64 new_mapping_count;
    UINT32 unit_index;
    UINT32 slot;
    UINT32 status;
    UINT8 new_device;
    INT64 existing_slot;

    if (s_initialized == 0U) {
        return GHOST_IOMMU_ERROR_NOT_INITIALIZED;
    }

    if (s_poisoned != 0U) {
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    if (device == (VOID *)0 || device->device >= 32U || device->function >= 8U) {
        return GHOST_IOMMU_ERROR_INVALID;
    }

    status = amdvi_validate_range(physical_address, page_count, permissions, &end);

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    amdvi_lock();

    if (s_poisoned != 0U) {
        amdvi_unlock();
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    status = amdvi_find_unit(device, amdvi_device_id(device), &unit_index);

    if (status != GHOST_IOMMU_SUCCESS) {
        amdvi_unlock();
        return status;
    }

    unit = &s_units[unit_index];
    existing_slot = amdvi_find_device(device->segment, amdvi_device_id(device));
    new_device = (existing_slot < 0 || s_devices[existing_slot].published == 0U) ? 1U : 0U;

    if (existing_slot < 0) {
        status = amdvi_reserve_device(
            device->segment,
            amdvi_device_id(device),
            (UINT8)unit_index,
            &slot);

        if (status != GHOST_IOMMU_SUCCESS) {
            amdvi_unlock();
            return status;
        }
    }
    else {
        slot = (UINT32)existing_slot;

        if (s_devices[slot].unit_index != unit_index) {
            amdvi_unlock();
            return GHOST_IOMMU_ERROR_UNSUPPORTED;
        }
    }

    desired_flags = amdvi_permissions(permissions);
    new_mapping_count = 0ULL;

    for (current = physical_address; current < end; current += GHOST_AMDVI_PAGE_SIZE) {
        status = amdvi_get_leaf_entry(s_devices[slot].root_physical, current, 0U, &entry);

        if (status == GHOST_IOMMU_ERROR_NOT_FOUND) {
            continue;
        }

        if (status != GHOST_IOMMU_SUCCESS ||
            ((*entry & GHOST_AMDVI_PTE_PRESENT) != 0ULL &&
             ((*entry & GHOST_AMDVI_PAGE_MASK) != current ||
              (*entry & (GHOST_AMDVI_PTE_PRESENT | GHOST_AMDVI_PTE_READ |
                         GHOST_AMDVI_PTE_WRITE | GHOST_AMDVI_PTE_NEXT_LEVEL_MASK)) !=
                  desired_flags))) {
            amdvi_unlock();
            return (status == GHOST_IOMMU_SUCCESS)
                ? GHOST_IOMMU_ERROR_CONFLICT
                : status;
        }
    }

    for (current = physical_address; current < end; current += GHOST_AMDVI_PAGE_SIZE) {
        status = amdvi_get_leaf_entry(s_devices[slot].root_physical, current, 1U, &entry);

        if (status != GHOST_IOMMU_SUCCESS) {
            amdvi_unlock();
            return status;
        }
    }

    for (current = physical_address; current < end; current += GHOST_AMDVI_PAGE_SIZE) {
        status = amdvi_get_leaf_entry(s_devices[slot].root_physical, current, 0U, &entry);

        if (status != GHOST_IOMMU_SUCCESS) {
            amdvi_unlock();
            return GHOST_IOMMU_ERROR_HARDWARE;
        }

        if ((*entry & GHOST_AMDVI_PTE_PRESENT) == 0ULL) {
            ++new_mapping_count;
        }

        *entry = current | desired_flags;
    }

    __asm__ volatile("mfence" : : : "memory");

    if (new_device != 0U) {
        UINT64 *dte;
        UINT64 dte_flags;

        dte = &unit->device_table[(UINT32)s_devices[slot].device_id * 4U];
        dte[1] = (UINT64)s_devices[slot].domain_id;
        dte[2] = 0ULL;
        dte[3] = 0ULL;
        __asm__ volatile("mfence" : : : "memory");
        dte_flags = (s_devices[slot].root_physical & GHOST_AMDVI_PAGE_MASK) |
                    GHOST_AMDVI_DTE_MODE_4_LEVEL |
                    GHOST_AMDVI_DTE_TRANSLATION_VALID |
                    GHOST_AMDVI_DTE_READ |
                    GHOST_AMDVI_DTE_WRITE;
        dte[0] = dte_flags | GHOST_AMDVI_DTE_VALID;
        __asm__ volatile("mfence" : : : "memory");
        s_devices[slot].published = 1U;
        status = amdvi_invalidate_dte(unit, s_devices[slot].device_id);
    }
    else {
        status = GHOST_IOMMU_SUCCESS;
    }

    if (status == GHOST_IOMMU_SUCCESS) {
        status = amdvi_invalidate_range(
            unit,
            s_devices[slot].domain_id,
            physical_address,
            page_count);
    }

    if (status != GHOST_IOMMU_SUCCESS) {
        status = amdvi_poison_on_invalidation(status);
        amdvi_unlock();
        return status;
    }

    s_devices[slot].mapped_pages += new_mapping_count;

    status = amdvi_check_event_status(unit);

    if (status != GHOST_IOMMU_SUCCESS) {
        s_poisoned = 1U;
        amdvi_unlock();
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    amdvi_unlock();
    return GHOST_IOMMU_SUCCESS;
}

UINT32 ghost_iommu_amdvi_unmap_identity_pages(
    const GhostIommuDevice_t *device,
    UINT64 physical_address,
    UINT64 page_count)
{
    GhostAmdviUnitState_t *unit;
    UINT64 end;
    UINT64 current;
    UINT64 *entry;
    UINT32 unit_index;
    UINT32 status;
    INT64 slot;

    if (s_initialized == 0U) {
        return GHOST_IOMMU_ERROR_NOT_INITIALIZED;
    }

    if (s_poisoned != 0U) {
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    if (device == (VOID *)0 || device->device >= 32U || device->function >= 8U) {
        return GHOST_IOMMU_ERROR_INVALID;
    }

    status = amdvi_validate_range(
        physical_address,
        page_count,
        GHOST_IOMMU_DMA_READ,
        &end);

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    amdvi_lock();

    if (s_poisoned != 0U) {
        amdvi_unlock();
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    status = amdvi_find_unit(device, amdvi_device_id(device), &unit_index);

    if (status != GHOST_IOMMU_SUCCESS) {
        amdvi_unlock();
        return status;
    }

    slot = amdvi_find_device(device->segment, amdvi_device_id(device));

    if (slot < 0 || s_devices[slot].published == 0U) {
        amdvi_unlock();
        return GHOST_IOMMU_ERROR_NOT_FOUND;
    }

    unit = &s_units[unit_index];

    if (s_devices[slot].unit_index != unit_index) {
        amdvi_unlock();
        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    if (s_devices[slot].mapped_pages < page_count) {
        s_poisoned = 1U;
        amdvi_unlock();
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    for (current = physical_address; current < end; current += GHOST_AMDVI_PAGE_SIZE) {
        status = amdvi_get_leaf_entry(s_devices[slot].root_physical, current, 0U, &entry);

        if (status != GHOST_IOMMU_SUCCESS ||
            (*entry & GHOST_AMDVI_PTE_PRESENT) == 0ULL ||
            (*entry & GHOST_AMDVI_PAGE_MASK) != current ||
            (*entry & GHOST_AMDVI_PTE_NEXT_LEVEL_MASK) != 0ULL) {
            amdvi_unlock();
            return GHOST_IOMMU_ERROR_NOT_FOUND;
        }
    }

    for (current = physical_address; current < end; current += GHOST_AMDVI_PAGE_SIZE) {
        status = amdvi_get_leaf_entry(s_devices[slot].root_physical, current, 0U, &entry);

        if (status != GHOST_IOMMU_SUCCESS) {
            amdvi_unlock();
            return GHOST_IOMMU_ERROR_HARDWARE;
        }

        *entry = 0ULL;
    }

    __asm__ volatile("mfence" : : : "memory");
    status = amdvi_invalidate_range(
        unit,
        s_devices[slot].domain_id,
        physical_address,
        page_count);

    if (status != GHOST_IOMMU_SUCCESS) {
        status = amdvi_poison_on_invalidation(status);
        amdvi_unlock();
        return status;
    }

    s_devices[slot].mapped_pages -= page_count;

    status = amdvi_check_event_status(unit);

    if (status != GHOST_IOMMU_SUCCESS) {
        s_poisoned = 1U;
        amdvi_unlock();
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    amdvi_unlock();
    return GHOST_IOMMU_SUCCESS;
}

UINT8 ghost_iommu_amdvi_device_translation_ready(const GhostIommuDevice_t *device)
{
    UINT32 unit_index;
    UINT64 *dte;
    INT64 slot;
    UINT8 ready;

    if (s_initialized == 0U || s_poisoned != 0U || device == (VOID *)0 ||
        device->device >= 32U || device->function >= 8U ||
        amdvi_find_unit(device, amdvi_device_id(device), &unit_index) != GHOST_IOMMU_SUCCESS) {
        return 0U;
    }

    amdvi_lock();
    slot = amdvi_find_device(device->segment, amdvi_device_id(device));
    ready = 0U;

    if (s_poisoned == 0U && slot >= 0 && s_devices[slot].published != 0U &&
        s_devices[slot].mapped_pages != 0ULL &&
        s_devices[slot].unit_index == unit_index &&
        s_units[unit_index].active != 0U) {
        dte = &s_units[unit_index].device_table[
            (UINT32)s_devices[slot].device_id * 4U];
        ready = ((dte[0] & (GHOST_AMDVI_DTE_VALID |
                           GHOST_AMDVI_DTE_TRANSLATION_VALID)) ==
                 (GHOST_AMDVI_DTE_VALID | GHOST_AMDVI_DTE_TRANSLATION_VALID))
            ? 1U
            : 0U;
    }

    amdvi_unlock();
    return ready;
}
