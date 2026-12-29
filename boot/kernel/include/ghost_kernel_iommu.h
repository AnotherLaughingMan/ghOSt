#pragma once

#include "ghost_kernel_vmm.h"

#define GHOST_IOMMU_SUCCESS 0U
#define GHOST_IOMMU_ERROR_INVALID 1U
#define GHOST_IOMMU_ERROR_NOT_FOUND 2U
#define GHOST_IOMMU_ERROR_UNSUPPORTED 3U
#define GHOST_IOMMU_ERROR_NO_MEMORY 4U
#define GHOST_IOMMU_ERROR_CONFLICT 5U
#define GHOST_IOMMU_ERROR_NOT_INITIALIZED 6U
#define GHOST_IOMMU_ERROR_HARDWARE 7U

#define GHOST_IOMMU_BACKEND_NONE 0U
#define GHOST_IOMMU_BACKEND_VTD 1U
#define GHOST_IOMMU_BACKEND_AMDVI 2U

#define GHOST_IOMMU_DMA_READ 0x01U
#define GHOST_IOMMU_DMA_WRITE 0x02U

typedef struct {
    UINT16 segment;
    UINT8 bus;
    UINT8 device;
    UINT8 function;
} GhostIommuDevice_t;

/* Caller must quiesce PCI Bus Master Enable before enabling translation. */
UINT32 ghost_iommu_initialize(const GhostBootInfo_t *boot_info, const GhostVmmContext_t *vmm_context);

/* Mappings do not enable PCI bus mastering or interrupt remapping. */
/* The caller must own the pages and keep them live until they are unmapped. */
UINT32 ghost_iommu_map_identity_pages(
    const GhostIommuDevice_t *device,
    UINT64 physical_address,
    UINT64 page_count,
    UINT32 permissions);
UINT32 ghost_iommu_unmap_identity_pages(
    const GhostIommuDevice_t *device,
    UINT64 physical_address,
    UINT64 page_count);
/* True only when an active translated context is installed for this function. */
UINT8 ghost_iommu_device_translation_ready(const GhostIommuDevice_t *device);
UINT32 ghost_iommu_backend_kind(VOID);
UINT32 ghost_iommu_get_acpi_discovery_status(UINT32 *dmar_status_out, UINT32 *ivrs_status_out);
