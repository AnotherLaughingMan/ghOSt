#include "ghost_kernel_acpi.h"
#include "ghost_kernel_pci.h"

#define GHOST_PCI_ECAM_VIRTUAL_BASE 0xFFFF900010000000ULL
#define GHOST_PCI_ECAM_BUS_SIZE 0x100000ULL
#define GHOST_PCI_ECAM_PAGE_COUNT (GHOST_PCI_ECAM_BUS_SIZE / GHOST_VMM_PAGE_SIZE)
#define GHOST_PCI_COMMAND_OFFSET 0x04U
#define GHOST_PCI_HEADER_TYPE_OFFSET 0x0EU
#define GHOST_PCI_BUS_MASTER_ENABLE 0x0004U

static UINT16 pci_read_config_u16(const volatile UINT8 *configuration, UINT32 offset)
{
    return (UINT16)configuration[offset] |
           ((UINT16)configuration[offset + 1U] << 8U);
}

static VOID pci_write_config_u16(
    volatile UINT8 *configuration,
    UINT32 offset,
    UINT16 value)
{
    configuration[offset] = (UINT8)value;
    configuration[offset + 1U] = (UINT8)(value >> 8U);
    __asm__ volatile("mfence" : : : "memory");
}

static UINT32 map_ecam_bus(
    const GhostVmmContext_t *vmm_context,
    UINT64 physical_base,
    UINT32 *mapped_pages_out)
{
    UINT32 status;
    UINT32 page_index;

    *mapped_pages_out = 0U;

    for (page_index = 0; page_index < GHOST_PCI_ECAM_PAGE_COUNT; ++page_index) {
        status = ghost_vmm_map_page(
            vmm_context,
            GHOST_PCI_ECAM_VIRTUAL_BASE + (UINT64)page_index * GHOST_VMM_PAGE_SIZE,
            physical_base + (UINT64)page_index * GHOST_VMM_PAGE_SIZE,
            GHOST_VMM_FLAG_PRESENT |
                GHOST_VMM_FLAG_WRITABLE |
                GHOST_VMM_FLAG_WRITE_THROUGH |
                GHOST_VMM_FLAG_CACHE_DISABLE |
                GHOST_VMM_FLAG_NO_EXECUTE);

        if (status != GHOST_VMM_SUCCESS) {
            return GHOST_PCI_ERROR_VMM;
        }

        ++(*mapped_pages_out);
    }

    return GHOST_PCI_SUCCESS;
}

static UINT32 unmap_ecam_bus(
    const GhostVmmContext_t *vmm_context,
    UINT64 physical_base,
    UINT32 mapped_pages)
{
    UINT64 unmapped_physical_address;
    UINT32 page_index;
    UINT32 status;

    while (mapped_pages > 0U) {
        --mapped_pages;
        page_index = mapped_pages;
        status = ghost_vmm_unmap_page(
            vmm_context,
            GHOST_PCI_ECAM_VIRTUAL_BASE + (UINT64)page_index * GHOST_VMM_PAGE_SIZE,
            &unmapped_physical_address);

        if (status != GHOST_VMM_SUCCESS ||
            unmapped_physical_address != physical_base + (UINT64)page_index * GHOST_VMM_PAGE_SIZE) {
            return GHOST_PCI_ERROR_VMM;
        }
    }

    return GHOST_PCI_SUCCESS;
}

static UINT32 quiesce_mapped_bus(GhostPciQuiesceStats_t *stats)
{
    volatile UINT8 *configuration;
    UINT16 command;
    UINT16 vendor_id;
    UINT8 header_type;
    UINT32 device;
    UINT32 function;
    UINT32 function_limit;

    for (device = 0; device < 32U; ++device) {
        configuration = (volatile UINT8 *)(UINTN)(
            GHOST_PCI_ECAM_VIRTUAL_BASE + (UINT64)device * 8ULL * 4096ULL);
        vendor_id = pci_read_config_u16(configuration, 0U);

        if (vendor_id == 0xFFFFU) {
            continue;
        }

        header_type = configuration[GHOST_PCI_HEADER_TYPE_OFFSET];
        function_limit = ((header_type & 0x80U) != 0U) ? 8U : 1U;

        for (function = 0; function < function_limit; ++function) {
            configuration = (volatile UINT8 *)(UINTN)(
                GHOST_PCI_ECAM_VIRTUAL_BASE +
                ((UINT64)device * 8ULL + function) * 4096ULL);
            vendor_id = pci_read_config_u16(configuration, 0U);

            if (vendor_id == 0xFFFFU) {
                continue;
            }

            ++stats->functions_seen;
            command = pci_read_config_u16(configuration, GHOST_PCI_COMMAND_OFFSET);

            if ((command & GHOST_PCI_BUS_MASTER_ENABLE) == 0U) {
                continue;
            }

            pci_write_config_u16(
                configuration,
                GHOST_PCI_COMMAND_OFFSET,
                command & (UINT16)~GHOST_PCI_BUS_MASTER_ENABLE);
            command = pci_read_config_u16(configuration, GHOST_PCI_COMMAND_OFFSET);

            if ((command & GHOST_PCI_BUS_MASTER_ENABLE) != 0U) {
                return GHOST_PCI_ERROR_HARDWARE;
            }

            ++stats->bus_masters_cleared;
        }
    }

    ++stats->buses_scanned;
    return GHOST_PCI_SUCCESS;
}

UINT32 ghost_pci_quiesce_bus_masters(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    GhostPciQuiesceStats_t *stats_out)
{
    GhostAcpiMcfgInfo_t mcfg;
    UINT64 bus_physical_base;
    UINT32 allocation_index;
    UINT32 bus_number;
    UINT32 mapped_pages;
    UINT32 status;

    if (boot_info == (VOID *)0 || vmm_context == (VOID *)0 || stats_out == (VOID *)0) {
        return GHOST_PCI_ERROR_INVALID;
    }

    stats_out->buses_scanned = 0U;
    stats_out->functions_seen = 0U;
    stats_out->bus_masters_cleared = 0U;
    status = ghost_acpi_parse_mcfg(boot_info, vmm_context, &mcfg);

    if (status != GHOST_ACPI_SUCCESS) {
        return (status == GHOST_ACPI_ERROR_NOT_FOUND)
            ? GHOST_PCI_ERROR_NOT_FOUND
            : GHOST_PCI_ERROR_INVALID;
    }

    for (allocation_index = 0; allocation_index < mcfg.allocation_count; ++allocation_index) {
        for (bus_number = mcfg.allocations[allocation_index].start_bus;
             bus_number <= mcfg.allocations[allocation_index].end_bus;
             ++bus_number) {
            bus_physical_base = mcfg.allocations[allocation_index].base_address +
                ((UINT64)(bus_number - mcfg.allocations[allocation_index].start_bus) << 20U);
            status = map_ecam_bus(vmm_context, bus_physical_base, &mapped_pages);

            if (status != GHOST_PCI_SUCCESS) {
                UINT32 unmap_status;

                unmap_status = unmap_ecam_bus(vmm_context, bus_physical_base, mapped_pages);
                return (unmap_status == GHOST_PCI_SUCCESS) ? status : GHOST_PCI_ERROR_VMM;
            }

            status = quiesce_mapped_bus(stats_out);

            if (status != GHOST_PCI_SUCCESS) {
                UINT32 unmap_status;

                unmap_status = unmap_ecam_bus(vmm_context, bus_physical_base, mapped_pages);
                return (unmap_status == GHOST_PCI_SUCCESS) ? status : GHOST_PCI_ERROR_VMM;
            }

            status = unmap_ecam_bus(vmm_context, bus_physical_base, mapped_pages);

            if (status != GHOST_PCI_SUCCESS) {
                return status;
            }
        }
    }

    return GHOST_PCI_SUCCESS;
}

UINT32 ghost_pci_set_bus_master(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    const GhostIommuDevice_t *device,
    UINT8 enabled)
{
    GhostAcpiMcfgInfo_t mcfg;
    const GhostAcpiMcfgAllocation_t *allocation;
    volatile UINT8 *configuration;
    UINT64 bus_physical_base;
    UINT32 allocation_index;
    UINT32 mapped_pages;
    UINT32 status;
    UINT32 unmap_status;
    UINT16 command;

    if (boot_info == (VOID *)0 || vmm_context == (VOID *)0 ||
        device == (VOID *)0 || device->device >= 32U ||
        device->function >= 8U || enabled > 1U) {
        return GHOST_PCI_ERROR_INVALID;
    }

    if (enabled != 0U && !ghost_iommu_device_translation_ready(device)) {
        return GHOST_PCI_ERROR_DMA_ISOLATION;
    }

    status = ghost_acpi_parse_mcfg(boot_info, vmm_context, &mcfg);

    if (status != GHOST_ACPI_SUCCESS) {
        return (status == GHOST_ACPI_ERROR_NOT_FOUND)
            ? GHOST_PCI_ERROR_NOT_FOUND
            : GHOST_PCI_ERROR_INVALID;
    }

    allocation = (const GhostAcpiMcfgAllocation_t *)0;

    for (allocation_index = 0; allocation_index < mcfg.allocation_count; ++allocation_index) {
        if (mcfg.allocations[allocation_index].segment_group == device->segment &&
            device->bus >= mcfg.allocations[allocation_index].start_bus &&
            device->bus <= mcfg.allocations[allocation_index].end_bus) {
            allocation = &mcfg.allocations[allocation_index];
            break;
        }
    }

    if (allocation == (VOID *)0) {
        return GHOST_PCI_ERROR_NOT_FOUND;
    }

    bus_physical_base = allocation->base_address +
        ((UINT64)(device->bus - allocation->start_bus) << 20U);
    status = map_ecam_bus(vmm_context, bus_physical_base, &mapped_pages);

    if (status != GHOST_PCI_SUCCESS) {
        unmap_status = unmap_ecam_bus(vmm_context, bus_physical_base, mapped_pages);
        return (unmap_status == GHOST_PCI_SUCCESS) ? status : GHOST_PCI_ERROR_VMM;
    }

    configuration = (volatile UINT8 *)(UINTN)(
        GHOST_PCI_ECAM_VIRTUAL_BASE +
        ((UINT64)device->device * 8ULL + device->function) * GHOST_VMM_PAGE_SIZE);

    if (pci_read_config_u16(configuration, 0U) == 0xFFFFU) {
        status = GHOST_PCI_ERROR_NOT_FOUND;
    }
    else {
        command = pci_read_config_u16(configuration, GHOST_PCI_COMMAND_OFFSET);
        command = (enabled != 0U)
            ? (command | GHOST_PCI_BUS_MASTER_ENABLE)
            : (command & (UINT16)~GHOST_PCI_BUS_MASTER_ENABLE);
        pci_write_config_u16(configuration, GHOST_PCI_COMMAND_OFFSET, command);
        command = pci_read_config_u16(configuration, GHOST_PCI_COMMAND_OFFSET);

        if (((command & GHOST_PCI_BUS_MASTER_ENABLE) != 0U) != (enabled != 0U)) {
            status = GHOST_PCI_ERROR_HARDWARE;
        }
        else {
            status = GHOST_PCI_SUCCESS;
        }
    }

    unmap_status = unmap_ecam_bus(vmm_context, bus_physical_base, mapped_pages);

    if (unmap_status != GHOST_PCI_SUCCESS) {
        return GHOST_PCI_ERROR_VMM;
    }

    return status;
}
