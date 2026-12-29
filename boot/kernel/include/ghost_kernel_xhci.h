#pragma once

#include "ghost_kernel_vmm.h"

#define GHOST_XHCI_SUCCESS 0U
#define GHOST_XHCI_ERROR_INVALID 1U
#define GHOST_XHCI_ERROR_NOT_FOUND 2U
#define GHOST_XHCI_ERROR_UNSUPPORTED 3U
#define GHOST_XHCI_ERROR_TIMEOUT 4U
#define GHOST_XHCI_ERROR_VMM 5U
#define GHOST_XHCI_ERROR_ACPI 6U
#define GHOST_XHCI_ERROR_NOT_INITIALIZED 7U
#define GHOST_XHCI_ERROR_DMA_MAPPING 8U
#define GHOST_XHCI_ERROR_COMMAND 9U
#define GHOST_XHCI_ERROR_DEVICE 10U
#define GHOST_XHCI_ERROR_NO_EVENT 11U
#define GHOST_XHCI_KEYBOARD_SUCCESS 0U
#define GHOST_XHCI_KEYBOARD_NO_DATA 1U
#define GHOST_XHCI_KEYBOARD_ERROR 2U

typedef struct {
    UINT64 bar_physical_address;
    UINT16 vendor_id;
    UINT16 device_id;
    UINT16 hci_version;
    UINT16 pci_command;
    UINT8 capability_length;
    UINT8 bus;
    UINT8 device;
    UINT8 function;
    UINT8 max_ports;
    UINT8 connected_ports;
    UINT8 connected_port;
    UINT8 port_speed;
    UINT8 running;
    UINT8 bus_master_enabled;
    UINT8 enabled_slots;
    UINT8 addressed_devices;
    UINT8 keyboard_ready;
    UINT8 keyboard_endpoint;
    UINT8 keyboard_interface;
    UINT8 keyboard_interval;
    UINT16 keyboard_max_packet;
    UINT16 usb_vendor_id;
    UINT16 usb_product_id;
    UINT8 keyboard_configuration;
    UINT8 keyboard_descriptor_valid;
} GhostXhciInfo_t;

UINT32 ghost_xhci_initialize(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context);
UINT32 ghost_xhci_start(const GhostBootInfo_t *boot_info, const GhostVmmContext_t *vmm_context);
UINT32 ghost_xhci_get_info(GhostXhciInfo_t *info_out);
UINT32 ghost_xhci_keyboard_try_read_char(UINT8 *character_out);
