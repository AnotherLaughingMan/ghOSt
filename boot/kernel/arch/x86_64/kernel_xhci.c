#include "ghost_kernel_acpi.h"
#include "ghost_kernel_apic.h"
#include "ghost_kernel_console.h"
#include "ghost_kernel_iommu.h"
#include "ghost_kernel_pci.h"
#include "ghost_kernel_xhci.h"
#include "ghost_pmm.h"

#define GHOST_XHCI_ECAM_VIRTUAL_BASE 0xFFFF900000100000ULL
#define GHOST_XHCI_BAR_VIRTUAL_BASE 0xFFFF900000200000ULL
#define GHOST_XHCI_BAR_MAPPED_PAGES 4U
#define GHOST_XHCI_ECAM_BUS_SIZE 0x100000ULL
#define GHOST_XHCI_ECAM_PAGE_COUNT (GHOST_XHCI_ECAM_BUS_SIZE / GHOST_VMM_PAGE_SIZE)
#define GHOST_XHCI_PCI_COMMAND_OFFSET 0x04U
#define GHOST_XHCI_PCI_BAR0_OFFSET 0x10U
#define GHOST_XHCI_PCI_CLASS_OFFSET 0x0BU
#define GHOST_XHCI_PCI_SUBCLASS_OFFSET 0x0AU
#define GHOST_XHCI_PCI_PROG_IF_OFFSET 0x09U
#define GHOST_XHCI_PCI_HEADER_TYPE_OFFSET 0x0EU
#define GHOST_XHCI_PCI_MEMORY_ENABLE 0x0002U
#define GHOST_XHCI_PCI_BUS_MASTER_ENABLE 0x0004U
#define GHOST_XHCI_PCI_INTX_DISABLE 0x0400U
#define GHOST_XHCI_PCI_CLASS_SERIAL_BUS 0x0CU
#define GHOST_XHCI_PCI_SUBCLASS_USB 0x03U
#define GHOST_XHCI_PCI_PROG_IF_XHCI 0x30U
#define GHOST_XHCI_CAP_LENGTH_OFFSET 0x00U
#define GHOST_XHCI_HCSPARAMS1_OFFSET 0x04U
#define GHOST_XHCI_HCSPARAMS2_OFFSET 0x08U
#define GHOST_XHCI_HCCPARAMS1_OFFSET 0x10U
#define GHOST_XHCI_DBOFF_OFFSET 0x14U
#define GHOST_XHCI_RTSOFF_OFFSET 0x18U
#define GHOST_XHCI_USBCMD_OFFSET 0x00U
#define GHOST_XHCI_USBSTS_OFFSET 0x04U
#define GHOST_XHCI_PAGESIZE_OFFSET 0x08U
#define GHOST_XHCI_CRCR_OFFSET 0x18U
#define GHOST_XHCI_DCBAAP_OFFSET 0x30U
#define GHOST_XHCI_CONFIG_OFFSET 0x38U
#define GHOST_XHCI_RUNTIME_INTR0_OFFSET 0x20U
#define GHOST_XHCI_IMAN_OFFSET 0x00U
#define GHOST_XHCI_IMOD_OFFSET 0x04U
#define GHOST_XHCI_ERSTSZ_OFFSET 0x08U
#define GHOST_XHCI_ERSTBA_OFFSET 0x10U
#define GHOST_XHCI_ERDP_OFFSET 0x18U
#define GHOST_XHCI_DOORBELL_COMMAND 0x00U
#define GHOST_XHCI_USBCMD_RUN 0x00000001U
#define GHOST_XHCI_OPERATIONAL_PORTS_OFFSET 0x400U
#define GHOST_XHCI_PORT_REGISTER_STRIDE 0x10U
#define GHOST_XHCI_PORTSC_CONNECTED 0x00000001U
#define GHOST_XHCI_PORTSC_ENABLED 0x00000002U
#define GHOST_XHCI_PORTSC_RESET 0x00000010U
#define GHOST_XHCI_PORTSC_POWER 0x00000200U
#define GHOST_XHCI_PORTSC_SPEED_SHIFT 10U
#define GHOST_XHCI_PORTSC_SPEED_MASK (0x0FU << GHOST_XHCI_PORTSC_SPEED_SHIFT)
#define GHOST_XHCI_PORTSC_CHANGE_MASK 0x007E0000U
#define GHOST_XHCI_PORTSC_RESET_CHANGE 0x00200000U
#define GHOST_XHCI_USBSTS_COMMAND_STOPPED 0x00000001U
#define GHOST_XHCI_USBSTS_NOT_READY 0x00000800U
#define GHOST_XHCI_TRB_CYCLE 0x00000001U
#define GHOST_XHCI_TRB_TOGGLE_CYCLE 0x00000002U
#define GHOST_XHCI_TRB_TYPE_SHIFT 10U
#define GHOST_XHCI_TRB_ENABLE_SLOT 9U
#define GHOST_XHCI_TRB_LINK 6U
#define GHOST_XHCI_TRB_COMMAND_COMPLETION_EVENT 33U
#define GHOST_XHCI_TRB_PORT_STATUS_EVENT 34U
#define GHOST_XHCI_TRB_TRANSFER_EVENT 32U
#define GHOST_XHCI_TRB_SETUP_STAGE 2U
#define GHOST_XHCI_TRB_DATA_STAGE 3U
#define GHOST_XHCI_TRB_STATUS_STAGE 4U
#define GHOST_XHCI_TRB_NORMAL 1U
#define GHOST_XHCI_TRB_TYPE_MASK 0x3FU
#define GHOST_XHCI_TRB_COMPLETION_SHIFT 24U
#define GHOST_XHCI_TRB_SLOT_SHIFT 24U
#define GHOST_XHCI_TRB_ENDPOINT_SHIFT 16U
#define GHOST_XHCI_TRB_IDT 0x00000040U
#define GHOST_XHCI_TRB_CHAIN 0x00000010U
#define GHOST_XHCI_TRB_INTERRUPT_ON_COMPLETION 0x00000020U
#define GHOST_XHCI_TRB_DIRECTION_IN 0x00010000U
#define GHOST_XHCI_TRB_SETUP_TRT_IN (3U << 16U)
#define GHOST_XHCI_TRB_SETUP_TRT_OUT (2U << 16U)
#define GHOST_XHCI_TRB_SETUP_TRT_NONE 0U
#define GHOST_XHCI_RING_TRB_COUNT 256U
#define GHOST_XHCI_POLL_LIMIT 100000000U
#define GHOST_XHCI_USBCMD_RESET 0x00000002U
#define GHOST_XHCI_USBCMD_INTERRUPT_ENABLE 0x00000004U
#define GHOST_XHCI_USBCMD_HOST_SYSTEM_ERROR_ENABLE 0x00000008U
#define GHOST_XHCI_CRCR_RING_CYCLE 0x00000001ULL
#define GHOST_XHCI_CRCR_COMMAND_ABORT 0x00000004ULL
#define GHOST_XHCI_ERDP_EVENT_HANDLER_BUSY 0x00000008ULL
#define GHOST_XHCI_IMAN_INTERRUPT_PENDING 0x00000001U
#define GHOST_XHCI_ERST_SEGMENT_SIZE GHOST_XHCI_RING_TRB_COUNT
#define GHOST_XHCI_TRB_COMPLETION_SUCCESS 1U
#define GHOST_XHCI_TRB_COMPLETION_SHORT_PACKET 13U
#define GHOST_XHCI_USB_DESCRIPTOR_DEVICE 1U
#define GHOST_XHCI_USB_DESCRIPTOR_CONFIGURATION 2U
#define GHOST_XHCI_USB_CLASS_HID 3U
#define GHOST_XHCI_USB_SUBCLASS_BOOT 1U
#define GHOST_XHCI_USB_PROTOCOL_KEYBOARD 1U
#define GHOST_XHCI_USB_REQUEST_GET_DESCRIPTOR 6U
#define GHOST_XHCI_USB_REQUEST_SET_CONFIGURATION 9U
#define GHOST_XHCI_HID_REQUEST_SET_PROTOCOL 0x0BU
#define GHOST_XHCI_HID_PROTOCOL_BOOT 0U
#define GHOST_XHCI_HID_KEYBOARD_ENDPOINT_DCI 3U
#define GHOST_XHCI_USB_KEYBOARD_REPORT_SIZE 8U
#define GHOST_XHCI_MAX_CONFIGURATION_LENGTH 512U

typedef struct {
    UINT64 parameter;
    UINT32 status;
    UINT32 control;
} GhostXhciTrb_t;

typedef struct {
    UINT64 address;
    UINT32 size;
    UINT32 reserved;
} GhostXhciErstEntry_t;

typedef struct {
    UINT64 physical_address;
    UINT64 *virtual_address;
    UINT32 page_order;
    UINT8 mapped;
} GhostXhciDmaRegion_t;

typedef struct {
    volatile UINT8 *configuration;
    UINT16 vendor_id;
    UINT16 device_id;
    UINT8 bus;
    UINT8 device;
    UINT8 function;
} GhostPciXhciFunction_t;

static GhostXhciInfo_t s_xhci_info;
static UINT8 s_xhci_ready;
static UINT8 s_xhci_started;
static UINT8 s_command_cycle;
static UINT8 s_event_cycle;
static UINT16 s_command_enqueue_index;
static UINT16 s_event_dequeue_index;
static UINT16 s_ep0_enqueue_index;
static UINT16 s_keyboard_enqueue_index;
static UINT8 s_slot_id;
static UINT8 s_ep0_cycle;
static UINT8 s_keyboard_cycle;
static UINT8 s_keyboard_transfer_pending;
static UINT8 s_keyboard_poll_logged;
static UINT8 s_keyboard_event_logged;
static UINT8 s_keyboard_poll_tick_valid;
static UINT64 s_keyboard_last_poll_tick;
static UINT8 s_keyboard_previous_report[GHOST_XHCI_USB_KEYBOARD_REPORT_SIZE];
static UINT8 s_keyboard_caps_lock;
static UINT8 s_keyboard_pending_character;
static UINT8 s_keyboard_pending_character_valid;
static UINT64 s_doorbell_offset;
static UINT64 s_runtime_offset;
static volatile UINT8 *s_pci_configuration;
static GhostIommuDevice_t s_iommu_device;
static volatile UINT8 *s_registers;
static GhostXhciDmaRegion_t s_dcbaa_region;
static GhostXhciDmaRegion_t s_command_ring_region;
static GhostXhciDmaRegion_t s_event_ring_region;
static GhostXhciDmaRegion_t s_erst_region;
static GhostXhciDmaRegion_t s_output_context_region;
static GhostXhciDmaRegion_t s_input_context_region;
static GhostXhciDmaRegion_t s_ep0_ring_region;
static GhostXhciDmaRegion_t s_control_buffer_region;
static GhostXhciDmaRegion_t s_keyboard_ring_region;
static GhostXhciDmaRegion_t s_keyboard_report_region;
static GhostXhciTrb_t *s_command_ring;
static GhostXhciTrb_t *s_event_ring;
static GhostXhciTrb_t *s_ep0_ring;
static GhostXhciTrb_t *s_keyboard_ring;
static UINT32 s_context_size;

_Static_assert(sizeof(GhostXhciTrb_t) == 16U, "xHCI TRB layout mismatch");
_Static_assert(sizeof(GhostXhciErstEntry_t) == 16U, "xHCI ERST entry layout mismatch");

static UINT8 read_config_u8(const volatile UINT8 *configuration, UINT32 offset)
{
    return configuration[offset];
}

static UINT16 read_config_u16(const volatile UINT8 *configuration, UINT32 offset)
{
    return (UINT16)configuration[offset] |
           ((UINT16)configuration[offset + 1U] << 8U);
}

static UINT32 read_config_u32(const volatile UINT8 *configuration, UINT32 offset)
{
    return (UINT32)configuration[offset] |
           ((UINT32)configuration[offset + 1U] << 8U) |
           ((UINT32)configuration[offset + 2U] << 16U) |
           ((UINT32)configuration[offset + 3U] << 24U);
}

static UINT32 read_mmio_u32(const volatile UINT8 *registers, UINT32 offset)
{
    return *(const volatile UINT32 *)(const volatile VOID *)(registers + offset);
}

static VOID write_mmio_u32(volatile UINT8 *registers, UINT32 offset, UINT32 value)
{
    *(volatile UINT32 *)(volatile VOID *)(registers + offset) = value;
    __asm__ volatile("mfence" : : : "memory");
}

static VOID write_mmio_u64(volatile UINT8 *registers, UINT32 offset, UINT64 value)
{
    *(volatile UINT64 *)(volatile VOID *)(registers + offset) = value;
    __asm__ volatile("mfence" : : : "memory");
}

static VOID xhci_zero_memory(VOID *memory, UINT64 byte_count)
{
    UINT8 *bytes;
    UINT64 index;

    bytes = (UINT8 *)memory;

    for (index = 0ULL; index < byte_count; ++index) {
        bytes[index] = 0U;
    }
}

static VOID write_config_u16(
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

    for (page_index = 0; page_index < GHOST_XHCI_ECAM_PAGE_COUNT; ++page_index) {
        status = ghost_vmm_map_page(
            vmm_context,
            GHOST_XHCI_ECAM_VIRTUAL_BASE + (UINT64)page_index * GHOST_VMM_PAGE_SIZE,
            physical_base + (UINT64)page_index * GHOST_VMM_PAGE_SIZE,
            GHOST_VMM_FLAG_PRESENT |
                GHOST_VMM_FLAG_WRITABLE |
                GHOST_VMM_FLAG_WRITE_THROUGH |
                GHOST_VMM_FLAG_CACHE_DISABLE |
                GHOST_VMM_FLAG_NO_EXECUTE);

        if (status != GHOST_VMM_SUCCESS) {
            return GHOST_XHCI_ERROR_VMM;
        }

        ++(*mapped_pages_out);
    }

    return GHOST_XHCI_SUCCESS;
}

static UINT32 map_xhci_bar(
    const GhostVmmContext_t *vmm_context,
    UINT64 physical_base,
    UINT32 *mapped_pages_out)
{
    UINT32 page_index;
    UINT32 status;

    *mapped_pages_out = 0U;

    for (page_index = 0U; page_index < GHOST_XHCI_BAR_MAPPED_PAGES; ++page_index) {
        status = ghost_vmm_map_page(
            vmm_context,
            GHOST_XHCI_BAR_VIRTUAL_BASE + (UINT64)page_index * GHOST_VMM_PAGE_SIZE,
            physical_base + (UINT64)page_index * GHOST_VMM_PAGE_SIZE,
            GHOST_VMM_FLAG_PRESENT |
                GHOST_VMM_FLAG_WRITABLE |
                GHOST_VMM_FLAG_WRITE_THROUGH |
                GHOST_VMM_FLAG_CACHE_DISABLE |
                GHOST_VMM_FLAG_NO_EXECUTE);

        if (status != GHOST_VMM_SUCCESS) {
            return GHOST_XHCI_ERROR_VMM;
        }

        ++(*mapped_pages_out);
    }

    return GHOST_XHCI_SUCCESS;
}

static UINT32 unmap_xhci_bar(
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
            GHOST_XHCI_BAR_VIRTUAL_BASE + (UINT64)page_index * GHOST_VMM_PAGE_SIZE,
            &unmapped_physical_address);

        if (status != GHOST_VMM_SUCCESS ||
            unmapped_physical_address != physical_base + (UINT64)page_index * GHOST_VMM_PAGE_SIZE) {
            return GHOST_XHCI_ERROR_VMM;
        }
    }

    return GHOST_XHCI_SUCCESS;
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
            GHOST_XHCI_ECAM_VIRTUAL_BASE + (UINT64)page_index * GHOST_VMM_PAGE_SIZE,
            &unmapped_physical_address);

        if (status != GHOST_VMM_SUCCESS ||
            unmapped_physical_address != physical_base + (UINT64)page_index * GHOST_VMM_PAGE_SIZE) {
            return GHOST_XHCI_ERROR_VMM;
        }
    }

    return GHOST_XHCI_SUCCESS;
}

static UINT32 find_xhci_function(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context,
    GhostPciXhciFunction_t *function_out)
{
    GhostAcpiMcfgInfo_t mcfg;
    const GhostAcpiMcfgAllocation_t *allocation;
    volatile UINT8 *configuration;
    UINT64 ecam_physical_base;
    UINT32 allocation_index;
    UINT32 mapped_pages;
    UINT32 status;
    UINT32 device;
    UINT32 function;
    UINT32 function_limit;
    UINT16 vendor_id;
    UINT8 header_type;
    UINT8 found;

    status = ghost_acpi_parse_mcfg(boot_info, vmm_context, &mcfg);

    if (status != GHOST_ACPI_SUCCESS) {
        return (status == GHOST_ACPI_ERROR_NOT_FOUND)
            ? GHOST_XHCI_ERROR_NOT_FOUND
            : GHOST_XHCI_ERROR_ACPI;
    }

    ecam_physical_base = 0ULL;

    for (allocation_index = 0; allocation_index < mcfg.allocation_count; ++allocation_index) {
        allocation = &mcfg.allocations[allocation_index];

        if (allocation->segment_group == 0U && allocation->start_bus == 0U) {
            ecam_physical_base = allocation->base_address;
            break;
        }
    }

    if (ecam_physical_base == 0ULL) {
        return GHOST_XHCI_ERROR_NOT_FOUND;
    }

    if (ecam_physical_base > (~0ULL - GHOST_XHCI_ECAM_BUS_SIZE)) {
        return GHOST_XHCI_ERROR_ACPI;
    }

    status = map_ecam_bus(vmm_context, ecam_physical_base, &mapped_pages);

    if (status != GHOST_XHCI_SUCCESS) {
        unmap_ecam_bus(vmm_context, ecam_physical_base, mapped_pages);
        return status;
    }

    found = 0U;

    for (device = 0; device < 32U && found == 0U; ++device) {
        configuration = (volatile UINT8 *)(UINTN)(
            GHOST_XHCI_ECAM_VIRTUAL_BASE + (UINT64)device * 8ULL * 4096ULL);
        vendor_id = read_config_u16(configuration, 0U);

        if (vendor_id == 0xFFFFU) {
            continue;
        }

        header_type = read_config_u8(configuration, GHOST_XHCI_PCI_HEADER_TYPE_OFFSET);
        function_limit = ((header_type & 0x80U) != 0U) ? 8U : 1U;

        for (function = 0; function < function_limit; ++function) {
            configuration = (volatile UINT8 *)(UINTN)(
                GHOST_XHCI_ECAM_VIRTUAL_BASE +
                ((UINT64)device * 8ULL + function) * 4096ULL);
            vendor_id = read_config_u16(configuration, 0U);

            if (vendor_id == 0xFFFFU ||
                read_config_u8(configuration, GHOST_XHCI_PCI_CLASS_OFFSET) !=
                    GHOST_XHCI_PCI_CLASS_SERIAL_BUS ||
                read_config_u8(configuration, GHOST_XHCI_PCI_SUBCLASS_OFFSET) !=
                    GHOST_XHCI_PCI_SUBCLASS_USB ||
                read_config_u8(configuration, GHOST_XHCI_PCI_PROG_IF_OFFSET) !=
                    GHOST_XHCI_PCI_PROG_IF_XHCI) {
                continue;
            }

            function_out->configuration = configuration;
            function_out->vendor_id = vendor_id;
            function_out->device_id = read_config_u16(configuration, 2U);
            function_out->bus = 0U;
            function_out->device = (UINT8)device;
            function_out->function = (UINT8)function;
            found = 1U;
            break;
        }
    }

    if (found != 0U) {
        return GHOST_XHCI_SUCCESS;
    }

    status = unmap_ecam_bus(vmm_context, ecam_physical_base, mapped_pages);

    if (status != GHOST_XHCI_SUCCESS) {
        return status;
    }

    return GHOST_XHCI_ERROR_NOT_FOUND;
}

static UINT32 get_bar0_physical_address(
    volatile UINT8 *configuration,
    UINT64 *bar_physical_address_out)
{
    UINT32 bar_low;
    UINT32 bar_high;
    UINT32 memory_type;

    bar_low = read_config_u32(configuration, GHOST_XHCI_PCI_BAR0_OFFSET);

    if ((bar_low & 0x1U) != 0U) {
        return GHOST_XHCI_ERROR_UNSUPPORTED;
    }

    memory_type = (bar_low >> 1U) & 0x3U;

    if (memory_type == 0U) {
        *bar_physical_address_out = (UINT64)(bar_low & 0xFFFFFFF0U);
    }
    else if (memory_type == 2U) {
        bar_high = read_config_u32(configuration, GHOST_XHCI_PCI_BAR0_OFFSET + 4U);
        *bar_physical_address_out = ((UINT64)bar_high << 32U) |
                                    (UINT64)(bar_low & 0xFFFFFFF0U);
    }
    else {
        return GHOST_XHCI_ERROR_UNSUPPORTED;
    }

    return (*bar_physical_address_out != 0ULL)
        ? GHOST_XHCI_SUCCESS
        : GHOST_XHCI_ERROR_UNSUPPORTED;
}

static UINT8 wait_for_register_bits(
    volatile UINT32 *register_address,
    UINT32 mask,
    UINT8 bits_set)
{
    UINT32 attempt;

    for (attempt = 0; attempt < GHOST_XHCI_POLL_LIMIT; ++attempt) {
        if (((*register_address & mask) != 0U) == (bits_set != 0U)) {
            return 1U;
        }

        __asm__ volatile("pause");
    }

    return 0U;
}

static UINT32 reset_controller(
    volatile UINT8 *registers,
    UINT8 capability_length,
    UINT16 *hci_version_out,
    UINT8 *max_ports_out)
{
    volatile UINT32 *usbcmd;
    volatile UINT32 *usbsts;
    UINT32 capability_register;
    UINT32 command;
    UINT32 port_index;
    UINT32 port_status_offset;

    if (capability_length < 0x20U ||
        (capability_length & 0x3U) != 0U ||
        (UINT32)capability_length + 8U > GHOST_VMM_PAGE_SIZE) {
        return GHOST_XHCI_ERROR_UNSUPPORTED;
    }

    capability_register = read_mmio_u32(registers, 0U);
    *hci_version_out = (UINT16)(capability_register >> 16U);
    *max_ports_out = (UINT8)(read_mmio_u32(registers, GHOST_XHCI_HCSPARAMS1_OFFSET) >> 24U);

    if (*hci_version_out < 0x0100U || *max_ports_out == 0U) {
        return GHOST_XHCI_ERROR_UNSUPPORTED;
    }

    if ((UINT32)capability_length + GHOST_XHCI_OPERATIONAL_PORTS_OFFSET +
            (UINT32)(*max_ports_out - 1U) * GHOST_XHCI_PORT_REGISTER_STRIDE + 4U >
        GHOST_XHCI_BAR_MAPPED_PAGES * GHOST_VMM_PAGE_SIZE) {
        return GHOST_XHCI_ERROR_UNSUPPORTED;
    }

    usbcmd = (volatile UINT32 *)(UINTN)(registers + capability_length);
    usbsts = (volatile UINT32 *)(UINTN)(registers + capability_length + 4U);
    command = *usbcmd;

    if ((command & GHOST_XHCI_USBCMD_RUN) != 0U) {
        *usbcmd = command & ~GHOST_XHCI_USBCMD_RUN;
        __asm__ volatile("mfence" : : : "memory");
    }

    if (!wait_for_register_bits(usbsts, GHOST_XHCI_USBSTS_COMMAND_STOPPED, 1U)) {
        return GHOST_XHCI_ERROR_TIMEOUT;
    }

    *usbcmd = (*usbcmd & ~GHOST_XHCI_USBCMD_RUN) | GHOST_XHCI_USBCMD_RESET;
    __asm__ volatile("mfence" : : : "memory");

    if (!wait_for_register_bits(usbcmd, GHOST_XHCI_USBCMD_RESET, 0U) ||
        !wait_for_register_bits(usbsts, GHOST_XHCI_USBSTS_NOT_READY, 0U)) {
        return GHOST_XHCI_ERROR_TIMEOUT;
    }

    s_xhci_info.connected_ports = 0U;
    s_xhci_info.connected_port = 0U;
    s_xhci_info.port_speed = 0U;

    for (port_index = 0U; port_index < *max_ports_out; ++port_index) {
        port_status_offset = (UINT32)capability_length +
            GHOST_XHCI_OPERATIONAL_PORTS_OFFSET +
            port_index * GHOST_XHCI_PORT_REGISTER_STRIDE;

        if ((read_mmio_u32(registers, port_status_offset) & GHOST_XHCI_PORTSC_CONNECTED) != 0U) {
            ++s_xhci_info.connected_ports;

            if (s_xhci_info.connected_port == 0U) {
                s_xhci_info.connected_port = (UINT8)(port_index + 1U);
                s_xhci_info.port_speed = (UINT8)((read_mmio_u32(registers, port_status_offset) &
                    GHOST_XHCI_PORTSC_SPEED_MASK) >> GHOST_XHCI_PORTSC_SPEED_SHIFT);
            }
        }
    }

    return GHOST_XHCI_SUCCESS;
}

static UINT32 allocate_dma_region(GhostXhciDmaRegion_t *region, UINT32 permissions)
{
    UINT64 page_count;
    UINT64 virtual_address;
    UINT32 status;

    if (region == (VOID *)0 || region->page_order != 0U || region->physical_address != 0ULL) {
        return GHOST_XHCI_ERROR_INVALID;
    }

    region->physical_address = ghost_pmm_alloc_page();

    if (region->physical_address == 0ULL) {
        return GHOST_XHCI_ERROR_DMA_MAPPING;
    }

    virtual_address = ghost_vmm_physical_to_direct(
        ghost_vmm_context(),
        region->physical_address);

    if (virtual_address == 0ULL) {
        return GHOST_XHCI_ERROR_DMA_MAPPING;
    }

    region->virtual_address = (UINT64 *)(UINTN)virtual_address;
    region->page_order = 0U;
    region->mapped = 0U;
    page_count = 1ULL;
    xhci_zero_memory(region->virtual_address, GHOST_VMM_PAGE_SIZE);
    status = ghost_iommu_map_identity_pages(
        &s_iommu_device,
        region->physical_address,
        page_count,
        permissions);

    if (status != GHOST_IOMMU_SUCCESS) {
        return GHOST_XHCI_ERROR_DMA_MAPPING;
    }

    region->mapped = 1U;
    return GHOST_XHCI_SUCCESS;
}

static UINT32 try_consume_event(GhostXhciTrb_t *event_out)
{
    volatile UINT8 *interrupter;
    volatile GhostXhciTrb_t *event;
    UINT32 control;

    interrupter = s_registers + s_runtime_offset + GHOST_XHCI_RUNTIME_INTR0_OFFSET;
    event = &s_event_ring[s_event_dequeue_index];
    control = event->control;

    if ((control & GHOST_XHCI_TRB_CYCLE) != s_event_cycle) {
        return GHOST_XHCI_ERROR_NO_EVENT;
    }

    event_out->parameter = event->parameter;
    event_out->status = event->status;
    event_out->control = control;
    __asm__ volatile("mfence" : : : "memory");
    ++s_event_dequeue_index;

    if (s_event_dequeue_index == GHOST_XHCI_RING_TRB_COUNT) {
        s_event_dequeue_index = 0U;
        s_event_cycle ^= 1U;
    }

    write_mmio_u64(
        interrupter,
        GHOST_XHCI_ERDP_OFFSET,
        s_event_ring_region.physical_address +
            (UINT64)s_event_dequeue_index * sizeof(GhostXhciTrb_t) |
            GHOST_XHCI_ERDP_EVENT_HANDLER_BUSY);
    return GHOST_XHCI_SUCCESS;
}

static UINT32 consume_event(GhostXhciTrb_t *event_out)
{
    UINT32 status;
    UINT32 attempt;

    for (attempt = 0U; attempt < GHOST_XHCI_POLL_LIMIT; ++attempt) {
        status = try_consume_event(event_out);

        if (status != GHOST_XHCI_ERROR_NO_EVENT) {
            return status;
        }

        __asm__ volatile("pause" : : : "memory");
    }

    return GHOST_XHCI_ERROR_TIMEOUT;
}

static UINT32 issue_enable_slot(VOID)
{
    volatile UINT8 *doorbell;
    GhostXhciTrb_t completion_event;
    GhostXhciTrb_t *command;
    UINT32 completion_code;
    UINT32 event_type;
    UINT32 status;

    if (s_command_enqueue_index >= GHOST_XHCI_RING_TRB_COUNT - 1U) {
        return GHOST_XHCI_ERROR_COMMAND;
    }

    command = &s_command_ring[s_command_enqueue_index];
    command->parameter = 0ULL;
    command->status = 0U;
    command->control = ((UINT32)GHOST_XHCI_TRB_ENABLE_SLOT << GHOST_XHCI_TRB_TYPE_SHIFT) |
                       ((UINT32)s_command_cycle & GHOST_XHCI_TRB_CYCLE);
    __asm__ volatile("mfence" : : : "memory");
    ++s_command_enqueue_index;
    doorbell = s_registers + s_doorbell_offset;
    write_mmio_u32(doorbell, GHOST_XHCI_DOORBELL_COMMAND, 0U);

    for (;;) {
        status = consume_event(&completion_event);

        if (status != GHOST_XHCI_SUCCESS) {
            return status;
        }

        event_type = (completion_event.control >> GHOST_XHCI_TRB_TYPE_SHIFT) &
                     GHOST_XHCI_TRB_TYPE_MASK;

        if (event_type != GHOST_XHCI_TRB_COMMAND_COMPLETION_EVENT) {
            continue;
        }

        completion_code = completion_event.status >> GHOST_XHCI_TRB_COMPLETION_SHIFT;

        if (completion_code != GHOST_XHCI_TRB_COMPLETION_SUCCESS) {
            return GHOST_XHCI_ERROR_COMMAND;
        }

        s_slot_id = (UINT8)(completion_event.control >> GHOST_XHCI_TRB_SLOT_SHIFT);

        if (s_slot_id == 0U) {
            return GHOST_XHCI_ERROR_COMMAND;
        }

        s_xhci_info.enabled_slots = 1U;
        return GHOST_XHCI_SUCCESS;
    }
}

static UINT32 reset_connected_port(VOID)
{
    volatile UINT8 *port_register;
    volatile UINT8 *operational;
    UINT32 port_status;
    UINT32 write_value;
    UINT32 attempt;

    if (s_xhci_info.connected_port == 0U ||
        s_xhci_info.port_speed == 0U ||
        s_xhci_info.port_speed > 3U) {
        return GHOST_XHCI_ERROR_UNSUPPORTED;
    }

    operational = s_registers + s_xhci_info.capability_length;
    port_register = operational + GHOST_XHCI_OPERATIONAL_PORTS_OFFSET +
                    (UINT32)(s_xhci_info.connected_port - 1U) *
                        GHOST_XHCI_PORT_REGISTER_STRIDE;
    port_status = read_mmio_u32(port_register, 0U);

    if ((port_status & GHOST_XHCI_PORTSC_CONNECTED) == 0U) {
        return GHOST_XHCI_ERROR_DEVICE;
    }

    write_value = (port_status & ~GHOST_XHCI_PORTSC_CHANGE_MASK) |
                  GHOST_XHCI_PORTSC_POWER |
                  GHOST_XHCI_PORTSC_RESET;
    write_mmio_u32(port_register, 0U, write_value);

    for (attempt = 0U; attempt < GHOST_XHCI_POLL_LIMIT; ++attempt) {
        port_status = read_mmio_u32(port_register, 0U);

        if ((port_status & GHOST_XHCI_PORTSC_CONNECTED) == 0U) {
            return GHOST_XHCI_ERROR_DEVICE;
        }

        if ((port_status & GHOST_XHCI_PORTSC_RESET) == 0U &&
            (port_status & GHOST_XHCI_PORTSC_ENABLED) != 0U &&
            (port_status & GHOST_XHCI_PORTSC_RESET_CHANGE) != 0U) {
            return GHOST_XHCI_SUCCESS;
        }

        __asm__ volatile("pause" : : : "memory");
    }

    return GHOST_XHCI_ERROR_TIMEOUT;
}

static UINT32 issue_address_device(VOID)
{
    volatile UINT8 *doorbell;
    GhostXhciTrb_t completion_event;
    GhostXhciTrb_t *command;
    UINT32 *input_context;
    UINT32 *slot_context;
    UINT32 *endpoint_zero_context;
    UINT32 context_stride;
    UINT32 max_packet_size;
    UINT32 completion_code;
    UINT32 event_type;
    UINT32 status;

    if (s_slot_id == 0U || s_xhci_info.connected_port == 0U ||
        s_command_enqueue_index >= GHOST_XHCI_RING_TRB_COUNT - 1U) {
        return GHOST_XHCI_ERROR_INVALID;
    }

    context_stride = s_context_size / sizeof(UINT32);
    input_context = (UINT32 *)s_input_context_region.virtual_address;
    slot_context = input_context + context_stride;
    endpoint_zero_context = input_context + (context_stride * 2U);
    input_context[1U] = 0x3U;

    slot_context[0U] = ((UINT32)s_xhci_info.port_speed << 20U) | (1U << 27U);
    slot_context[1U] = (UINT32)s_xhci_info.connected_port << 16U;
    max_packet_size = (s_xhci_info.port_speed == 3U) ? 64U : 8U;
    endpoint_zero_context[1U] = (3U << 1U) | (4U << 3U) | (max_packet_size << 16U);
    endpoint_zero_context[2U] = (UINT32)s_ep0_ring_region.physical_address |
                                (UINT32)GHOST_XHCI_TRB_CYCLE;
    endpoint_zero_context[3U] = (UINT32)(s_ep0_ring_region.physical_address >> 32U);
    endpoint_zero_context[4U] = 8U;
    ((UINT64 *)s_dcbaa_region.virtual_address)[s_slot_id] =
        s_output_context_region.physical_address;

    command = &s_command_ring[s_command_enqueue_index];
    command->parameter = s_input_context_region.physical_address;
    command->status = 0U;
    command->control = ((UINT32)s_slot_id << GHOST_XHCI_TRB_SLOT_SHIFT) |
                       (11U << GHOST_XHCI_TRB_TYPE_SHIFT) |
                       ((UINT32)s_command_cycle & GHOST_XHCI_TRB_CYCLE);
    __asm__ volatile("mfence" : : : "memory");
    ++s_command_enqueue_index;
    doorbell = s_registers + s_doorbell_offset;
    write_mmio_u32(doorbell, GHOST_XHCI_DOORBELL_COMMAND, 0U);

    for (;;) {
        status = consume_event(&completion_event);

        if (status != GHOST_XHCI_SUCCESS) {
            return status;
        }

        event_type = (completion_event.control >> GHOST_XHCI_TRB_TYPE_SHIFT) &
                     GHOST_XHCI_TRB_TYPE_MASK;

        if (event_type != GHOST_XHCI_TRB_COMMAND_COMPLETION_EVENT) {
            continue;
        }

        completion_code = completion_event.status >> GHOST_XHCI_TRB_COMPLETION_SHIFT;

        if (completion_code != GHOST_XHCI_TRB_COMPLETION_SUCCESS) {
            return GHOST_XHCI_ERROR_COMMAND;
        }

        s_xhci_info.addressed_devices = 1U;
        return GHOST_XHCI_SUCCESS;
    }
}

static UINT32 issue_control_request(
    UINT8 request_type,
    UINT8 request,
    UINT16 value,
    UINT16 index,
    UINT16 length,
    UINT8 *data_buffer,
    UINT16 *actual_length_out)
{
    volatile UINT8 *doorbell;
    GhostXhciTrb_t completion_event;
    GhostXhciTrb_t *trb;
    UINT64 setup_packet;
    UINT32 completion_code;
    UINT32 event_endpoint;
    UINT32 event_slot;
    UINT32 event_type;
    UINT32 setup_transfer_type;
    UINT32 status_direction;
    UINT32 requested_trbs;
    UINT32 actual_length;
    UINT32 status;

    if (s_slot_id == 0U || actual_length_out == (VOID *)0 ||
        (length != 0U && data_buffer == (VOID *)0)) {
        return GHOST_XHCI_ERROR_INVALID;
    }

    requested_trbs = (length == 0U) ? 2U : 3U;

    if ((UINT32)s_ep0_enqueue_index + requested_trbs >= GHOST_XHCI_RING_TRB_COUNT - 1U) {
        return GHOST_XHCI_ERROR_UNSUPPORTED;
    }

    setup_packet = (UINT64)request_type |
                   ((UINT64)request << 8U) |
                   ((UINT64)value << 16U) |
                   ((UINT64)index << 32U) |
                   ((UINT64)length << 48U);
    setup_transfer_type = (length == 0U)
        ? GHOST_XHCI_TRB_SETUP_TRT_NONE
        : ((request_type & 0x80U) != 0U
            ? GHOST_XHCI_TRB_SETUP_TRT_IN
            : GHOST_XHCI_TRB_SETUP_TRT_OUT);
    trb = &s_ep0_ring[s_ep0_enqueue_index++];
    trb->parameter = setup_packet;
    trb->status = 8U;
    trb->control = ((UINT32)GHOST_XHCI_TRB_SETUP_STAGE << GHOST_XHCI_TRB_TYPE_SHIFT) |
                   GHOST_XHCI_TRB_IDT |
                   setup_transfer_type |
                   GHOST_XHCI_TRB_CHAIN |
                   (UINT32)s_ep0_cycle;

    if (length != 0U) {
        trb = &s_ep0_ring[s_ep0_enqueue_index++];
        trb->parameter = s_control_buffer_region.physical_address;
        trb->status = length;
        trb->control = ((UINT32)GHOST_XHCI_TRB_DATA_STAGE << GHOST_XHCI_TRB_TYPE_SHIFT) |
                       GHOST_XHCI_TRB_CHAIN |
                       (UINT32)s_ep0_cycle;

        if ((request_type & 0x80U) != 0U) {
            trb->control |= GHOST_XHCI_TRB_DIRECTION_IN;
        }
    }

    trb = &s_ep0_ring[s_ep0_enqueue_index++];
    trb->parameter = 0ULL;
    trb->status = 0U;
    status_direction = (length == 0U || (request_type & 0x80U) == 0U)
        ? GHOST_XHCI_TRB_DIRECTION_IN
        : 0U;
    trb->control = ((UINT32)GHOST_XHCI_TRB_STATUS_STAGE << GHOST_XHCI_TRB_TYPE_SHIFT) |
                   GHOST_XHCI_TRB_INTERRUPT_ON_COMPLETION |
                   status_direction |
                   (UINT32)s_ep0_cycle;
    __asm__ volatile("mfence" : : : "memory");
    doorbell = s_registers + s_doorbell_offset + (UINT64)s_slot_id * 4ULL;
    write_mmio_u32(doorbell, 0U, 1U);

    for (;;) {
        status = consume_event(&completion_event);

        if (status != GHOST_XHCI_SUCCESS) {
            return status;
        }

        event_type = (completion_event.control >> GHOST_XHCI_TRB_TYPE_SHIFT) &
                     GHOST_XHCI_TRB_TYPE_MASK;

        if (event_type != GHOST_XHCI_TRB_TRANSFER_EVENT) {
            continue;
        }

        event_slot = completion_event.control >> GHOST_XHCI_TRB_SLOT_SHIFT;
        event_endpoint = (completion_event.control >> GHOST_XHCI_TRB_ENDPOINT_SHIFT) & 0x1FU;

        if (event_slot != s_slot_id || event_endpoint != 1U) {
            continue;
        }

        completion_code = completion_event.status >> GHOST_XHCI_TRB_COMPLETION_SHIFT;

        if ((completion_event.status & 0x00FFFFFFU) > length) {
            return GHOST_XHCI_ERROR_DEVICE;
        }

        actual_length = length - (completion_event.status & 0x00FFFFFFU);

        if (completion_code != GHOST_XHCI_TRB_COMPLETION_SUCCESS &&
            completion_code != GHOST_XHCI_TRB_COMPLETION_SHORT_PACKET) {
            return GHOST_XHCI_ERROR_DEVICE;
        }

        if (length != 0U && actual_length != 0U) {
            for (UINT32 byte_index = 0U; byte_index < actual_length; ++byte_index) {
                data_buffer[byte_index] = ((UINT8 *)s_control_buffer_region.virtual_address)[byte_index];
            }
        }

        *actual_length_out = (UINT16)actual_length;
        return GHOST_XHCI_SUCCESS;
    }
}

static UINT32 configure_keyboard_endpoint(VOID)
{
    volatile UINT8 *doorbell;
    GhostXhciTrb_t completion_event;
    GhostXhciTrb_t *command;
    UINT32 *input_context;
    UINT32 *slot_context;
    UINT32 *endpoint_context;
    UINT32 context_stride;
    UINT32 context_words;
    UINT32 interval;
    UINT32 completion_code;
    UINT32 event_type;
    UINT32 status;

    if (s_slot_id == 0U || s_xhci_info.keyboard_endpoint == 0U ||
        s_command_enqueue_index >= GHOST_XHCI_RING_TRB_COUNT - 1U) {
        return GHOST_XHCI_ERROR_INVALID;
    }

    context_stride = s_context_size / sizeof(UINT32);
    context_words = context_stride;
    input_context = (UINT32 *)s_input_context_region.virtual_address;
    slot_context = input_context + context_stride;
    endpoint_context = input_context +
                       (context_stride * (GHOST_XHCI_HID_KEYBOARD_ENDPOINT_DCI + 1U));
    xhci_zero_memory(input_context, GHOST_VMM_PAGE_SIZE);

    for (UINT32 word_index = 0U; word_index < context_words; ++word_index) {
        slot_context[word_index] = ((UINT32 *)s_output_context_region.virtual_address)[
            context_stride + word_index];
    }

    slot_context[0U] = (slot_context[0U] & ~(0x1FU << 27U)) | (3U << 27U);
    input_context[1U] = 0x1U;
    input_context[1U] |= 1U << GHOST_XHCI_HID_KEYBOARD_ENDPOINT_DCI;
    interval = 0U;

    if (s_xhci_info.port_speed == 3U) {
        interval = (s_xhci_info.keyboard_interval > 0U)
            ? (UINT32)s_xhci_info.keyboard_interval - 1U
            : 0U;
    }
    else {
        UINT32 interval_frames;

        interval_frames = s_xhci_info.keyboard_interval;

        while (interval_frames > 1U) {
            interval_frames >>= 1U;
            ++interval;
        }

        interval += 3U;
    }

    if (interval > 15U) {
        return GHOST_XHCI_ERROR_UNSUPPORTED;
    }

    endpoint_context[0U] = interval << 16U;
    endpoint_context[1U] = (3U << 1U) | (7U << 3U) |
                           ((UINT32)s_xhci_info.keyboard_max_packet << 16U);
    endpoint_context[2U] = (UINT32)s_keyboard_ring_region.physical_address |
                           (UINT32)GHOST_XHCI_TRB_CYCLE;
    endpoint_context[3U] = (UINT32)(s_keyboard_ring_region.physical_address >> 32U);
    endpoint_context[4U] = ((UINT32)s_xhci_info.keyboard_max_packet << 16U) |
                           (UINT32)s_xhci_info.keyboard_max_packet;
    __asm__ volatile("mfence" : : : "memory");

    command = &s_command_ring[s_command_enqueue_index];
    command->parameter = s_input_context_region.physical_address;
    command->status = 0U;
    command->control = ((UINT32)s_slot_id << GHOST_XHCI_TRB_SLOT_SHIFT) |
                       (12U << GHOST_XHCI_TRB_TYPE_SHIFT) |
                       ((UINT32)s_command_cycle & GHOST_XHCI_TRB_CYCLE);
    __asm__ volatile("mfence" : : : "memory");
    ++s_command_enqueue_index;
    doorbell = s_registers + s_doorbell_offset;
    write_mmio_u32(doorbell, 0U, 0U);

    for (;;) {
        status = consume_event(&completion_event);

        if (status != GHOST_XHCI_SUCCESS) {
            return status;
        }

        event_type = (completion_event.control >> GHOST_XHCI_TRB_TYPE_SHIFT) &
                     GHOST_XHCI_TRB_TYPE_MASK;

        if (event_type != GHOST_XHCI_TRB_COMMAND_COMPLETION_EVENT ||
            (UINT8)(completion_event.control >> GHOST_XHCI_TRB_SLOT_SHIFT) != s_slot_id) {
            continue;
        }

        completion_code = completion_event.status >> GHOST_XHCI_TRB_COMPLETION_SHIFT;

        if (completion_code != GHOST_XHCI_TRB_COMPLETION_SUCCESS) {
            return GHOST_XHCI_ERROR_COMMAND;
        }

        return GHOST_XHCI_SUCCESS;
    }
}

static UINT32 enumerate_boot_keyboard(VOID)
{
    UINT8 *descriptor;
    UINT16 actual_length;
    UINT16 total_length;
    UINT32 offset;
    UINT32 actual_configuration_length;
    UINT8 current_interface;
    UINT8 keyboard_interface;
    UINT8 keyboard_configuration;
    UINT8 keyboard_endpoint;
    UINT8 keyboard_interval;
    UINT16 keyboard_packet_size;
    UINT8 found_keyboard;
    UINT8 interface_is_boot_keyboard;
    UINT32 status;

    descriptor = (UINT8 *)s_control_buffer_region.virtual_address;
    status = issue_control_request(
        0x80U,
        GHOST_XHCI_USB_REQUEST_GET_DESCRIPTOR,
        (UINT16)(GHOST_XHCI_USB_DESCRIPTOR_DEVICE << 8U),
        0U,
        18U,
        descriptor,
        &actual_length);

    if (status != GHOST_XHCI_SUCCESS || actual_length < 18U ||
        descriptor[0] < 18U || descriptor[1] != GHOST_XHCI_USB_DESCRIPTOR_DEVICE) {
        return GHOST_XHCI_ERROR_DEVICE;
    }

    s_xhci_info.usb_vendor_id = (UINT16)descriptor[8U] | ((UINT16)descriptor[9U] << 8U);
    s_xhci_info.usb_product_id = (UINT16)descriptor[10U] | ((UINT16)descriptor[11U] << 8U);
    s_xhci_info.keyboard_descriptor_valid = 1U;

    status = issue_control_request(
        0x80U,
        GHOST_XHCI_USB_REQUEST_GET_DESCRIPTOR,
        (UINT16)(GHOST_XHCI_USB_DESCRIPTOR_CONFIGURATION << 8U),
        0U,
        9U,
        descriptor,
        &actual_length);

    if (status != GHOST_XHCI_SUCCESS || actual_length < 9U ||
        descriptor[1U] != GHOST_XHCI_USB_DESCRIPTOR_CONFIGURATION) {
        return GHOST_XHCI_ERROR_DEVICE;
    }

    total_length = (UINT16)descriptor[2U] | ((UINT16)descriptor[3U] << 8U);
    keyboard_configuration = descriptor[5U];

    if (total_length < 9U || total_length > GHOST_XHCI_MAX_CONFIGURATION_LENGTH ||
        keyboard_configuration == 0U) {
        return GHOST_XHCI_ERROR_UNSUPPORTED;
    }

    status = issue_control_request(
        0x80U,
        GHOST_XHCI_USB_REQUEST_GET_DESCRIPTOR,
        (UINT16)(GHOST_XHCI_USB_DESCRIPTOR_CONFIGURATION << 8U),
        0U,
        total_length,
        descriptor,
        &actual_length);

    if (status != GHOST_XHCI_SUCCESS || actual_length < 9U) {
        return GHOST_XHCI_ERROR_DEVICE;
    }

    actual_configuration_length = actual_length;
    current_interface = 0U;
    keyboard_interface = 0U;
    keyboard_endpoint = 0U;
    keyboard_interval = 0U;
    keyboard_packet_size = 0U;
    found_keyboard = 0U;
    interface_is_boot_keyboard = 0U;

    for (offset = 0U; offset + 2U <= actual_configuration_length;) {
        UINT8 descriptor_length;
        UINT8 descriptor_type;

        descriptor_length = descriptor[offset];
        descriptor_type = descriptor[offset + 1U];

        if (descriptor_length < 2U || descriptor_length > actual_configuration_length - offset) {
            return GHOST_XHCI_ERROR_DEVICE;
        }

        if (descriptor_type == 4U && descriptor_length >= 9U) {
            current_interface = descriptor[offset + 2U];
            interface_is_boot_keyboard =
                descriptor[offset + 5U] == GHOST_XHCI_USB_CLASS_HID &&
                descriptor[offset + 6U] == GHOST_XHCI_USB_SUBCLASS_BOOT &&
                descriptor[offset + 7U] == GHOST_XHCI_USB_PROTOCOL_KEYBOARD;

            if (interface_is_boot_keyboard != 0U) {
                keyboard_interface = current_interface;
            }
        }
        else if (descriptor_type == 5U && descriptor_length >= 7U &&
                 interface_is_boot_keyboard != 0U &&
                 (descriptor[offset + 2U] & 0x80U) != 0U &&
                 (descriptor[offset + 3U] & 0x3U) == 3U) {
            keyboard_endpoint = descriptor[offset + 2U];
            keyboard_packet_size = (UINT16)descriptor[offset + 4U] |
                                   ((UINT16)descriptor[offset + 5U] << 8U);
            keyboard_interval = descriptor[offset + 6U];
            found_keyboard = 1U;
            break;
        }

        offset += descriptor_length;
    }

    if (found_keyboard == 0U || (keyboard_endpoint & 0x0FU) != 1U ||
        keyboard_packet_size < GHOST_XHCI_USB_KEYBOARD_REPORT_SIZE ||
        keyboard_interval == 0U) {
        return GHOST_XHCI_ERROR_NOT_FOUND;
    }

    status = issue_control_request(
        0x00U,
        GHOST_XHCI_USB_REQUEST_SET_CONFIGURATION,
        keyboard_configuration,
        0U,
        0U,
        (UINT8 *)0,
        &actual_length);

    if (status != GHOST_XHCI_SUCCESS) {
        return status;
    }

    status = issue_control_request(
        0x21U,
        GHOST_XHCI_HID_REQUEST_SET_PROTOCOL,
        GHOST_XHCI_HID_PROTOCOL_BOOT,
        keyboard_interface,
        0U,
        (UINT8 *)0,
        &actual_length);

    if (status != GHOST_XHCI_SUCCESS) {
        return status;
    }

    s_xhci_info.keyboard_configuration = keyboard_configuration;
    s_xhci_info.keyboard_interface = keyboard_interface;
    s_xhci_info.keyboard_endpoint = keyboard_endpoint;
    s_xhci_info.keyboard_interval = keyboard_interval;
    s_xhci_info.keyboard_max_packet = keyboard_packet_size;
    status = configure_keyboard_endpoint();

    if (status == GHOST_XHCI_SUCCESS) {
        s_xhci_info.keyboard_ready = 1U;
    }

    return status;
}

    static UINT32 submit_keyboard_poll(VOID)
    {
        volatile UINT8 *doorbell;
        GhostXhciTrb_t *trb;

        if (s_keyboard_transfer_pending != 0U ||
            s_keyboard_enqueue_index >= GHOST_XHCI_RING_TRB_COUNT - 1U ||
            s_xhci_info.keyboard_ready == 0U) {
            return GHOST_XHCI_ERROR_INVALID;
        }

        trb = &s_keyboard_ring[s_keyboard_enqueue_index++];
        trb->parameter = s_keyboard_report_region.physical_address;
        trb->status = GHOST_XHCI_USB_KEYBOARD_REPORT_SIZE;
        trb->control = ((UINT32)GHOST_XHCI_TRB_NORMAL << GHOST_XHCI_TRB_TYPE_SHIFT) |
                       GHOST_XHCI_TRB_INTERRUPT_ON_COMPLETION |
                       GHOST_XHCI_TRB_DIRECTION_IN |
                       (UINT32)s_keyboard_cycle;
        __asm__ volatile("mfence" : : : "memory");
        doorbell = s_registers + s_doorbell_offset + (UINT64)s_slot_id * 4ULL;
        write_mmio_u32(doorbell, 0U, GHOST_XHCI_HID_KEYBOARD_ENDPOINT_DCI);
        s_keyboard_transfer_pending = 1U;

        if (s_keyboard_poll_logged == 0U) {
            s_keyboard_poll_logged = 1U;
            ghost_kernel_console_write_ascii("kernel_xhci keyboard_interrupt_poll_started report_dma=");
            ghost_kernel_console_write_u64_hex(s_keyboard_report_region.physical_address);
            ghost_kernel_console_write_ascii("\r\n");
        }

        return GHOST_XHCI_SUCCESS;
    }

    static UINT8 keyboard_usage_to_ascii(UINT8 usage, UINT8 shift, UINT8 caps_lock)
    {
        static const char letters[] = "abcdefghijklmnopqrstuvwxyz";
        static const char plain_digits[] = "1234567890";
        static const char shifted_digits[] = "!@#$%^&*()";
        UINT8 alpha_upper;

        if (usage >= 4U && usage <= 29U) {
            alpha_upper = (shift != caps_lock) ? 1U : 0U;
            return (UINT8)letters[usage - 4U] - (alpha_upper != 0U ? 32U : 0U);
        }

        if (usage >= 30U && usage <= 39U) {
            return (UINT8)(shift != 0U
                ? shifted_digits[usage - 30U]
                : plain_digits[usage - 30U]);
        }

        switch (usage) {
        case 40U: return '\r';
        case 42U: return 0x08U;
        case 43U: return '\t';
        case 44U: return ' ';
        case 45U: return (UINT8)(shift ? '_' : '-');
        case 46U: return (UINT8)(shift ? '+' : '=');
        case 47U: return (UINT8)(shift ? '{' : '[');
        case 48U: return (UINT8)(shift ? '}' : ']');
        case 49U: return (UINT8)(shift ? '|' : '\\');
        case 51U: return (UINT8)(shift ? ':' : ';');
        case 52U: return (UINT8)(shift ? '"' : '\'');
        case 53U: return (UINT8)(shift ? '~' : '`');
        case 54U: return (UINT8)(shift ? '<' : ',');
        case 55U: return (UINT8)(shift ? '>' : '.');
        case 56U: return (UINT8)(shift ? '?' : '/');
        default: return 0U;
        }
    }

    static UINT8 decode_keyboard_report(
        const UINT8 *report,
        UINT8 *character_out)
    {
        UINT8 shift;
        UINT8 usage;
        UINT8 character;
        UINT32 report_index;
        UINT32 previous_index;
        UINT8 was_pressed;

        shift = ((report[0] & ((1U << 1U) | (1U << 5U))) != 0U) ? 1U : 0U;

        for (report_index = 2U; report_index < GHOST_XHCI_USB_KEYBOARD_REPORT_SIZE; ++report_index) {
            usage = report[report_index];

            if (usage == 0U) {
                continue;
            }

            if (usage == 1U || usage == 2U || usage == 3U) {
                return 0U;
            }

            was_pressed = 0U;

            for (previous_index = 2U;
                 previous_index < GHOST_XHCI_USB_KEYBOARD_REPORT_SIZE;
                 ++previous_index) {
                if (s_keyboard_previous_report[previous_index] == usage) {
                    was_pressed = 1U;
                    break;
                }
            }

            if (was_pressed != 0U) {
                continue;
            }

            if (usage == 57U) {
                s_keyboard_caps_lock ^= 1U;
                continue;
            }

            character = keyboard_usage_to_ascii(usage, shift, s_keyboard_caps_lock);

            if (character != 0U) {
                *character_out = character;
                return 1U;
            }
        }

        return 0U;
    }

    UINT32 ghost_xhci_keyboard_try_read_char(UINT8 *character_out)
    {
        GhostXhciTrb_t event;
        UINT32 completion_code;
        UINT32 endpoint_id;
        UINT32 event_slot;
        UINT32 event_type;
        UINT32 status;
        UINT8 *report;

        if (character_out == (VOID *)0) {
            return GHOST_XHCI_KEYBOARD_ERROR;
        }

        if (s_xhci_started == 0U || s_xhci_info.keyboard_ready == 0U) {
            return GHOST_XHCI_KEYBOARD_NO_DATA;
        }

        if (s_keyboard_pending_character_valid != 0U) {
            *character_out = s_keyboard_pending_character;
            s_keyboard_pending_character_valid = 0U;
            return GHOST_XHCI_KEYBOARD_SUCCESS;
        }

        if (s_keyboard_transfer_pending == 0U) {
            status = submit_keyboard_poll();

            if (status != GHOST_XHCI_SUCCESS) {
                return GHOST_XHCI_KEYBOARD_ERROR;
            }

            if (ghost_apic_timer_ready() != 0U) {
                s_keyboard_last_poll_tick = ghost_apic_timer_ticks();
                s_keyboard_poll_tick_valid = 1U;
            }

            return GHOST_XHCI_KEYBOARD_NO_DATA;
        }

        if (ghost_apic_timer_ready() != 0U) {
            UINT64 timer_tick;

            timer_tick = ghost_apic_timer_ticks();

            if (s_keyboard_poll_tick_valid != 0U && timer_tick == s_keyboard_last_poll_tick) {
                return GHOST_XHCI_KEYBOARD_NO_DATA;
            }

            s_keyboard_last_poll_tick = timer_tick;
            s_keyboard_poll_tick_valid = 1U;
        }

        for (UINT32 event_count = 0U; event_count < 16U; ++event_count) {
            status = try_consume_event(&event);

            if (status == GHOST_XHCI_ERROR_NO_EVENT) {
                volatile UINT8 *doorbell;

                doorbell = s_registers + s_doorbell_offset + (UINT64)s_slot_id * 4ULL;
                write_mmio_u32(doorbell, 0U, GHOST_XHCI_HID_KEYBOARD_ENDPOINT_DCI);
                return GHOST_XHCI_KEYBOARD_NO_DATA;
            }

            if (status != GHOST_XHCI_SUCCESS) {
                return GHOST_XHCI_KEYBOARD_ERROR;
            }

            event_type = (event.control >> GHOST_XHCI_TRB_TYPE_SHIFT) &
                         GHOST_XHCI_TRB_TYPE_MASK;

            if (s_keyboard_event_logged == 0U) {
                s_keyboard_event_logged = 1U;
                ghost_kernel_console_write_ascii("kernel_xhci polled_event type=");
                ghost_kernel_console_write_u64_decimal(event_type);
                ghost_kernel_console_write_ascii(" slot=");
                ghost_kernel_console_write_u64_decimal(event.control >> GHOST_XHCI_TRB_SLOT_SHIFT);
                ghost_kernel_console_write_ascii(" endpoint=");
                ghost_kernel_console_write_u64_decimal(
                    (event.control >> GHOST_XHCI_TRB_ENDPOINT_SHIFT) & 0x1FU);
                ghost_kernel_console_write_ascii(" code=");
                ghost_kernel_console_write_u64_decimal(
                    event.status >> GHOST_XHCI_TRB_COMPLETION_SHIFT);
                ghost_kernel_console_write_ascii("\r\n");
            }

            if (event_type != GHOST_XHCI_TRB_TRANSFER_EVENT) {
                continue;
            }

            event_slot = event.control >> GHOST_XHCI_TRB_SLOT_SHIFT;
            endpoint_id = (event.control >> GHOST_XHCI_TRB_ENDPOINT_SHIFT) & 0x1FU;

            if (event_slot != s_slot_id || endpoint_id != GHOST_XHCI_HID_KEYBOARD_ENDPOINT_DCI) {
                continue;
            }

            s_keyboard_transfer_pending = 0U;
            completion_code = event.status >> GHOST_XHCI_TRB_COMPLETION_SHIFT;

            if (completion_code != GHOST_XHCI_TRB_COMPLETION_SUCCESS &&
                completion_code != GHOST_XHCI_TRB_COMPLETION_SHORT_PACKET) {
                return GHOST_XHCI_KEYBOARD_ERROR;
            }

            report = (UINT8 *)s_keyboard_report_region.virtual_address;

            if (decode_keyboard_report(report, character_out) != 0U) {
                for (UINT32 byte_index = 0U;
                     byte_index < GHOST_XHCI_USB_KEYBOARD_REPORT_SIZE;
                     ++byte_index) {
                    s_keyboard_previous_report[byte_index] = report[byte_index];
                }

                return GHOST_XHCI_KEYBOARD_SUCCESS;
            }

            for (UINT32 byte_index = 0U;
                 byte_index < GHOST_XHCI_USB_KEYBOARD_REPORT_SIZE;
                 ++byte_index) {
                s_keyboard_previous_report[byte_index] = report[byte_index];
            }

            status = submit_keyboard_poll();
            return (status == GHOST_XHCI_SUCCESS)
                ? GHOST_XHCI_KEYBOARD_NO_DATA
                : GHOST_XHCI_KEYBOARD_ERROR;
        }

        return GHOST_XHCI_KEYBOARD_NO_DATA;
    }

UINT32 ghost_xhci_start(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context)
{
    volatile UINT8 *operational;
    volatile UINT8 *interrupter;
    GhostXhciErstEntry_t *erst_entry;
    GhostXhciTrb_t *link_trb;
    UINT64 hccparams1;
    UINT64 doorbell_offset;
    UINT64 runtime_offset;
    UINT64 scratchpad_count;
    UINT32 configuration;
    UINT32 hcsparams1;
    UINT32 hcsparams2;
    UINT32 hciversion;
    UINT32 pagesize;
    UINT32 operational_status;
    UINT32 command;
    UINT32 status;
    UINT32 page_permissions;

    if (s_xhci_started != 0U) {
        return GHOST_XHCI_SUCCESS;
    }

    if (s_xhci_ready == 0U || boot_info == (VOID *)0 || vmm_context == (VOID *)0 ||
        s_registers == (VOID *)0) {
        return GHOST_XHCI_ERROR_NOT_INITIALIZED;
    }

    hcsparams1 = read_mmio_u32(s_registers, GHOST_XHCI_HCSPARAMS1_OFFSET);
    hcsparams2 = read_mmio_u32(s_registers, GHOST_XHCI_HCSPARAMS2_OFFSET);
    hccparams1 = read_mmio_u32(s_registers, GHOST_XHCI_HCCPARAMS1_OFFSET);
    hciversion = read_mmio_u32(s_registers, 0U) >> 16U;
    scratchpad_count = ((UINT64)(hcsparams2 >> 21U) & 0x1FULL) |
                       (((UINT64)(hcsparams2 >> 27U) & 0x1FULL) << 5U);
    doorbell_offset = (UINT64)read_mmio_u32(s_registers, GHOST_XHCI_DBOFF_OFFSET) & ~0x3ULL;
    runtime_offset = (UINT64)read_mmio_u32(s_registers, GHOST_XHCI_RTSOFF_OFFSET) & ~0x1FULL;

    if ((hccparams1 & (1ULL << 0U)) == 0ULL || scratchpad_count != 0ULL ||
        (read_mmio_u32(s_registers, GHOST_XHCI_CAP_LENGTH_OFFSET) & 0xFFU) !=
            s_xhci_info.capability_length ||
        hciversion < 0x0100U || doorbell_offset == 0ULL || runtime_offset == 0ULL ||
        doorbell_offset + GHOST_XHCI_DOORBELL_COMMAND + 4U >
            GHOST_XHCI_BAR_MAPPED_PAGES * GHOST_VMM_PAGE_SIZE ||
        runtime_offset + GHOST_XHCI_RUNTIME_INTR0_OFFSET + GHOST_XHCI_ERDP_OFFSET + 8U >
            GHOST_XHCI_BAR_MAPPED_PAGES * GHOST_VMM_PAGE_SIZE) {
        return GHOST_XHCI_ERROR_UNSUPPORTED;
    }

    pagesize = read_mmio_u32(s_registers, s_xhci_info.capability_length + GHOST_XHCI_PAGESIZE_OFFSET);

    if ((pagesize & 1U) == 0U) {
        return GHOST_XHCI_ERROR_UNSUPPORTED;
    }

    page_permissions = GHOST_IOMMU_DMA_READ | GHOST_IOMMU_DMA_WRITE;
    status = allocate_dma_region(&s_dcbaa_region, page_permissions);

    if (status == GHOST_XHCI_SUCCESS) {
        status = allocate_dma_region(&s_command_ring_region, page_permissions);
    }

    if (status == GHOST_XHCI_SUCCESS) {
        status = allocate_dma_region(&s_event_ring_region, page_permissions);
    }

    if (status == GHOST_XHCI_SUCCESS) {
        status = allocate_dma_region(&s_erst_region, page_permissions);
    }

    if (status != GHOST_XHCI_SUCCESS) {
        return status;
    }

    s_command_ring = (GhostXhciTrb_t *)s_command_ring_region.virtual_address;
    s_event_ring = (GhostXhciTrb_t *)s_event_ring_region.virtual_address;
    s_dcbaa_region.virtual_address[0] = 0ULL;
    erst_entry = (GhostXhciErstEntry_t *)s_erst_region.virtual_address;
    erst_entry->address = s_event_ring_region.physical_address;
    erst_entry->size = GHOST_XHCI_RING_TRB_COUNT;
    erst_entry->reserved = 0U;
    link_trb = &s_command_ring[GHOST_XHCI_RING_TRB_COUNT - 1U];
    link_trb->parameter = s_command_ring_region.physical_address;
    link_trb->status = 0U;
    link_trb->control = ((UINT32)GHOST_XHCI_TRB_LINK << GHOST_XHCI_TRB_TYPE_SHIFT) |
                        GHOST_XHCI_TRB_TOGGLE_CYCLE |
                        GHOST_XHCI_TRB_CYCLE;
    s_context_size = ((hccparams1 & (1ULL << 2U)) != 0ULL) ? 64U : 32U;

    status = allocate_dma_region(
        &s_output_context_region,
        GHOST_IOMMU_DMA_READ | GHOST_IOMMU_DMA_WRITE);

    if (status == GHOST_XHCI_SUCCESS) {
        status = allocate_dma_region(&s_input_context_region, GHOST_IOMMU_DMA_READ);
    }

    if (status == GHOST_XHCI_SUCCESS) {
        status = allocate_dma_region(&s_ep0_ring_region, GHOST_IOMMU_DMA_READ);
    }

    if (status == GHOST_XHCI_SUCCESS) {
        status = allocate_dma_region(
            &s_control_buffer_region,
            GHOST_IOMMU_DMA_READ | GHOST_IOMMU_DMA_WRITE);
    }

    if (status == GHOST_XHCI_SUCCESS) {
        status = allocate_dma_region(&s_keyboard_ring_region, GHOST_IOMMU_DMA_READ);
    }

    if (status == GHOST_XHCI_SUCCESS) {
        status = allocate_dma_region(
            &s_keyboard_report_region,
            GHOST_IOMMU_DMA_WRITE);
    }

    if (status != GHOST_XHCI_SUCCESS) {
        return status;
    }

    s_ep0_ring = (GhostXhciTrb_t *)s_ep0_ring_region.virtual_address;
    link_trb = &s_ep0_ring[GHOST_XHCI_RING_TRB_COUNT - 1U];
    link_trb->parameter = s_ep0_ring_region.physical_address;
    link_trb->status = 0U;
    link_trb->control = ((UINT32)GHOST_XHCI_TRB_LINK << GHOST_XHCI_TRB_TYPE_SHIFT) |
                        GHOST_XHCI_TRB_TOGGLE_CYCLE |
                        GHOST_XHCI_TRB_CYCLE;
    s_keyboard_ring = (GhostXhciTrb_t *)s_keyboard_ring_region.virtual_address;
    link_trb = &s_keyboard_ring[GHOST_XHCI_RING_TRB_COUNT - 1U];
    link_trb->parameter = s_keyboard_ring_region.physical_address;
    link_trb->status = 0U;
    link_trb->control = ((UINT32)GHOST_XHCI_TRB_LINK << GHOST_XHCI_TRB_TYPE_SHIFT) |
                        GHOST_XHCI_TRB_TOGGLE_CYCLE |
                        GHOST_XHCI_TRB_CYCLE;
    __asm__ volatile("mfence" : : : "memory");

    if (!ghost_iommu_device_translation_ready(&s_iommu_device)) {
        return GHOST_XHCI_ERROR_DMA_MAPPING;
    }

    status = ghost_pci_set_bus_master(boot_info, vmm_context, &s_iommu_device, 1U);

    if (status != GHOST_PCI_SUCCESS) {
        return GHOST_XHCI_ERROR_DMA_MAPPING;
    }

    s_xhci_info.bus_master_enabled = 1U;

    operational = s_registers + s_xhci_info.capability_length;
    operational_status = read_mmio_u32(operational, GHOST_XHCI_USBSTS_OFFSET);

    if ((operational_status & GHOST_XHCI_USBSTS_NOT_READY) != 0U) {
        status = GHOST_XHCI_ERROR_TIMEOUT;
        goto fail_with_bus_master;
    }

    write_mmio_u64(
        operational,
        GHOST_XHCI_DCBAAP_OFFSET,
        s_dcbaa_region.physical_address);
    write_mmio_u64(
        operational,
        GHOST_XHCI_CRCR_OFFSET,
        s_command_ring_region.physical_address | GHOST_XHCI_CRCR_RING_CYCLE);
    configuration = hcsparams1 & 0xFFU;

    if (configuration == 0U) {
        status = GHOST_XHCI_ERROR_UNSUPPORTED;
        goto fail_with_bus_master;
    }

    write_mmio_u32(operational, GHOST_XHCI_CONFIG_OFFSET, configuration);
    interrupter = s_registers + runtime_offset + GHOST_XHCI_RUNTIME_INTR0_OFFSET;
    write_mmio_u32(interrupter, GHOST_XHCI_IMAN_OFFSET, GHOST_XHCI_IMAN_INTERRUPT_PENDING);
    write_mmio_u32(interrupter, GHOST_XHCI_IMOD_OFFSET, 0U);
    write_mmio_u32(interrupter, GHOST_XHCI_ERSTSZ_OFFSET, 1U);
    write_mmio_u64(interrupter, GHOST_XHCI_ERSTBA_OFFSET, s_erst_region.physical_address);
    write_mmio_u64(interrupter, GHOST_XHCI_ERDP_OFFSET, s_event_ring_region.physical_address);
    s_runtime_offset = runtime_offset;
    s_doorbell_offset = doorbell_offset;
    s_command_enqueue_index = 0U;
    s_event_dequeue_index = 0U;
    s_command_cycle = 1U;
    s_event_cycle = 1U;
    s_ep0_enqueue_index = 0U;
    s_ep0_cycle = 1U;
    s_keyboard_enqueue_index = 0U;
    s_keyboard_cycle = 1U;
    s_keyboard_transfer_pending = 0U;
    s_keyboard_caps_lock = 0U;
    s_slot_id = 0U;
    command = read_mmio_u32(operational, GHOST_XHCI_USBCMD_OFFSET);
    command &= ~(GHOST_XHCI_USBCMD_INTERRUPT_ENABLE |
                 GHOST_XHCI_USBCMD_HOST_SYSTEM_ERROR_ENABLE |
                 GHOST_XHCI_USBCMD_RESET);
    command |= GHOST_XHCI_USBCMD_RUN;
    write_mmio_u32(operational, GHOST_XHCI_USBCMD_OFFSET, command);

    for (UINT32 attempt = 0U; attempt < GHOST_XHCI_POLL_LIMIT; ++attempt) {
        operational_status = read_mmio_u32(operational, GHOST_XHCI_USBSTS_OFFSET);

        if ((operational_status & GHOST_XHCI_USBSTS_COMMAND_STOPPED) == 0U) {
            break;
        }

        if (attempt + 1U == GHOST_XHCI_POLL_LIMIT) {
            status = GHOST_XHCI_ERROR_TIMEOUT;
            goto fail_with_bus_master;
        }

        __asm__ volatile("pause" : : : "memory");
    }

    s_xhci_started = 1U;
    status = reset_connected_port();

    if (status != GHOST_XHCI_SUCCESS) {
        s_xhci_started = 0U;
        goto fail_with_bus_master;
    }

    status = issue_enable_slot();

    if (status != GHOST_XHCI_SUCCESS) {
        s_xhci_started = 0U;
        goto fail_with_bus_master;
    }

    status = issue_address_device();

    if (status != GHOST_XHCI_SUCCESS) {
        s_xhci_started = 0U;
        goto fail_with_bus_master;
    }

    status = enumerate_boot_keyboard();

    if (status != GHOST_XHCI_SUCCESS) {
        s_xhci_started = 0U;
        goto fail_with_bus_master;
    }

    s_xhci_info.running = 1U;
    return GHOST_XHCI_SUCCESS;

fail_with_bus_master:
    operational = s_registers + s_xhci_info.capability_length;
    command = read_mmio_u32(operational, GHOST_XHCI_USBCMD_OFFSET);
    write_mmio_u32(operational, GHOST_XHCI_USBCMD_OFFSET, command & ~GHOST_XHCI_USBCMD_RUN);

    if (!wait_for_register_bits(
            (volatile UINT32 *)(volatile VOID *)(operational + GHOST_XHCI_USBSTS_OFFSET),
            GHOST_XHCI_USBSTS_COMMAND_STOPPED,
            1U)) {
        return GHOST_XHCI_ERROR_TIMEOUT;
    }

    if (ghost_pci_set_bus_master(boot_info, vmm_context, &s_iommu_device, 0U) != GHOST_PCI_SUCCESS) {
        return GHOST_XHCI_ERROR_DMA_MAPPING;
    }

    s_xhci_info.bus_master_enabled = 0U;

    return status;
}

UINT32 ghost_xhci_initialize(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context)
{
    GhostPciXhciFunction_t function;
    UINT64 bar_physical_address;
    UINT64 bar_page_physical_address;
    UINT64 bar_offset;
    UINT16 pci_command;
    UINT8 capability_length;
    UINT32 mapped_pages;
    UINT32 status;
    UINT32 unmap_status;
    volatile UINT8 *registers;

    if (s_xhci_ready != 0U) {
        return GHOST_XHCI_SUCCESS;
    }

    if (boot_info == (VOID *)0 || vmm_context == (VOID *)0) {
        return GHOST_XHCI_ERROR_INVALID;
    }

    status = find_xhci_function(boot_info, vmm_context, &function);

    if (status != GHOST_XHCI_SUCCESS) {
        return status;
    }

    pci_command = read_config_u16(function.configuration, GHOST_XHCI_PCI_COMMAND_OFFSET);
    write_config_u16(
        function.configuration,
        GHOST_XHCI_PCI_COMMAND_OFFSET,
        pci_command & (UINT16)~GHOST_XHCI_PCI_BUS_MASTER_ENABLE);
    pci_command = read_config_u16(function.configuration, GHOST_XHCI_PCI_COMMAND_OFFSET);

    if ((pci_command & GHOST_XHCI_PCI_BUS_MASTER_ENABLE) != 0U) {
        return GHOST_XHCI_ERROR_UNSUPPORTED;
    }

    status = get_bar0_physical_address(function.configuration, &bar_physical_address);

    if (status != GHOST_XHCI_SUCCESS) {
        return status;
    }

    bar_page_physical_address = bar_physical_address & ~(GHOST_VMM_PAGE_SIZE - 1ULL);
    bar_offset = bar_physical_address & (GHOST_VMM_PAGE_SIZE - 1ULL);
    status = map_xhci_bar(vmm_context, bar_page_physical_address, &mapped_pages);

    if (status != GHOST_VMM_SUCCESS) {
        unmap_xhci_bar(vmm_context, bar_page_physical_address, mapped_pages);
        return GHOST_XHCI_ERROR_VMM;
    }

    write_config_u16(
        function.configuration,
        GHOST_XHCI_PCI_COMMAND_OFFSET,
        (pci_command & (UINT16)~GHOST_XHCI_PCI_BUS_MASTER_ENABLE) |
            GHOST_XHCI_PCI_MEMORY_ENABLE |
            GHOST_XHCI_PCI_INTX_DISABLE);
    pci_command = read_config_u16(function.configuration, GHOST_XHCI_PCI_COMMAND_OFFSET);

    if ((pci_command & (GHOST_XHCI_PCI_BUS_MASTER_ENABLE | GHOST_XHCI_PCI_MEMORY_ENABLE)) !=
        GHOST_XHCI_PCI_MEMORY_ENABLE) {
        write_config_u16(
            function.configuration,
            GHOST_XHCI_PCI_COMMAND_OFFSET,
            pci_command & (UINT16)~GHOST_XHCI_PCI_BUS_MASTER_ENABLE);
        unmap_status = unmap_xhci_bar(
            vmm_context,
            bar_page_physical_address,
            GHOST_XHCI_BAR_MAPPED_PAGES);

        if (unmap_status != GHOST_XHCI_SUCCESS) {
            return GHOST_XHCI_ERROR_VMM;
        }

        return GHOST_XHCI_ERROR_UNSUPPORTED;
    }

    registers = (volatile UINT8 *)(UINTN)(GHOST_XHCI_BAR_VIRTUAL_BASE + bar_offset);
    capability_length = (UINT8)(read_mmio_u32(registers, GHOST_XHCI_CAP_LENGTH_OFFSET) & 0xFFU);
    status = reset_controller(
        registers,
        capability_length,
        &s_xhci_info.hci_version,
        &s_xhci_info.max_ports);

    if (status != GHOST_XHCI_SUCCESS) {
        write_config_u16(
            function.configuration,
            GHOST_XHCI_PCI_COMMAND_OFFSET,
            pci_command & (UINT16)~GHOST_XHCI_PCI_BUS_MASTER_ENABLE);
        unmap_status = unmap_xhci_bar(
            vmm_context,
            bar_page_physical_address,
            GHOST_XHCI_BAR_MAPPED_PAGES);

        if (unmap_status != GHOST_XHCI_SUCCESS) {
            return GHOST_XHCI_ERROR_VMM;
        }

        return status;
    }

    s_registers = (volatile UINT8 *)(UINTN)(GHOST_XHCI_BAR_VIRTUAL_BASE + bar_offset);
    s_xhci_info.bar_physical_address = bar_physical_address;
    s_xhci_info.vendor_id = function.vendor_id;
    s_xhci_info.device_id = function.device_id;
    s_xhci_info.pci_command = pci_command;
    s_xhci_info.capability_length = capability_length;
    s_xhci_info.bus = function.bus;
    s_xhci_info.device = function.device;
    s_xhci_info.function = function.function;
    s_pci_configuration = function.configuration;
    s_iommu_device.segment = 0U;
    s_iommu_device.bus = function.bus;
    s_iommu_device.device = function.device;
    s_iommu_device.function = function.function;
    s_xhci_ready = 1U;
    return GHOST_XHCI_SUCCESS;
}

UINT32 ghost_xhci_get_info(GhostXhciInfo_t *info_out)
{
    if (info_out == (VOID *)0) {
        return GHOST_XHCI_ERROR_INVALID;
    }

    if (s_xhci_ready == 0U) {
        return GHOST_XHCI_ERROR_NOT_INITIALIZED;
    }

    *info_out = s_xhci_info;
    return GHOST_XHCI_SUCCESS;
}
