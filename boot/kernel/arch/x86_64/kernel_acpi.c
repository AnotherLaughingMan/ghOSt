#include "ghost_kernel_acpi.h"

#define GHOST_ACPI_RSDP_V1_SIZE 20U
#define GHOST_ACPI_RSDP_V2_SIZE 36U
#define GHOST_ACPI_SDT_HEADER_SIZE 36U
#define GHOST_ACPI_MCFG_FIXED_SIZE 44U
#define GHOST_ACPI_MCFG_ALLOCATION_SIZE 16U
#define GHOST_ACPI_DMAR_FIXED_SIZE 48U
#define GHOST_ACPI_DMAR_DRHD_FIXED_SIZE 16U
#define GHOST_ACPI_DMAR_SCOPE_FIXED_SIZE 6U
#define GHOST_ACPI_IVRS_FIXED_SIZE 48U
#define GHOST_ACPI_IVRS_HEADER_SIZE 6U
#define GHOST_ACPI_IVRS_IVHD10_FIXED_SIZE 24U
#define GHOST_ACPI_IVRS_IVHD11_FIXED_SIZE 40U
#define GHOST_ACPI_IVRS_IVMD_FIXED_SIZE 32U
#define GHOST_ACPI_MAX_TABLE_SIZE (1024U * 1024U)

typedef struct __attribute__((packed)) {
    UINT8 signature[8];
    UINT8 checksum;
    UINT8 oem_id[6];
    UINT8 revision;
    UINT32 rsdt_physical_address;
    UINT32 length;
    UINT64 xsdt_physical_address;
    UINT8 extended_checksum;
    UINT8 reserved[3];
} GhostAcpiRsdp_t;

typedef struct __attribute__((packed)) {
    UINT8 signature[4];
    UINT32 length;
    UINT8 revision;
    UINT8 checksum;
    UINT8 oem_id[6];
    UINT8 oem_table_id[8];
    UINT32 oem_revision;
    UINT32 creator_id;
    UINT32 creator_revision;
} GhostAcpiSdtHeader_t;

typedef struct __attribute__((packed)) {
    GhostAcpiSdtHeader_t header;
    UINT32 local_apic_physical_address;
    UINT32 flags;
} GhostAcpiMadtHeader_t;

typedef struct __attribute__((packed)) {
    UINT64 base_address;
    UINT16 segment_group;
    UINT8 start_bus;
    UINT8 end_bus;
    UINT32 reserved;
} GhostAcpiMcfgAllocationEntry_t;

_Static_assert(sizeof(GhostAcpiSdtHeader_t) == GHOST_ACPI_SDT_HEADER_SIZE, "ACPI SDT layout mismatch");
_Static_assert(sizeof(GhostAcpiMadtHeader_t) == 44U, "ACPI MADT layout mismatch");
_Static_assert(sizeof(GhostAcpiMcfgAllocationEntry_t) == GHOST_ACPI_MCFG_ALLOCATION_SIZE, "ACPI MCFG entry layout mismatch");

static const UINT32 s_mapped_ram_types[] = {
    EfiConventionalMemory,
    EfiLoaderCode,
    EfiLoaderData,
    EfiBootServicesCode,
    EfiBootServicesData,
    EfiRuntimeServicesCode,
    EfiRuntimeServicesData,
    EfiACPIReclaimMemory,
    EfiACPIMemoryNVS,
    EfiPersistentMemory
};

static UINT8 checksum_is_valid(const UINT8 *bytes, UINT32 length)
{
    UINT8 checksum;
    UINT32 index;

    checksum = 0U;

    for (index = 0; index < length; ++index) {
        checksum = (UINT8)(checksum + bytes[index]);
    }

    return (checksum == 0U) ? 1U : 0U;
}

static UINT8 signature_matches(const UINT8 *signature, const char *expected, UINT32 length)
{
    UINT32 index;

    for (index = 0; index < length; ++index) {
        if (signature[index] != (UINT8)expected[index]) {
            return 0U;
        }
    }

    return 1U;
}

static UINT8 memory_type_is_mapped_ram(UINT32 memory_type)
{
    UINTN index;

    for (index = 0; index < sizeof(s_mapped_ram_types) / sizeof(s_mapped_ram_types[0]); ++index) {
        if (memory_type == s_mapped_ram_types[index]) {
            return 1U;
        }
    }

    return 0U;
}

static UINT8 physical_range_is_mapped_ram(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    UINT64 physical_address,
    UINT64 size_bytes)
{
    const UINT8 *descriptor_base;
    const EFI_MEMORY_DESCRIPTOR *descriptor;
    UINT64 range_end;
    UINT64 region_size;
    UINT64 region_end;
    UINT32 index;

    if (size_bytes == 0ULL || size_bytes > (~0ULL - physical_address)) {
        return 0U;
    }

    range_end = physical_address + size_bytes;
    descriptor_base = (const UINT8 *)(UINTN)ghost_vmm_physical_to_direct(
        vmm_context,
        boot_info->memory_map.physical_address);

    if (descriptor_base == (VOID *)0 ||
        boot_info->memory_map.descriptor_size < sizeof(EFI_MEMORY_DESCRIPTOR) ||
        (UINT64)boot_info->memory_map.descriptor_count >
            boot_info->memory_map.size_bytes / boot_info->memory_map.descriptor_size) {
        return 0U;
    }

    for (index = 0; index < boot_info->memory_map.descriptor_count; ++index) {
        descriptor = (const EFI_MEMORY_DESCRIPTOR *)(
            descriptor_base + (UINT64)index * boot_info->memory_map.descriptor_size);

        if (!memory_type_is_mapped_ram(descriptor->type) ||
            descriptor->number_of_pages >
                ((~0ULL - descriptor->physical_start) / GHOST_VMM_PAGE_SIZE)) {
            continue;
        }

        region_size = descriptor->number_of_pages * GHOST_VMM_PAGE_SIZE;
        region_end = descriptor->physical_start + region_size;

        if (physical_address >= descriptor->physical_start && range_end <= region_end) {
            return 1U;
        }
    }

    return 0U;
}

static const UINT8 *physical_pointer(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    UINT64 physical_address,
    UINT64 size_bytes)
{
    if (!physical_range_is_mapped_ram(boot_info, vmm_context, physical_address, size_bytes)) {
        return (const UINT8 *)0;
    }

    return (const UINT8 *)(UINTN)ghost_vmm_physical_to_direct(
        vmm_context,
        physical_address);
}

static UINT32 read_u32_unaligned(const UINT8 *bytes)
{
    return (UINT32)bytes[0] |
           ((UINT32)bytes[1] << 8U) |
           ((UINT32)bytes[2] << 16U) |
           ((UINT32)bytes[3] << 24U);
}

static UINT16 read_u16_unaligned(const UINT8 *bytes)
{
    return (UINT16)((UINT16)bytes[0] | ((UINT16)bytes[1] << 8U));
}

static UINT64 read_u64_unaligned(const UINT8 *bytes)
{
    return (UINT64)read_u32_unaligned(bytes) |
           ((UINT64)read_u32_unaligned(bytes + 4U) << 32U);
}

static const GhostAcpiSdtHeader_t *validated_sdt(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    UINT64 physical_address)
{
    const GhostAcpiSdtHeader_t *header;

    header = (const GhostAcpiSdtHeader_t *)physical_pointer(
        boot_info,
        vmm_context,
        physical_address,
        sizeof(GhostAcpiSdtHeader_t));

    if (header == (VOID *)0 ||
        header->length < sizeof(GhostAcpiSdtHeader_t) ||
        header->length > GHOST_ACPI_MAX_TABLE_SIZE) {
        return (const GhostAcpiSdtHeader_t *)0;
    }

    header = (const GhostAcpiSdtHeader_t *)physical_pointer(
        boot_info,
        vmm_context,
        physical_address,
        header->length);

    if (header == (VOID *)0 || !checksum_is_valid((const UINT8 *)header, header->length)) {
        return (const GhostAcpiSdtHeader_t *)0;
    }

    return header;
}

static UINT32 parse_madt_entries(const GhostAcpiMadtHeader_t *madt, GhostAcpiMadtInfo_t *madt_out)
{
    const UINT8 *entry;
    UINT32 offset;
    UINT32 remaining;
    UINT8 entry_type;
    UINT8 entry_length;

    madt_out->local_apic_physical_address = madt->local_apic_physical_address;
    madt_out->processor_count = 0U;
    madt_out->ioapic_count = 0U;
    madt_out->interrupt_override_count = 0U;
    offset = sizeof(GhostAcpiMadtHeader_t);

    while (offset < madt->header.length) {
        remaining = madt->header.length - offset;

        if (remaining < 2U) {
            return GHOST_ACPI_ERROR_INVALID;
        }

        entry = (const UINT8 *)madt + offset;
        entry_type = entry[0];
        entry_length = entry[1];

        if (entry_length < 2U || entry_length > remaining) {
            return GHOST_ACPI_ERROR_INVALID;
        }

        if (entry_type == 0U) {
            if (entry_length < 8U) {
                return GHOST_ACPI_ERROR_INVALID;
            }

            if ((read_u32_unaligned(entry + 4U) & 0x3U) != 0U) {
                ++madt_out->processor_count;
            }
        }
        else if (entry_type == 1U) {
            GhostAcpiIoApicInfo_t *ioapic;

            if (entry_length < 12U || madt_out->ioapic_count >= GHOST_ACPI_MAX_IOAPICS) {
                return GHOST_ACPI_ERROR_UNSUPPORTED;
            }

            ioapic = &madt_out->ioapics[madt_out->ioapic_count++];
            ioapic->id = entry[2];
            ioapic->physical_address = read_u32_unaligned(entry + 4U);
            ioapic->global_system_interrupt_base = read_u32_unaligned(entry + 8U);
        }
        else if (entry_type == 2U) {
            GhostAcpiInterruptOverride_t *override;

            if (entry_length < 10U ||
                madt_out->interrupt_override_count >= GHOST_ACPI_MAX_INTERRUPT_OVERRIDES) {
                return GHOST_ACPI_ERROR_UNSUPPORTED;
            }

            override = &madt_out->interrupt_overrides[madt_out->interrupt_override_count++];
            override->bus = entry[2];
            override->source_irq = entry[3];
            override->global_system_interrupt = read_u32_unaligned(entry + 4U);
            override->flags = read_u16_unaligned(entry + 8U);
        }
        else if (entry_type == 5U) {
            if (entry_length < 12U) {
                return GHOST_ACPI_ERROR_INVALID;
            }

            madt_out->local_apic_physical_address = read_u64_unaligned(entry + 4U);
        }
        else if (entry_type == 9U) {
            if (entry_length < 16U) {
                return GHOST_ACPI_ERROR_INVALID;
            }

            if ((read_u32_unaligned(entry + 8U) & 0x3U) != 0U) {
                ++madt_out->processor_count;
            }
        }

        offset += entry_length;
    }

    if (madt_out->local_apic_physical_address == 0ULL ||
        madt_out->ioapic_count == 0U ||
        madt_out->processor_count == 0U) {
        return GHOST_ACPI_ERROR_UNSUPPORTED;
    }

    return GHOST_ACPI_SUCCESS;
}

static UINT32 find_acpi_table_in_root(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    UINT64 root_physical_address,
    UINT32 root_entry_size,
    const char *signature,
    const GhostAcpiSdtHeader_t **table_out)
{
    const GhostAcpiSdtHeader_t *root_table;
    const GhostAcpiSdtHeader_t *candidate;
    const UINT8 *root_entries;
    UINT64 candidate_physical_address;
    UINT32 entry_bytes;
    UINT32 entry_count;
    UINT32 index;

    root_table = validated_sdt(boot_info, vmm_context, root_physical_address);

    if (root_table == (VOID *)0) {
        return GHOST_ACPI_ERROR_INVALID;
    }

    if ((root_entry_size == sizeof(UINT64) && !signature_matches(root_table->signature, "XSDT", 4U)) ||
        (root_entry_size == sizeof(UINT32) && !signature_matches(root_table->signature, "RSDT", 4U))) {
        return GHOST_ACPI_ERROR_INVALID;
    }

    entry_bytes = root_table->length - (UINT32)sizeof(GhostAcpiSdtHeader_t);

    if (entry_bytes % root_entry_size != 0U) {
        return GHOST_ACPI_ERROR_INVALID;
    }

    entry_count = entry_bytes / root_entry_size;
    root_entries = (const UINT8 *)root_table + sizeof(GhostAcpiSdtHeader_t);

    for (index = 0; index < entry_count; ++index) {
        candidate_physical_address = (root_entry_size == sizeof(UINT64))
            ? read_u64_unaligned(root_entries + (UINT64)index * root_entry_size)
            : (UINT64)read_u32_unaligned(root_entries + (UINT64)index * root_entry_size);
        candidate = validated_sdt(boot_info, vmm_context, candidate_physical_address);

        if (candidate == (VOID *)0) {
            return GHOST_ACPI_ERROR_INVALID;
        }

        if (signature_matches(candidate->signature, signature, 4U)) {
            *table_out = candidate;
            return GHOST_ACPI_SUCCESS;
        }
    }

    return GHOST_ACPI_ERROR_NOT_FOUND;
}

static UINT32 find_acpi_table(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    const char *signature,
    const GhostAcpiSdtHeader_t **table_out)
{
    const GhostAcpiRsdp_t *rsdp;
    UINT64 root_physical_address;
    UINT64 rsdt_physical_address;
    UINT32 root_entry_size;
    UINT32 status;

    if (table_out == (VOID *)0 || signature == (VOID *)0) {
        return GHOST_ACPI_ERROR_INVALID;
    }

    *table_out = (const GhostAcpiSdtHeader_t *)0;

    if (boot_info == (VOID *)0 || vmm_context == (VOID *)0 ||
        (boot_info->flags & GHOST_BOOT_INFO_FLAG_ACPI_VALID) == 0ULL ||
        (boot_info->acpi.flags & GHOST_ACPI_INFO_FLAG_RSDP_VALID) == 0U) {
        return GHOST_ACPI_ERROR_NOT_FOUND;
    }

    rsdp = (const GhostAcpiRsdp_t *)physical_pointer(
        boot_info,
        vmm_context,
        boot_info->acpi.rsdp_physical_address,
        GHOST_ACPI_RSDP_V1_SIZE);

    if (rsdp == (VOID *)0 ||
        !signature_matches(rsdp->signature, "RSD PTR ", 8U) ||
        !checksum_is_valid((const UINT8 *)rsdp, GHOST_ACPI_RSDP_V1_SIZE)) {
        return GHOST_ACPI_ERROR_INVALID;
    }

    rsdt_physical_address = rsdp->rsdt_physical_address;
    root_physical_address = rsdt_physical_address;
    root_entry_size = sizeof(UINT32);

    if (rsdp->revision >= 2U) {
        rsdp = (const GhostAcpiRsdp_t *)physical_pointer(
            boot_info,
            vmm_context,
            boot_info->acpi.rsdp_physical_address,
            GHOST_ACPI_RSDP_V2_SIZE);

        if (rsdp == (VOID *)0 ||
            rsdp->length < GHOST_ACPI_RSDP_V2_SIZE ||
            rsdp->length > 4096U ||
            !physical_range_is_mapped_ram(
                boot_info,
                vmm_context,
                boot_info->acpi.rsdp_physical_address,
                rsdp->length) ||
            !checksum_is_valid((const UINT8 *)rsdp, rsdp->length)) {
            return GHOST_ACPI_ERROR_INVALID;
        }

        if (rsdp->xsdt_physical_address != 0ULL) {
            root_physical_address = rsdp->xsdt_physical_address;
            root_entry_size = sizeof(UINT64);
        }
    }

    status = find_acpi_table_in_root(
        boot_info,
        vmm_context,
        root_physical_address,
        root_entry_size,
        signature,
        table_out);

    if (status != GHOST_ACPI_ERROR_NOT_FOUND || root_entry_size != sizeof(UINT64) ||
        rsdt_physical_address == 0ULL) {
        return status;
    }

    return find_acpi_table_in_root(
        boot_info,
        vmm_context,
        rsdt_physical_address,
        sizeof(UINT32),
        signature,
        table_out);
}

UINT32 ghost_acpi_parse_madt(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    GhostAcpiMadtInfo_t *madt_out)
{
    const GhostAcpiSdtHeader_t *table;
    const GhostAcpiMadtHeader_t *madt;
    UINT32 status;

    if (madt_out == (VOID *)0) {
        return GHOST_ACPI_ERROR_INVALID;
    }

    status = find_acpi_table(boot_info, vmm_context, "APIC", &table);

    if (status != GHOST_ACPI_SUCCESS) {
        return status;
    }

    if (table->length < sizeof(GhostAcpiMadtHeader_t)) {
        return GHOST_ACPI_ERROR_INVALID;
    }

    madt = (const GhostAcpiMadtHeader_t *)table;
    return parse_madt_entries(madt, madt_out);
}

UINT32 ghost_acpi_parse_mcfg(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    GhostAcpiMcfgInfo_t *mcfg_out)
{
    const GhostAcpiSdtHeader_t *table;
    const GhostAcpiMcfgAllocationEntry_t *entry;
    GhostAcpiMcfgAllocation_t *allocation;
    UINT64 bus_count;
    UINT64 range_size;
    UINT32 offset;
    UINT32 status;

    if (mcfg_out == (VOID *)0) {
        return GHOST_ACPI_ERROR_INVALID;
    }

    mcfg_out->allocation_count = 0U;
    status = find_acpi_table(boot_info, vmm_context, "MCFG", &table);

    if (status != GHOST_ACPI_SUCCESS) {
        return status;
    }

    if (table->length < GHOST_ACPI_MCFG_FIXED_SIZE ||
        (table->length - GHOST_ACPI_MCFG_FIXED_SIZE) % GHOST_ACPI_MCFG_ALLOCATION_SIZE != 0U) {
        return GHOST_ACPI_ERROR_INVALID;
    }

    offset = GHOST_ACPI_MCFG_FIXED_SIZE;

    while (offset < table->length) {
        if (mcfg_out->allocation_count >= GHOST_ACPI_MAX_MCFG_ALLOCATIONS) {
            return GHOST_ACPI_ERROR_UNSUPPORTED;
        }

        entry = (const GhostAcpiMcfgAllocationEntry_t *)((const UINT8 *)table + offset);

        if (entry->start_bus > entry->end_bus ||
            entry->base_address == 0ULL ||
            entry->reserved != 0U ||
            (entry->base_address & ((1ULL << 20U) - 1ULL)) != 0ULL) {
            return GHOST_ACPI_ERROR_INVALID;
        }

        bus_count = (UINT64)entry->end_bus - entry->start_bus + 1ULL;
        range_size = bus_count << 20U;

        if (range_size > (~0ULL - entry->base_address)) {
            return GHOST_ACPI_ERROR_INVALID;
        }

        allocation = &mcfg_out->allocations[mcfg_out->allocation_count++];
        allocation->base_address = entry->base_address;
        allocation->segment_group = entry->segment_group;
        allocation->start_bus = entry->start_bus;
        allocation->end_bus = entry->end_bus;
        offset += GHOST_ACPI_MCFG_ALLOCATION_SIZE;
    }

    return (mcfg_out->allocation_count == 0U)
        ? GHOST_ACPI_ERROR_NOT_FOUND
        : GHOST_ACPI_SUCCESS;
}

static UINT32 parse_dmar_device_scopes(
    const UINT8 *entry,
    UINT32 entry_length,
    GhostAcpiDmarUnit_t *unit)
{
    const UINT8 *scope;
    UINT32 scope_length;
    UINT32 path_count;
    UINT32 offset;
    UINT32 path_index;

    offset = GHOST_ACPI_DMAR_DRHD_FIXED_SIZE;

    while (offset < entry_length) {
        if (entry_length - offset < GHOST_ACPI_DMAR_SCOPE_FIXED_SIZE) {
            return GHOST_ACPI_ERROR_INVALID;
        }

        scope = entry + offset;
        scope_length = scope[1];

        if (scope_length < GHOST_ACPI_DMAR_SCOPE_FIXED_SIZE ||
            scope_length > entry_length - offset ||
            ((scope_length - GHOST_ACPI_DMAR_SCOPE_FIXED_SIZE) & 1U) != 0U ||
            scope[3] != 0U) {
            return GHOST_ACPI_ERROR_INVALID;
        }

        if (unit->scope_count >= GHOST_ACPI_MAX_DMAR_SCOPES) {
            return GHOST_ACPI_ERROR_UNSUPPORTED;
        }

        path_count = (scope_length - GHOST_ACPI_DMAR_SCOPE_FIXED_SIZE) / 2U;

        if (path_count == 0U || path_count > GHOST_ACPI_MAX_DMAR_PATH || scope[0] == 0U || scope[0] > 5U) {
            return GHOST_ACPI_ERROR_UNSUPPORTED;
        }

        unit->scopes[unit->scope_count].type = scope[0];
        unit->scopes[unit->scope_count].flags = scope[2];
        unit->scopes[unit->scope_count].enumeration_id = scope[4];
        unit->scopes[unit->scope_count].start_bus = scope[5];
        unit->scopes[unit->scope_count].path_count = (UINT8)path_count;

        for (path_index = 0; path_index < path_count; ++path_index) {
            unit->scopes[unit->scope_count].path[path_index].device = scope[
                GHOST_ACPI_DMAR_SCOPE_FIXED_SIZE + path_index * 2U];
            unit->scopes[unit->scope_count].path[path_index].function = scope[
                GHOST_ACPI_DMAR_SCOPE_FIXED_SIZE + path_index * 2U + 1U];

            if (unit->scopes[unit->scope_count].path[path_index].device >= 32U ||
                unit->scopes[unit->scope_count].path[path_index].function >= 8U) {
                return GHOST_ACPI_ERROR_INVALID;
            }
        }

        ++unit->scope_count;
        offset += scope_length;
    }

    return GHOST_ACPI_SUCCESS;
}

UINT32 ghost_acpi_parse_dmar(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    GhostAcpiDmarInfo_t *dmar_out)
{
    const GhostAcpiSdtHeader_t *table;
    const UINT8 *entry;
    GhostAcpiDmarUnit_t *unit;
    UINT64 register_base;
    UINT32 offset;
    UINT32 entry_length;
    UINT16 entry_type;
    UINT32 status;

    if (dmar_out == (VOID *)0) {
        return GHOST_ACPI_ERROR_INVALID;
    }

    dmar_out->unit_count = 0U;
    status = find_acpi_table(boot_info, vmm_context, "DMAR", &table);

    if (status != GHOST_ACPI_SUCCESS) {
        return status;
    }

    if (table->length < GHOST_ACPI_DMAR_FIXED_SIZE) {
        return GHOST_ACPI_ERROR_INVALID;
    }

    dmar_out->flags = ((const UINT8 *)table)[37U];

    if (((const UINT8 *)table)[36U] > 63U || (dmar_out->flags & 0xF0U) != 0U) {
        return GHOST_ACPI_ERROR_UNSUPPORTED;
    }

    dmar_out->host_address_width = (UINT8)(((const UINT8 *)table)[36U] + 1U);

    offset = GHOST_ACPI_DMAR_FIXED_SIZE;

    while (offset < table->length) {
        if (table->length - offset < 4U) {
            return GHOST_ACPI_ERROR_INVALID;
        }

        entry = (const UINT8 *)table + offset;
        entry_type = read_u16_unaligned(entry);
        entry_length = read_u16_unaligned(entry + 2U);

        if (entry_length < 4U || entry_length > table->length - offset) {
            return GHOST_ACPI_ERROR_INVALID;
        }

        if (entry_type == 0U) {
            if (entry_length < GHOST_ACPI_DMAR_DRHD_FIXED_SIZE ||
                dmar_out->unit_count >= GHOST_ACPI_MAX_IOMMU_UNITS) {
                return GHOST_ACPI_ERROR_UNSUPPORTED;
            }

            register_base = read_u64_unaligned(entry + 8U);

            if (register_base == 0ULL ||
                (register_base & (GHOST_VMM_PAGE_SIZE - 1ULL)) != 0ULL ||
                (entry[4U] & 0xFEU) != 0U) {
                return GHOST_ACPI_ERROR_INVALID;
            }

            unit = &dmar_out->units[dmar_out->unit_count];
            unit->register_base = register_base;
            unit->flags = entry[4U];
            unit->register_size = entry[5U];
            unit->segment = read_u16_unaligned(entry + 6U);
            unit->scope_count = 0U;
            status = parse_dmar_device_scopes(entry, entry_length, unit);

            if (status != GHOST_ACPI_SUCCESS) {
                return status;
            }

            ++dmar_out->unit_count;
        }
        else if (entry_type == 1U) {
            return GHOST_ACPI_ERROR_UNSUPPORTED;
        }
        else if (entry_type == 2U || entry_type == 5U || entry_type == 6U) {
            if (entry_length < 8U) {
                return GHOST_ACPI_ERROR_INVALID;
            }
        }
        else if (entry_type == 3U) {
            if (entry_length < 20U) {
                return GHOST_ACPI_ERROR_INVALID;
            }
        }
        else if (entry_type == 4U) {
            if (entry_length < 9U) {
                return GHOST_ACPI_ERROR_INVALID;
            }
        }
        else {
            return GHOST_ACPI_ERROR_UNSUPPORTED;
        }

        offset += entry_length;
    }

    return (dmar_out->unit_count == 0U)
        ? GHOST_ACPI_ERROR_UNSUPPORTED
        : GHOST_ACPI_SUCCESS;
}

static UINT32 parse_ivhd_device_entries(
    const UINT8 *entry,
    UINT32 offset,
    UINT32 entry_length,
    GhostAcpiIvrsUnit_t *unit)
{
    UINT32 device_entry_length;
    UINT32 length_encoding;
    UINT8 device_entry_type;
    GhostAcpiIvrsDeviceEntry_t *device_entry;

    while (offset < entry_length) {
        if (entry_length - offset < 4U) {
            return GHOST_ACPI_ERROR_INVALID;
        }

        device_entry_type = entry[offset];

        if (device_entry_type == 0xF0U) {
            return GHOST_ACPI_ERROR_UNSUPPORTED;
        }

        length_encoding = (device_entry_type >> 6U) & 0x3U;

        if (length_encoding > 1U) {
            return GHOST_ACPI_ERROR_UNSUPPORTED;
        }

        device_entry_length = 4U << length_encoding;

        if (device_entry_length > entry_length - offset) {
            return GHOST_ACPI_ERROR_INVALID;
        }

        if (unit->device_entry_count >= GHOST_ACPI_MAX_IVRS_DEVICE_ENTRIES) {
            return GHOST_ACPI_ERROR_UNSUPPORTED;
        }

        if ((device_entry_length == 4U && device_entry_type > 4U) ||
            (device_entry_length == 8U &&
             !(device_entry_type == 64U || device_entry_type == 65U ||
               device_entry_type == 66U || device_entry_type == 67U ||
               device_entry_type == 70U || device_entry_type == 71U ||
               device_entry_type == 72U))) {
            return GHOST_ACPI_ERROR_UNSUPPORTED;
        }

        device_entry = &unit->device_entries[unit->device_entry_count++];
        device_entry->extended_data = 0U;
        device_entry->used_device_id = 0U;
        device_entry->handle = 0U;
        device_entry->variety = 0U;
        device_entry->type = device_entry_type;
        device_entry->device_id = read_u16_unaligned(entry + offset + 1U);
        device_entry->data_setting = entry[offset + 3U];

        if (device_entry_type == 1U) {
            unit->includes_all_devices = 1U;
        }
        else if (device_entry_type == 66U || device_entry_type == 67U) {
            device_entry->used_device_id = read_u16_unaligned(entry + offset + 4U);
        }
        else if (device_entry_type == 70U || device_entry_type == 71U) {
            device_entry->extended_data = read_u32_unaligned(entry + offset + 4U);
        }
        else if (device_entry_type == 72U) {
            device_entry->handle = entry[offset + 4U];
            device_entry->used_device_id = read_u16_unaligned(entry + offset + 5U);
            device_entry->variety = entry[offset + 7U];
        }

        offset += device_entry_length;
    }

    return GHOST_ACPI_SUCCESS;
}

UINT32 ghost_acpi_parse_ivrs(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    GhostAcpiIvrsInfo_t *ivrs_out)
{
    const GhostAcpiSdtHeader_t *table;
    const UINT8 *entry;
    GhostAcpiIvrsUnit_t *unit;
    UINT64 register_base;
    UINT32 offset;
    UINT32 entry_length;
    UINT32 fixed_length;
    UINT8 entry_type;
    UINT32 status;

    if (ivrs_out == (VOID *)0) {
        return GHOST_ACPI_ERROR_INVALID;
    }

    ivrs_out->unit_count = 0U;
    status = find_acpi_table(boot_info, vmm_context, "IVRS", &table);

    if (status != GHOST_ACPI_SUCCESS) {
        return status;
    }

    if (table->length < GHOST_ACPI_IVRS_FIXED_SIZE || read_u64_unaligned((const UINT8 *)table + 40U) != 0ULL) {
        return GHOST_ACPI_ERROR_INVALID;
    }

    ivrs_out->info = read_u32_unaligned((const UINT8 *)table + 36U);
    offset = GHOST_ACPI_IVRS_FIXED_SIZE;

    while (offset < table->length) {
        if (table->length - offset < GHOST_ACPI_IVRS_HEADER_SIZE) {
            return GHOST_ACPI_ERROR_INVALID;
        }

        entry = (const UINT8 *)table + offset;
        entry_type = entry[0];
        entry_length = read_u16_unaligned(entry + 2U);

        if (entry_length < GHOST_ACPI_IVRS_HEADER_SIZE || entry_length > table->length - offset) {
            return GHOST_ACPI_ERROR_INVALID;
        }

        if (entry_type == 0x10U || entry_type == 0x11U) {
            fixed_length = (entry_type == 0x10U)
                ? GHOST_ACPI_IVRS_IVHD10_FIXED_SIZE
                : GHOST_ACPI_IVRS_IVHD11_FIXED_SIZE;

            if (entry_length < fixed_length || ivrs_out->unit_count >= GHOST_ACPI_MAX_IOMMU_UNITS) {
                return GHOST_ACPI_ERROR_UNSUPPORTED;
            }

            register_base = read_u64_unaligned(entry + 8U);

            if (register_base == 0ULL ||
                (register_base & (GHOST_VMM_PAGE_SIZE - 1ULL)) != 0ULL) {
                return GHOST_ACPI_ERROR_INVALID;
            }

            unit = &ivrs_out->units[ivrs_out->unit_count];
            unit->type = entry_type;
            unit->flags = entry[1U];
            unit->iommu_device_id = read_u16_unaligned(entry + 4U);
            unit->capability_offset = read_u16_unaligned(entry + 6U);
            unit->register_base = register_base;
            unit->segment_group = read_u16_unaligned(entry + 16U);
            unit->info = read_u16_unaligned(entry + 18U);
            unit->feature_reporting = (entry_type == 0x10U)
                ? read_u32_unaligned(entry + 20U)
                : 0U;
            unit->attributes = (entry_type == 0x11U)
                ? read_u32_unaligned(entry + 20U)
                : 0U;
            unit->extended_feature_image = (entry_type == 0x11U)
                ? read_u64_unaligned(entry + 24U)
                : 0ULL;
            unit->includes_all_devices = 0U;
            unit->device_entry_count = 0U;

            if (entry_type == 0x11U && read_u64_unaligned(entry + 32U) != 0ULL) {
                return GHOST_ACPI_ERROR_INVALID;
            }

            status = parse_ivhd_device_entries(entry, fixed_length, entry_length, unit);

            if (status != GHOST_ACPI_SUCCESS) {
                return status;
            }

            ++ivrs_out->unit_count;
        }
        else if (entry_type == 0x20U || entry_type == 0x21U || entry_type == 0x22U) {
            UINT64 range_start;
            UINT64 range_length;

            if (entry_length < GHOST_ACPI_IVRS_IVMD_FIXED_SIZE) {
                return GHOST_ACPI_ERROR_INVALID;
            }

            range_start = read_u64_unaligned(entry + 16U);
            range_length = read_u64_unaligned(entry + 24U);

            if (range_length == 0ULL || range_length > (~0ULL - range_start)) {
                return GHOST_ACPI_ERROR_INVALID;
            }
        }
        else if (entry_type == 0x40U) {
            return GHOST_ACPI_ERROR_UNSUPPORTED;
        }
        else {
            return GHOST_ACPI_ERROR_UNSUPPORTED;
        }

        offset += entry_length;
    }

    return (ivrs_out->unit_count == 0U)
        ? GHOST_ACPI_ERROR_UNSUPPORTED
        : GHOST_ACPI_SUCCESS;
}
