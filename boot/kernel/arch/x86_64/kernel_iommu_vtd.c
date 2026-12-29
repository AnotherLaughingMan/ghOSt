#include "ghost_kernel_iommu_internal.h"
#include "ghost_kernel_console.h"
#include "ghost_pmm.h"

#define GHOST_VTD_PAGE_SIZE 4096ULL
#define GHOST_VTD_ENTRY_ADDRESS_MASK 0x000FFFFFFFFFF000ULL
#define GHOST_VTD_PAGE_FLAGS 0x003ULL
#define GHOST_VTD_TABLE_ENTRIES 512U
#define GHOST_VTD_DEVICE_LIMIT 32U
#define GHOST_VTD_REGISTER_VIRTUAL_BASE 0xFFFFA00000000000ULL
#define GHOST_VTD_POLL_LIMIT 1000000U

#define GHOST_VTD_REG_GCMD 0x18U
#define GHOST_VTD_REG_GSTS 0x1CU
#define GHOST_VTD_REG_RTADDR 0x20U
#define GHOST_VTD_REG_CCMD 0x28U
#define GHOST_VTD_REG_CAP 0x08U
#define GHOST_VTD_REG_ECAP 0x10U

#define GHOST_VTD_GCMD_WBF (1U << 27U)
#define GHOST_VTD_GCMD_SRTP (1U << 30U)
#define GHOST_VTD_GCMD_TE (1U << 31U)
#define GHOST_VTD_GSTS_WBFS (1U << 27U)
#define GHOST_VTD_GSTS_SRTP (1U << 30U)
#define GHOST_VTD_GSTS_TE (1U << 31U)
#define GHOST_VTD_GSTS_QIE (1U << 26U)
#define GHOST_VTD_GSTS_IRE (1U << 25U)
#define GHOST_VTD_CAP_RWBF (1ULL << 4U)
#define GHOST_VTD_CAP_CM (1ULL << 7U)

#define GHOST_VTD_CCMD_ICC (1ULL << 63U)
#define GHOST_VTD_CCMD_GLOBAL (1ULL << 61U)
#define GHOST_VTD_IOTLB_IVT (1ULL << 63U)
#define GHOST_VTD_IOTLB_GLOBAL (1ULL << 60U)

typedef struct {
    UINT16 segment;
    UINT16 domain_id;
    UINT8 bus;
    UINT8 device;
    UINT8 function;
    UINT8 context_installed;
    UINT64 second_level_root;
    UINT64 mapped_pages;
} GhostVtdDeviceContext_t;

typedef struct {
    UINT8 bus;
    UINT8 device;
    UINT8 function;
} GhostVtdScopedBdf_t;

static GhostVmmContext_t s_vmm_context;
static UINT64 *s_root_table;
static UINT64 *s_context_tables[256];
static GhostVtdDeviceContext_t s_devices[GHOST_VTD_DEVICE_LIMIT];
static GhostVtdScopedBdf_t s_scoped_bdfs[GHOST_ACPI_MAX_DMAR_SCOPES];
static UINT32 s_scoped_bdf_count;
static volatile UINT8 *s_registers;
static UINT64 s_iotlb_offset;
static UINT64 s_address_limit;
static UINT8 s_address_width_encoding;
static UINT16 s_segment;
static UINT16 s_next_domain_id;
static UINT8 s_include_all;
static UINT8 s_initialized;
static UINT8 s_poisoned;
static UINT32 s_lock;

static UINT32 report_unsupported(const char *reason)
{
    ghost_kernel_console_write_ascii("kernel_iommu_vtd init unsupported: ");
    ghost_kernel_console_write_ascii(reason);
    ghost_kernel_console_write_ascii("\r\n");
    return GHOST_IOMMU_ERROR_UNSUPPORTED;
}

static UINT32 report_hardware_error(const char *reason)
{
    ghost_kernel_console_write_ascii("kernel_iommu_vtd init hardware_error: ");
    ghost_kernel_console_write_ascii(reason);
    ghost_kernel_console_write_ascii("\r\n");
    return GHOST_IOMMU_ERROR_HARDWARE;
}

static VOID lock_backend(VOID)
{
    while (__atomic_exchange_n(&s_lock, 1U, __ATOMIC_ACQUIRE) != 0U) {
        __asm__ volatile("pause" : : : "memory");
    }
}

static VOID unlock_backend(VOID)
{
    __atomic_store_n(&s_lock, 0U, __ATOMIC_RELEASE);
}

static UINT64 read_register64(UINT32 offset)
{
    return *(volatile UINT64 *)(volatile VOID *)(s_registers + offset);
}

static UINT32 read_register32(UINT32 offset)
{
    return *(volatile UINT32 *)(volatile VOID *)(s_registers + offset);
}

static VOID write_register64(UINT32 offset, UINT64 value)
{
    __asm__ volatile("mfence" : : : "memory");
    *(volatile UINT64 *)(volatile VOID *)(s_registers + offset) = value;
    __asm__ volatile("mfence" : : : "memory");
}

static VOID write_register32(UINT32 offset, UINT32 value)
{
    __asm__ volatile("mfence" : : : "memory");
    *(volatile UINT32 *)(volatile VOID *)(s_registers + offset) = value;
    __asm__ volatile("mfence" : : : "memory");
}

static UINT8 wait_register_mask(UINT32 offset, UINT64 mask, UINT8 set)
{
    UINT32 poll;

    for (poll = 0U; poll < GHOST_VTD_POLL_LIMIT; ++poll) {
        UINT8 value_set;

        value_set = ((read_register64(offset) & mask) != 0ULL) ? 1U : 0U;

        if (value_set == set) {
            return 1U;
        }

        __asm__ volatile("pause" : : : "memory");
    }

    return 0U;
}

static UINT8 wait_register32_mask(UINT32 offset, UINT32 mask, UINT8 set)
{
    UINT32 poll;

    for (poll = 0U; poll < GHOST_VTD_POLL_LIMIT; ++poll) {
        UINT8 value_set;

        value_set = ((read_register32(offset) & mask) != 0U) ? 1U : 0U;

        if (value_set == set) {
            return 1U;
        }

        __asm__ volatile("pause" : : : "memory");
    }

    return 0U;
}

static UINT32 allocate_zeroed_table(UINT64 *physical_out, UINT64 **virtual_out)
{
    UINT64 physical;
    UINT64 virtual_address;
    UINT64 *entries;
    UINTN index;

    physical = ghost_pmm_alloc_page();

    if (physical == 0ULL) {
        return GHOST_IOMMU_ERROR_NO_MEMORY;
    }

    virtual_address = ghost_vmm_physical_to_direct(&s_vmm_context, physical);

    if (virtual_address == 0ULL ||
        physical >= s_address_limit ||
        physical > s_vmm_context.ram_address_limit ||
        GHOST_VTD_PAGE_SIZE - 1ULL > s_vmm_context.ram_address_limit - physical) {
        ghost_pmm_free_page(physical);
        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    entries = (UINT64 *)(UINTN)virtual_address;

    for (index = 0U; index < GHOST_VTD_TABLE_ENTRIES; ++index) {
        entries[index] = 0ULL;
    }

    *physical_out = physical;
    *virtual_out = entries;
    return GHOST_IOMMU_SUCCESS;
}

static UINT64 *table_from_physical(UINT64 physical)
{
    UINT64 virtual_address;

    if ((physical & (GHOST_VTD_PAGE_SIZE - 1ULL)) != 0ULL ||
        physical >= s_address_limit) {
        return (UINT64 *)0;
    }

    virtual_address = ghost_vmm_physical_to_direct(&s_vmm_context, physical);
    return (virtual_address == 0ULL) ? (UINT64 *)0 : (UINT64 *)(UINTN)virtual_address;
}

static UINT32 ensure_context_table(UINT8 bus)
{
    UINT64 physical;
    UINT64 *table;
    UINT32 status;

    if (s_context_tables[bus] != (UINT64 *)0) {
        return GHOST_IOMMU_SUCCESS;
    }

    status = allocate_zeroed_table(&physical, &table);

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    s_root_table[(UINT32)bus * 2U] = physical | 1ULL;
    s_root_table[(UINT32)bus * 2U + 1U] = 0ULL;
    s_context_tables[bus] = table;
    return GHOST_IOMMU_SUCCESS;
}

static INT64 find_device_slot(const GhostIommuDevice_t *device)
{
    UINT32 index;

    for (index = 0U; index < GHOST_VTD_DEVICE_LIMIT; ++index) {
        if (s_devices[index].second_level_root != 0ULL &&
            s_devices[index].segment == device->segment &&
            s_devices[index].bus == device->bus &&
            s_devices[index].device == device->device &&
            s_devices[index].function == device->function) {
            return (INT64)index;
        }
    }

    return -1;
}

static UINT32 reserve_device_slot(const GhostIommuDevice_t *device, INT64 *slot_out)
{
    UINT64 root_physical;
    UINT64 *root;
    UINT32 status;
    UINT32 index;

    status = ensure_context_table(device->bus);

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    for (index = 0U; index < GHOST_VTD_DEVICE_LIMIT; ++index) {
        if (s_devices[index].second_level_root == 0ULL) {
            break;
        }
    }

    if (index == GHOST_VTD_DEVICE_LIMIT || s_next_domain_id == 0U) {
        return GHOST_IOMMU_ERROR_NO_MEMORY;
    }

    status = allocate_zeroed_table(&root_physical, &root);

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    s_devices[index].segment = device->segment;
    s_devices[index].bus = device->bus;
    s_devices[index].device = device->device;
    s_devices[index].function = device->function;
    s_devices[index].context_installed = 0U;
    s_devices[index].domain_id = s_next_domain_id++;
    s_devices[index].second_level_root = root_physical;
    *slot_out = (INT64)index;
    return GHOST_IOMMU_SUCCESS;
}

static UINT32 get_leaf_entry(UINT64 root_physical, UINT64 iova, UINT8 create, UINT64 **entry_out)
{
    UINT64 table_physical;
    UINT64 *table;
    UINT64 *entry;
    UINT64 child_physical;
    UINT64 *child_table;
    UINT32 level;
    UINT32 index;
    UINT32 status;

    table_physical = root_physical;
    table = table_from_physical(table_physical);

    if (table == (UINT64 *)0) {
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    for (level = s_address_width_encoding + 2U; level > 1U; --level) {
        index = (UINT32)((iova >> (12U + (level - 1U) * 9U)) & 0x1FFULL);
        entry = &table[index];

        if ((*entry & 1ULL) == 0ULL) {
            if (create == 0U) {
                return GHOST_IOMMU_ERROR_NOT_FOUND;
            }

            status = allocate_zeroed_table(&child_physical, &child_table);

            if (status != GHOST_IOMMU_SUCCESS) {
                return status;
            }

            *entry = child_physical | GHOST_VTD_PAGE_FLAGS;
            table = child_table;
        }
        else {
            if ((*entry & (1ULL << 7U)) != 0ULL) {
                return GHOST_IOMMU_ERROR_UNSUPPORTED;
            }

            table_physical = *entry & GHOST_VTD_ENTRY_ADDRESS_MASK;
            table = table_from_physical(table_physical);

            if (table == (UINT64 *)0) {
                return GHOST_IOMMU_ERROR_HARDWARE;
            }
        }
    }

    index = (UINT32)((iova >> 12U) & 0x1FFULL);
    *entry_out = &table[index];
    return GHOST_IOMMU_SUCCESS;
}

static UINT8 range_is_valid(
    UINT64 physical_address,
    UINT64 page_count,
    UINT64 *end_out)
{
    UINT64 byte_count;
    UINT64 end;

    if (physical_address == 0ULL ||
        (physical_address & (GHOST_VTD_PAGE_SIZE - 1ULL)) != 0ULL ||
        page_count == 0ULL ||
        page_count > ((~0ULL - physical_address) / GHOST_VTD_PAGE_SIZE)) {
        return 0U;
    }

    byte_count = page_count * GHOST_VTD_PAGE_SIZE;
    end = physical_address + byte_count;

    if (end > s_address_limit) {
        return 0U;
    }

    *end_out = end;
    return 1U;
}

static UINT32 invalidate_translations(UINT8 invalidate_context)
{
    UINT64 command;

    if ((read_register64(GHOST_VTD_REG_CAP) & GHOST_VTD_CAP_RWBF) != 0ULL) {
        write_register32(
            GHOST_VTD_REG_GCMD,
            (read_register32(GHOST_VTD_REG_GSTS) & GHOST_VTD_GSTS_TE) |
                GHOST_VTD_GCMD_WBF);

        if (wait_register32_mask(GHOST_VTD_REG_GSTS, GHOST_VTD_GSTS_WBFS, 0U) == 0U) {
            return GHOST_IOMMU_ERROR_HARDWARE;
        }
    }

    if (invalidate_context != 0U) {
        if (wait_register_mask(GHOST_VTD_REG_CCMD, GHOST_VTD_CCMD_ICC, 0U) == 0U) {
            return GHOST_IOMMU_ERROR_HARDWARE;
        }

        write_register64(
            GHOST_VTD_REG_CCMD,
            GHOST_VTD_CCMD_ICC | GHOST_VTD_CCMD_GLOBAL);

        if (wait_register_mask(GHOST_VTD_REG_CCMD, GHOST_VTD_CCMD_ICC, 0U) == 0U) {
            return GHOST_IOMMU_ERROR_HARDWARE;
        }
    }

    if (wait_register_mask((UINT32)s_iotlb_offset, GHOST_VTD_IOTLB_IVT, 0U) == 0U) {
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    command = GHOST_VTD_IOTLB_IVT | GHOST_VTD_IOTLB_GLOBAL;
    write_register64((UINT32)s_iotlb_offset, command);

    if (wait_register_mask((UINT32)s_iotlb_offset, GHOST_VTD_IOTLB_IVT, 0U) == 0U) {
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    return GHOST_IOMMU_SUCCESS;
}

static UINT32 fail_invalidation(UINT32 status)
{
    if (status != GHOST_IOMMU_SUCCESS) {
        s_poisoned = 1U;
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    return status;
}

static UINT32 validate_device(const GhostIommuDevice_t *device)
{
    UINT32 index;

    if (device == (VOID *)0 || device->device >= 32U || device->function >= 8U) {
        return GHOST_IOMMU_ERROR_INVALID;
    }

    if (device->segment != s_segment && s_initialized != 0U) {
        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    if (s_initialized != 0U && s_include_all == 0U) {
        for (index = 0U; index < s_scoped_bdf_count; ++index) {
            if (s_scoped_bdfs[index].bus == device->bus &&
                s_scoped_bdfs[index].device == device->device &&
                s_scoped_bdfs[index].function == device->function) {
                return GHOST_IOMMU_SUCCESS;
            }
        }

        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    return GHOST_IOMMU_SUCCESS;
}

UINT32 ghost_iommu_vtd_initialize(
    const GhostAcpiDmarInfo_t *dmar,
    const GhostVmmContext_t *vmm_context)
{
    const GhostAcpiDmarUnit_t *unit;
    const GhostAcpiDmarScope_t *scope;
    UINT64 capability;
    UINT64 extended_capability;
    UINT64 status_register;
    UINT64 physical_limit;
    UINT64 root_physical;
    UINT64 *root;
    UINT64 iotlb_offset;
    UINT64 virtual_base;
    UINT32 address_width;
    UINT32 sagaw;
    UINT32 status;
    UINT32 scope_index;
    UINT8 has_scoped_dma_devices;

    if (dmar == (VOID *)0 || vmm_context == (VOID *)0) {
        return GHOST_IOMMU_ERROR_INVALID;
    }

    if (dmar->unit_count != 1U) {
        return report_unsupported("requires-one-dmar-unit");
    }

    if ((dmar->flags & GHOST_ACPI_DMAR_FLAG_DMA_REMAP_OPT_OUT) != 0U) {
        return report_unsupported("dmar-disables-dma-remapping");
    }

    if (dmar->host_address_width < 39U || dmar->host_address_width > 64U) {
        return report_unsupported("unsupported-host-address-width");
    }

    if (s_initialized != 0U) {
        return GHOST_IOMMU_SUCCESS;
    }

    if (s_poisoned != 0U) {
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    unit = &dmar->units[0];

    if (unit->register_base == 0ULL ||
        (unit->register_base & (GHOST_VTD_PAGE_SIZE - 1ULL)) != 0ULL) {
        return report_unsupported("invalid-register-base");
    }

    if (unit->register_size != 0U) {
        return report_unsupported("nonzero-drhd-reserved-byte");
    }

    if (unit->scope_count > GHOST_ACPI_MAX_DMAR_SCOPES) {
        return report_unsupported("too-many-device-scopes");
    }

    s_include_all = (unit->flags & 1U) != 0U ? 1U : 0U;
    s_scoped_bdf_count = 0U;
    has_scoped_dma_devices = 0U;

    for (scope_index = 0U; scope_index < unit->scope_count; ++scope_index) {
        scope = &unit->scopes[scope_index];

        if (scope->flags != 0U) {
            return report_unsupported("nonzero-device-scope-reserved-flags");
        }

        if (scope->type == 1U || scope->type == 2U) {
            if (scope->path_count != 1U ||
                scope->path[0].device >= 32U || scope->path[0].function >= 8U) {
                return report_unsupported("unsupported-multihop-pci-scope");
            }

            s_scoped_bdfs[s_scoped_bdf_count].bus = scope->start_bus;
            s_scoped_bdfs[s_scoped_bdf_count].device = scope->path[0].device;
            s_scoped_bdfs[s_scoped_bdf_count].function = scope->path[0].function;
            ++s_scoped_bdf_count;
            has_scoped_dma_devices = 1U;
        }
        else if (scope->type != 3U && scope->type != 4U && scope->type != 5U) {
            return report_unsupported("unknown-device-scope-type");
        }
    }

    if (s_include_all == 0U && has_scoped_dma_devices == 0U) {
        return report_unsupported("scoped-drhd-has-no-supported-pci-devices");
    }

    if (unit->register_base > vmm_context->physical_address_limit ||
        GHOST_VTD_PAGE_SIZE > vmm_context->physical_address_limit - unit->register_base) {
        return report_unsupported("register-page-outside-vmm-physical-limit");
    }

    s_vmm_context = *vmm_context;
    virtual_base = GHOST_VTD_REGISTER_VIRTUAL_BASE;
    status = ghost_vmm_map_page(
        vmm_context,
        virtual_base,
        unit->register_base,
        GHOST_VMM_FLAG_PRESENT |
            GHOST_VMM_FLAG_WRITABLE |
            GHOST_VMM_FLAG_WRITE_THROUGH |
            GHOST_VMM_FLAG_CACHE_DISABLE |
            GHOST_VMM_FLAG_NO_EXECUTE);

    if (status != GHOST_VMM_SUCCESS) {
        return report_hardware_error("register-page-vmm-map-failed");
    }

    s_registers = (volatile UINT8 *)(UINTN)virtual_base;
    capability = read_register64(GHOST_VTD_REG_CAP);
    extended_capability = read_register64(GHOST_VTD_REG_ECAP);
    status_register = read_register32(GHOST_VTD_REG_GSTS);
    sagaw = (UINT32)((capability >> 8U) & 0x1FU);
    physical_limit = ((capability >> 16U) & 0x3FU) + 1ULL;

    if ((capability & GHOST_VTD_CAP_CM) == 0ULL) {
        return report_unsupported("caching-mode-capability-required");
    }

    if ((status_register & GHOST_VTD_GSTS_TE) != 0ULL) {
        return report_unsupported("translation-already-enabled");
    }

    if ((status_register & GHOST_VTD_GSTS_SRTP) != 0ULL) {
        return report_unsupported("root-table-already-installed");
    }

    if ((status_register & GHOST_VTD_GSTS_QIE) != 0ULL) {
        return report_unsupported("queued-invalidation-already-active");
    }

    if ((status_register & GHOST_VTD_GSTS_IRE) != 0ULL) {
        return report_unsupported("interrupt-remapping-already-active");
    }

    if (physical_limit > dmar->host_address_width) {
        physical_limit = dmar->host_address_width;
    }

    if (physical_limit >= 48ULL && (sagaw & (1U << 2U)) != 0U) {
        address_width = 48U;
        s_address_width_encoding = 2U;
    }
    else if (physical_limit >= 39ULL && (sagaw & (1U << 1U)) != 0U) {
        address_width = 39U;
        s_address_width_encoding = 1U;
    }
    else {
        return report_unsupported("no-supported-39-or-48-bit-agaw");
    }

    s_address_limit = 1ULL << address_width;
    /* ECAP.IRO addresses IVA; the IOTLB invalidation register is at IRO + 8. */
    iotlb_offset = (((extended_capability >> 8U) & 0x3FFULL) * 16ULL) + 8ULL;

    if (iotlb_offset < 0x40ULL || iotlb_offset > GHOST_VTD_PAGE_SIZE - 8ULL) {
        return report_unsupported("iotlb-register-outside-mapped-register-page");
    }

    s_iotlb_offset = iotlb_offset;
    status = allocate_zeroed_table(&root_physical, &root);

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    s_root_table = root;
    s_next_domain_id = 1U;
    s_segment = unit->segment;

    write_register64(GHOST_VTD_REG_RTADDR, root_physical);
    write_register32(GHOST_VTD_REG_GCMD, GHOST_VTD_GCMD_SRTP);

    if (wait_register32_mask(GHOST_VTD_REG_GSTS, GHOST_VTD_GSTS_SRTP, 1U) == 0U) {
        s_poisoned = 1U;
        return report_hardware_error("root-table-pointer-poll-timeout");
    }

    status = invalidate_translations(1U);

    if (status != GHOST_IOMMU_SUCCESS) {
        s_poisoned = 1U;
        return report_hardware_error("initial-invalidation-timeout");
    }

    write_register32(
        GHOST_VTD_REG_GCMD,
        (read_register32(GHOST_VTD_REG_GSTS) & GHOST_VTD_GSTS_TE) |
            GHOST_VTD_GCMD_TE);

    if (wait_register32_mask(GHOST_VTD_REG_GSTS, GHOST_VTD_GSTS_TE, 1U) == 0U) {
        s_poisoned = 1U;
        return report_hardware_error("translation-enable-poll-timeout");
    }

    s_initialized = 1U;
    return GHOST_IOMMU_SUCCESS;
}

UINT32 ghost_iommu_vtd_map_identity_pages(
    const GhostIommuDevice_t *device,
    UINT64 physical_address,
    UINT64 page_count,
    UINT32 permissions)
{
    UINT64 end;
    UINT64 current;
    UINT64 *entry;
    UINT64 desired_flags;
    UINT64 new_page_count;
    INT64 slot;
    UINT32 status;
    UINT8 new_device;

    if (s_initialized == 0U) {
        return GHOST_IOMMU_ERROR_NOT_INITIALIZED;
    }

    if (s_poisoned != 0U) {
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    status = validate_device(device);

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    if (!range_is_valid(physical_address, page_count, &end) ||
        permissions == 0U ||
        (permissions & ~(GHOST_IOMMU_DMA_READ | GHOST_IOMMU_DMA_WRITE)) != 0U) {
        return GHOST_IOMMU_ERROR_INVALID;
    }

    lock_backend();

    if (s_poisoned != 0U) {
        unlock_backend();
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    slot = find_device_slot(device);

    if (slot < 0) {
        status = reserve_device_slot(device, &slot);

        if (status != GHOST_IOMMU_SUCCESS) {
            unlock_backend();
            return status;
        }
    }

    new_device = (s_devices[slot].context_installed == 0U) ? 1U : 0U;

    desired_flags = 0ULL;
    new_page_count = 0ULL;

    if ((permissions & GHOST_IOMMU_DMA_READ) != 0U) {
        desired_flags |= 1ULL;
    }

    if ((permissions & GHOST_IOMMU_DMA_WRITE) != 0U) {
        desired_flags |= 2ULL;
    }

    for (current = physical_address; current < end; current += GHOST_VTD_PAGE_SIZE) {
        status = get_leaf_entry(s_devices[slot].second_level_root, current, 0U, &entry);

        if (status == GHOST_IOMMU_ERROR_NOT_FOUND) {
            ++new_page_count;
            continue;
        }

        if (status != GHOST_IOMMU_SUCCESS) {
            unlock_backend();
            return status;
        }

        if ((*entry & 1ULL) == 0ULL) {
            ++new_page_count;
        }
        else if ((*entry & GHOST_VTD_ENTRY_ADDRESS_MASK) != current ||
                 (*entry & 3ULL) != desired_flags) {
            unlock_backend();
            return GHOST_IOMMU_ERROR_CONFLICT;
        }
    }

    if (new_page_count > (~0ULL - s_devices[slot].mapped_pages)) {
        unlock_backend();
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    for (current = physical_address; current < end; current += GHOST_VTD_PAGE_SIZE) {
        status = get_leaf_entry(s_devices[slot].second_level_root, current, 1U, &entry);

        if (status != GHOST_IOMMU_SUCCESS) {
            unlock_backend();
            return status;
        }
    }

    for (current = physical_address; current < end; current += GHOST_VTD_PAGE_SIZE) {
        status = get_leaf_entry(s_devices[slot].second_level_root, current, 0U, &entry);

        if (status != GHOST_IOMMU_SUCCESS) {
            unlock_backend();
            return GHOST_IOMMU_ERROR_HARDWARE;
        }

        *entry = current | desired_flags;
    }

    __asm__ volatile("mfence" : : : "memory");

    if (new_device != 0U) {
        UINT64 *context;
        UINT32 context_index;

        context = s_context_tables[device->bus];
        context_index = (UINT32)device->device * 8U + device->function;
        context[context_index * 2U] =
            s_devices[slot].second_level_root | 1ULL;
        context[context_index * 2U + 1U] =
            (UINT64)s_address_width_encoding |
            ((UINT64)s_devices[slot].domain_id << 8U);
        s_devices[slot].context_installed = 1U;
        __asm__ volatile("mfence" : : : "memory");
    }

    status = invalidate_translations(new_device);

    if (status != GHOST_IOMMU_SUCCESS) {
        status = fail_invalidation(status);
        unlock_backend();
        return status;
    }

    s_devices[slot].mapped_pages += new_page_count;
    unlock_backend();
    return GHOST_IOMMU_SUCCESS;
}

UINT32 ghost_iommu_vtd_unmap_identity_pages(
    const GhostIommuDevice_t *device,
    UINT64 physical_address,
    UINT64 page_count)
{
    UINT64 end;
    UINT64 current;
    UINT64 *entry;
    INT64 slot;
    UINT32 status;

    if (s_initialized == 0U) {
        return GHOST_IOMMU_ERROR_NOT_INITIALIZED;
    }

    if (s_poisoned != 0U) {
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    status = validate_device(device);

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    if (!range_is_valid(physical_address, page_count, &end)) {
        return GHOST_IOMMU_ERROR_INVALID;
    }

    lock_backend();

    if (s_poisoned != 0U) {
        unlock_backend();
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    slot = find_device_slot(device);

    if (slot < 0) {
        unlock_backend();
        return GHOST_IOMMU_ERROR_NOT_FOUND;
    }

    for (current = physical_address; current < end; current += GHOST_VTD_PAGE_SIZE) {
        status = get_leaf_entry(s_devices[slot].second_level_root, current, 0U, &entry);

        if (status != GHOST_IOMMU_SUCCESS || (*entry & 1ULL) == 0ULL) {
            unlock_backend();
            return GHOST_IOMMU_ERROR_NOT_FOUND;
        }
    }

    if (page_count > s_devices[slot].mapped_pages) {
        s_poisoned = 1U;
        unlock_backend();
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    for (current = physical_address; current < end; current += GHOST_VTD_PAGE_SIZE) {
        status = get_leaf_entry(s_devices[slot].second_level_root, current, 0U, &entry);

        if (status != GHOST_IOMMU_SUCCESS) {
            unlock_backend();
            return GHOST_IOMMU_ERROR_HARDWARE;
        }

        *entry = 0ULL;
    }

    __asm__ volatile("mfence" : : : "memory");
    status = invalidate_translations(0U);

    if (status != GHOST_IOMMU_SUCCESS) {
        status = fail_invalidation(status);
        unlock_backend();
        return status;
    }

    s_devices[slot].mapped_pages -= page_count;
    unlock_backend();
    return GHOST_IOMMU_SUCCESS;
}

UINT8 ghost_iommu_vtd_device_translation_ready(const GhostIommuDevice_t *device)
{
    UINT8 ready;
    INT64 slot;
    UINT32 context_index;
    UINT64 context_entry;

    if (s_initialized == 0U || s_poisoned != 0U ||
        validate_device(device) != GHOST_IOMMU_SUCCESS) {
        return 0U;
    }

    lock_backend();

    if (s_poisoned != 0U) {
        unlock_backend();
        return 0U;
    }

    slot = find_device_slot(device);
    ready = 0U;

    if (slot >= 0 && s_devices[slot].context_installed != 0U &&
        s_devices[slot].mapped_pages != 0ULL &&
        s_context_tables[device->bus] != (UINT64 *)0) {
        context_index = (UINT32)device->device * 8U + device->function;
        context_entry = s_context_tables[device->bus][context_index * 2U];

        if ((context_entry & 1ULL) != 0ULL &&
            (context_entry & GHOST_VTD_ENTRY_ADDRESS_MASK) ==
                s_devices[slot].second_level_root) {
            ready = 1U;
        }
    }

    if (ready != 0U &&
        (read_register32(GHOST_VTD_REG_GSTS) & GHOST_VTD_GSTS_TE) == 0U) {
        ready = 0U;
    }
    unlock_backend();
    return ready;
}
