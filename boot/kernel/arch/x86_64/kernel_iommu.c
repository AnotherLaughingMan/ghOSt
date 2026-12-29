#include "ghost_kernel_iommu_internal.h"

#define GHOST_IOMMU_MAX_TRACKED_MAPPINGS 256U

typedef struct {
    GhostIommuDevice_t device;
    UINT64 physical_address;
    UINT64 page_count;
    UINT8 active;
} GhostIommuMapping_t;

static UINT32 s_backend;
static UINT8 s_initialized;
static GhostAcpiDmarInfo_t s_dmar_info;
static GhostAcpiIvrsInfo_t s_ivrs_info;
static UINT32 s_dmar_status;
static UINT32 s_ivrs_status;
static GhostIommuMapping_t s_mappings[GHOST_IOMMU_MAX_TRACKED_MAPPINGS];

static UINT8 devices_match(
    const GhostIommuDevice_t *left,
    const GhostIommuDevice_t *right)
{
    return (left->segment == right->segment &&
            left->bus == right->bus &&
            left->device == right->device &&
            left->function == right->function)
        ? 1U
        : 0U;
}

UINT32 ghost_iommu_initialize(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context)
{
    UINT32 status;

    if (s_initialized != 0U) {
        return GHOST_IOMMU_SUCCESS;
    }

    if (boot_info == (VOID *)0 || vmm_context == (VOID *)0) {
        return GHOST_IOMMU_ERROR_INVALID;
    }

    s_dmar_status = ghost_acpi_parse_dmar(boot_info, vmm_context, &s_dmar_info);
    s_ivrs_status = ghost_acpi_parse_ivrs(boot_info, vmm_context, &s_ivrs_info);

    if (s_dmar_status == GHOST_ACPI_SUCCESS && s_ivrs_status == GHOST_ACPI_SUCCESS) {
        return GHOST_IOMMU_ERROR_CONFLICT;
    }

    if (s_dmar_status == GHOST_ACPI_SUCCESS &&
        s_ivrs_status == GHOST_ACPI_ERROR_NOT_FOUND) {
        if ((s_dmar_info.flags & GHOST_ACPI_DMAR_FLAG_DMA_REMAP_OPT_OUT) != 0U) {
            return GHOST_IOMMU_ERROR_UNSUPPORTED;
        }

        status = ghost_iommu_vtd_initialize(&s_dmar_info, vmm_context);

        if (status != GHOST_IOMMU_SUCCESS) {
            return status;
        }

        s_backend = GHOST_IOMMU_BACKEND_VTD;
    }
    else if (s_ivrs_status == GHOST_ACPI_SUCCESS &&
             s_dmar_status == GHOST_ACPI_ERROR_NOT_FOUND) {
        status = ghost_iommu_amdvi_initialize(&s_ivrs_info, vmm_context);

        if (status != GHOST_IOMMU_SUCCESS) {
            return status;
        }

        s_backend = GHOST_IOMMU_BACKEND_AMDVI;
    }
    else if (s_dmar_status == GHOST_ACPI_ERROR_NOT_FOUND &&
             s_ivrs_status == GHOST_ACPI_ERROR_NOT_FOUND) {
        return GHOST_IOMMU_ERROR_NOT_FOUND;
    }
    else {
        return GHOST_IOMMU_ERROR_UNSUPPORTED;
    }

    s_initialized = 1U;
    return GHOST_IOMMU_SUCCESS;
}

UINT32 ghost_iommu_map_identity_pages(
    const GhostIommuDevice_t *device,
    UINT64 physical_address,
    UINT64 page_count,
    UINT32 permissions)
{
    UINT64 range_end;
    UINT64 existing_range_end;
    UINT32 free_mapping_index;
    UINT32 mapping_index;
    UINT32 status;

    if (s_initialized == 0U) {
        return GHOST_IOMMU_ERROR_NOT_INITIALIZED;
    }

    if (device == (VOID *)0 ||
        physical_address == 0ULL ||
        (physical_address & (GHOST_VMM_PAGE_SIZE - 1ULL)) != 0ULL ||
        page_count == 0ULL ||
        page_count > ((~0ULL - physical_address) / GHOST_VMM_PAGE_SIZE) ||
        permissions == 0U ||
        (permissions & ~(GHOST_IOMMU_DMA_READ | GHOST_IOMMU_DMA_WRITE)) != 0U ||
        device->device >= 32U || device->function >= 8U) {
        return GHOST_IOMMU_ERROR_INVALID;
    }

    range_end = physical_address + page_count * GHOST_VMM_PAGE_SIZE;
    free_mapping_index = GHOST_IOMMU_MAX_TRACKED_MAPPINGS;

    for (mapping_index = 0; mapping_index < GHOST_IOMMU_MAX_TRACKED_MAPPINGS; ++mapping_index) {
        if (s_mappings[mapping_index].active == 0U) {
            if (free_mapping_index == GHOST_IOMMU_MAX_TRACKED_MAPPINGS) {
                free_mapping_index = mapping_index;
            }

            continue;
        }

        if (devices_match(&s_mappings[mapping_index].device, device) == 0U) {
            continue;
        }

        existing_range_end = s_mappings[mapping_index].physical_address +
            s_mappings[mapping_index].page_count * GHOST_VMM_PAGE_SIZE;

        if (physical_address < existing_range_end &&
            s_mappings[mapping_index].physical_address < range_end) {
            return GHOST_IOMMU_ERROR_CONFLICT;
        }
    }

    if (free_mapping_index == GHOST_IOMMU_MAX_TRACKED_MAPPINGS) {
        return GHOST_IOMMU_ERROR_NO_MEMORY;
    }

    if (s_backend == GHOST_IOMMU_BACKEND_VTD) {
        status = ghost_iommu_vtd_map_identity_pages(
            device,
            physical_address,
            page_count,
            permissions);
    }
    else if (s_backend == GHOST_IOMMU_BACKEND_AMDVI) {
        status = ghost_iommu_amdvi_map_identity_pages(
            device,
            physical_address,
            page_count,
            permissions);
    }
    else {
        return GHOST_IOMMU_ERROR_NOT_INITIALIZED;
    }

    if (status != GHOST_IOMMU_SUCCESS) {
        return status;
    }

    s_mappings[free_mapping_index].device = *device;
    s_mappings[free_mapping_index].physical_address = physical_address;
    s_mappings[free_mapping_index].page_count = page_count;
    s_mappings[free_mapping_index].active = 1U;
    return GHOST_IOMMU_SUCCESS;
}

UINT32 ghost_iommu_unmap_identity_pages(
    const GhostIommuDevice_t *device,
    UINT64 physical_address,
    UINT64 page_count)
{
    UINT32 mapping_index;
    UINT32 status;

    if (s_initialized == 0U) {
        return GHOST_IOMMU_ERROR_NOT_INITIALIZED;
    }

    if (device == (VOID *)0 ||
        physical_address == 0ULL ||
        (physical_address & (GHOST_VMM_PAGE_SIZE - 1ULL)) != 0ULL ||
        page_count == 0ULL ||
        page_count > ((~0ULL - physical_address) / GHOST_VMM_PAGE_SIZE) ||
        device->device >= 32U || device->function >= 8U) {
        return GHOST_IOMMU_ERROR_INVALID;
    }

    for (mapping_index = 0; mapping_index < GHOST_IOMMU_MAX_TRACKED_MAPPINGS; ++mapping_index) {
        if (s_mappings[mapping_index].active != 0U &&
            devices_match(&s_mappings[mapping_index].device, device) != 0U &&
            s_mappings[mapping_index].physical_address == physical_address &&
            s_mappings[mapping_index].page_count == page_count) {
            break;
        }
    }

    if (mapping_index == GHOST_IOMMU_MAX_TRACKED_MAPPINGS) {
        return GHOST_IOMMU_ERROR_INVALID;
    }

    if (s_backend == GHOST_IOMMU_BACKEND_VTD) {
        status = ghost_iommu_vtd_unmap_identity_pages(device, physical_address, page_count);
    }
    else if (s_backend == GHOST_IOMMU_BACKEND_AMDVI) {
        status = ghost_iommu_amdvi_unmap_identity_pages(device, physical_address, page_count);
    }
    else {
        return GHOST_IOMMU_ERROR_NOT_INITIALIZED;
    }

    if (status == GHOST_IOMMU_SUCCESS) {
        s_mappings[mapping_index].active = 0U;
    }

    return status;
}

UINT8 ghost_iommu_device_translation_ready(const GhostIommuDevice_t *device)
{
    UINT32 mapping_index;
    UINT8 has_active_mapping;

    if (s_initialized == 0U || device == (VOID *)0) {
        return 0U;
    }

    has_active_mapping = 0U;

    for (mapping_index = 0; mapping_index < GHOST_IOMMU_MAX_TRACKED_MAPPINGS; ++mapping_index) {
        if (s_mappings[mapping_index].active != 0U &&
            devices_match(&s_mappings[mapping_index].device, device) != 0U) {
            has_active_mapping = 1U;
            break;
        }
    }

    if (has_active_mapping == 0U) {
        return 0U;
    }

    if (s_backend == GHOST_IOMMU_BACKEND_VTD) {
        return ghost_iommu_vtd_device_translation_ready(device);
    }

    if (s_backend == GHOST_IOMMU_BACKEND_AMDVI) {
        return ghost_iommu_amdvi_device_translation_ready(device);
    }

    return 0U;
}

UINT32 ghost_iommu_backend_kind(VOID)
{
    return s_backend;
}

UINT32 ghost_iommu_get_acpi_discovery_status(
    UINT32 *dmar_status_out,
    UINT32 *ivrs_status_out)
{
    if (dmar_status_out == (VOID *)0 || ivrs_status_out == (VOID *)0) {
        return GHOST_IOMMU_ERROR_INVALID;
    }

    *dmar_status_out = s_dmar_status;
    *ivrs_status_out = s_ivrs_status;
    return GHOST_IOMMU_SUCCESS;
}
