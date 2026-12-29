#pragma once

#include "ghost_kernel_vmm.h"

#define GHOST_ACPI_SUCCESS 0U
#define GHOST_ACPI_ERROR_INVALID 1U
#define GHOST_ACPI_ERROR_NOT_FOUND 2U
#define GHOST_ACPI_ERROR_UNSUPPORTED 3U
#define GHOST_ACPI_MAX_IOAPICS 8U
#define GHOST_ACPI_MAX_INTERRUPT_OVERRIDES 32U
#define GHOST_ACPI_MAX_MCFG_ALLOCATIONS 8U
#define GHOST_ACPI_MAX_IOMMU_UNITS 8U
#define GHOST_ACPI_MAX_DMAR_SCOPES 16U
#define GHOST_ACPI_MAX_DMAR_PATH 8U
#define GHOST_ACPI_MAX_IVRS_DEVICE_ENTRIES 64U
#define GHOST_ACPI_DMAR_FLAG_INTERRUPT_REMAP 0x01U
#define GHOST_ACPI_DMAR_FLAG_X2APIC_OPT_OUT 0x02U
#define GHOST_ACPI_DMAR_FLAG_X2APIC_MODE 0x04U
#define GHOST_ACPI_DMAR_FLAG_DMA_REMAP_OPT_OUT 0x08U

typedef struct {
    UINT8 id;
    UINT64 physical_address;
    UINT32 global_system_interrupt_base;
} GhostAcpiIoApicInfo_t;

typedef struct {
    UINT8 bus;
    UINT8 source_irq;
    UINT16 flags;
    UINT32 global_system_interrupt;
} GhostAcpiInterruptOverride_t;

typedef struct {
    UINT64 local_apic_physical_address;
    UINT32 processor_count;
    UINT32 ioapic_count;
    UINT32 interrupt_override_count;
    GhostAcpiIoApicInfo_t ioapics[GHOST_ACPI_MAX_IOAPICS];
    GhostAcpiInterruptOverride_t interrupt_overrides[GHOST_ACPI_MAX_INTERRUPT_OVERRIDES];
} GhostAcpiMadtInfo_t;

typedef struct {
    UINT64 base_address;
    UINT16 segment_group;
    UINT8 start_bus;
    UINT8 end_bus;
} GhostAcpiMcfgAllocation_t;

typedef struct {
    UINT32 allocation_count;
    GhostAcpiMcfgAllocation_t allocations[GHOST_ACPI_MAX_MCFG_ALLOCATIONS];
} GhostAcpiMcfgInfo_t;

typedef struct {
    UINT8 device;
    UINT8 function;
} GhostAcpiPciPath_t;

typedef struct {
    UINT8 type;
    UINT8 flags;
    UINT8 enumeration_id;
    UINT8 start_bus;
    UINT8 path_count;
    GhostAcpiPciPath_t path[GHOST_ACPI_MAX_DMAR_PATH];
} GhostAcpiDmarScope_t;

typedef struct {
    UINT64 register_base;
    UINT16 segment;
    UINT8 flags;
    UINT8 register_size;
    UINT32 scope_count;
    GhostAcpiDmarScope_t scopes[GHOST_ACPI_MAX_DMAR_SCOPES];
} GhostAcpiDmarUnit_t;

typedef struct {
    UINT8 host_address_width;
    UINT8 flags;
    UINT32 unit_count;
    GhostAcpiDmarUnit_t units[GHOST_ACPI_MAX_IOMMU_UNITS];
} GhostAcpiDmarInfo_t;

typedef struct {
    UINT32 extended_data;
    UINT16 device_id;
    UINT16 used_device_id;
    UINT8 type;
    UINT8 data_setting;
    UINT8 handle;
    UINT8 variety;
} GhostAcpiIvrsDeviceEntry_t;

typedef struct {
    UINT64 register_base;
    UINT64 extended_feature_image;
    UINT32 feature_reporting;
    UINT32 attributes;
    UINT16 iommu_device_id;
    UINT16 segment_group;
    UINT16 capability_offset;
    UINT16 info;
    UINT8 type;
    UINT8 flags;
    UINT8 includes_all_devices;
    UINT32 device_entry_count;
    GhostAcpiIvrsDeviceEntry_t device_entries[GHOST_ACPI_MAX_IVRS_DEVICE_ENTRIES];
} GhostAcpiIvrsUnit_t;

typedef struct {
    UINT32 info;
    UINT32 unit_count;
    GhostAcpiIvrsUnit_t units[GHOST_ACPI_MAX_IOMMU_UNITS];
} GhostAcpiIvrsInfo_t;

UINT32 ghost_acpi_parse_madt(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    GhostAcpiMadtInfo_t *madt_out);
UINT32 ghost_acpi_parse_mcfg(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    GhostAcpiMcfgInfo_t *mcfg_out);
UINT32 ghost_acpi_parse_dmar(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    GhostAcpiDmarInfo_t *dmar_out);
UINT32 ghost_acpi_parse_ivrs(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    GhostAcpiIvrsInfo_t *ivrs_out);
