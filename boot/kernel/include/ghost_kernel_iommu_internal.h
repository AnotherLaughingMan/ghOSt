#pragma once

#include "ghost_kernel_acpi.h"
#include "ghost_kernel_iommu.h"

/* Ready must require an active translated context and at least one live DMA mapping. */
UINT32 ghost_iommu_vtd_initialize(
    const GhostAcpiDmarInfo_t *dmar,
    const GhostVmmContext_t *vmm_context);
UINT32 ghost_iommu_vtd_map_identity_pages(
    const GhostIommuDevice_t *device,
    UINT64 physical_address,
    UINT64 page_count,
    UINT32 permissions);
UINT32 ghost_iommu_vtd_unmap_identity_pages(
    const GhostIommuDevice_t *device,
    UINT64 physical_address,
    UINT64 page_count);
UINT8 ghost_iommu_vtd_device_translation_ready(const GhostIommuDevice_t *device);

UINT32 ghost_iommu_amdvi_initialize(
    const GhostAcpiIvrsInfo_t *ivrs,
    const GhostVmmContext_t *vmm_context);
UINT32 ghost_iommu_amdvi_map_identity_pages(
    const GhostIommuDevice_t *device,
    UINT64 physical_address,
    UINT64 page_count,
    UINT32 permissions);
UINT32 ghost_iommu_amdvi_unmap_identity_pages(
    const GhostIommuDevice_t *device,
    UINT64 physical_address,
    UINT64 page_count);
UINT8 ghost_iommu_amdvi_device_translation_ready(const GhostIommuDevice_t *device);
