#include "ghost_kernel_apic_internal.h"

#define GHOST_APIC_IOAPIC_VIRTUAL_BASE 0xFFFF900000010000ULL
#define GHOST_APIC_IOAPIC_VIRTUAL_STRIDE 0x1000ULL
#define GHOST_APIC_UART_VECTOR 36U
#define GHOST_APIC_IOAPIC_SELECT 0x00U
#define GHOST_APIC_IOAPIC_WINDOW 0x10U
#define GHOST_APIC_IOAPIC_VERSION_REGISTER 0x01U
#define GHOST_APIC_IOAPIC_REDIR_BASE 0x10U
#define GHOST_APIC_IOAPIC_REDIR_MASK 0x00010000U
#define GHOST_APIC_IOAPIC_ACTIVE_LOW 0x00002000U
#define GHOST_APIC_IOAPIC_LEVEL_TRIGGERED 0x00008000U
#define GHOST_APIC_IOAPIC_MAX_REDIR_ENTRIES 120U
#define GHOST_APIC_ISA_UART_IRQ 4U
#define GHOST_APIC_ACPI_POLARITY_MASK 0x0003U
#define GHOST_APIC_ACPI_TRIGGER_MASK 0x000CU
#define GHOST_APIC_ACPI_ACTIVE_LOW 0x0003U
#define GHOST_APIC_ACPI_LEVEL_TRIGGERED 0x000CU

typedef struct {
    UINT64 physical_address;
    UINT64 virtual_address;
    UINT32 global_system_interrupt_base;
    UINT32 redirection_count;
} GhostMappedIoApic_t;

static GhostMappedIoApic_t s_ioapics[GHOST_ACPI_MAX_IOAPICS];
static UINT32 s_ioapic_count;
static UINT32 s_uart_ioapic_index;
static UINT8 s_uart_redirection_register;
static UINT32 s_uart_redirection_value;
static UINT8 s_uart_route_configured;

static UINT32 ioapic_read(const GhostMappedIoApic_t *ioapic, UINT8 register_index)
{
    volatile UINT32 *select_register;
    volatile UINT32 *window_register;

    select_register = (volatile UINT32 *)(UINTN)(ioapic->virtual_address + GHOST_APIC_IOAPIC_SELECT);
    window_register = (volatile UINT32 *)(UINTN)(ioapic->virtual_address + GHOST_APIC_IOAPIC_WINDOW);
    *select_register = register_index;
    __asm__ volatile("mfence" : : : "memory");
    return *window_register;
}

static VOID ioapic_write(const GhostMappedIoApic_t *ioapic, UINT8 register_index, UINT32 value)
{
    volatile UINT32 *select_register;
    volatile UINT32 *window_register;

    select_register = (volatile UINT32 *)(UINTN)(ioapic->virtual_address + GHOST_APIC_IOAPIC_SELECT);
    window_register = (volatile UINT32 *)(UINTN)(ioapic->virtual_address + GHOST_APIC_IOAPIC_WINDOW);
    *select_register = register_index;
    __asm__ volatile("mfence" : : : "memory");
    *window_register = value;
    __asm__ volatile("mfence" : : : "memory");
}

UINT32 ghost_apic_ioapic_initialize(
    const GhostVmmContext_t *vmm_context,
    const GhostAcpiMadtInfo_t *madt)
{
    UINT32 index;
    UINT32 version;
    UINT32 redirection_count;
    UINT32 pin;
    UINT32 redirection_register;
    UINT32 status;
    GhostMappedIoApic_t *ioapic;

    if (vmm_context == (VOID *)0 || madt == (VOID *)0 ||
        madt->ioapic_count == 0U || madt->ioapic_count > GHOST_ACPI_MAX_IOAPICS) {
        return GHOST_APIC_ERROR_INVALID;
    }

    s_ioapic_count = madt->ioapic_count;
    s_uart_route_configured = 0U;

    for (index = 0; index < s_ioapic_count; ++index) {
        ioapic = &s_ioapics[index];
        ioapic->physical_address = madt->ioapics[index].physical_address;
        ioapic->virtual_address = GHOST_APIC_IOAPIC_VIRTUAL_BASE +
                                  (UINT64)index * GHOST_APIC_IOAPIC_VIRTUAL_STRIDE;
        ioapic->global_system_interrupt_base =
            madt->ioapics[index].global_system_interrupt_base;

        if (ioapic->physical_address == 0ULL ||
            (ioapic->physical_address & 0xFFFULL) != 0ULL) {
            return GHOST_APIC_ERROR_INVALID;
        }

        status = ghost_apic_map_mmio_page(
            vmm_context,
            ioapic->virtual_address,
            ioapic->physical_address);

        if (status != GHOST_VMM_SUCCESS) {
            return GHOST_APIC_ERROR_UNSUPPORTED;
        }

        version = ioapic_read(ioapic, GHOST_APIC_IOAPIC_VERSION_REGISTER);
        redirection_count = ((version >> 16U) & 0xFFU) + 1U;

        if (redirection_count == 0U ||
            redirection_count > GHOST_APIC_IOAPIC_MAX_REDIR_ENTRIES) {
            return GHOST_APIC_ERROR_UNSUPPORTED;
        }

        ioapic->redirection_count = redirection_count;

        for (pin = 0; pin < redirection_count; ++pin) {
            redirection_register = GHOST_APIC_IOAPIC_REDIR_BASE + (pin * 2U);
            ioapic_write(ioapic, (UINT8)(redirection_register + 1U), 0U);
            ioapic_write(
                ioapic,
                (UINT8)redirection_register,
                GHOST_APIC_IOAPIC_REDIR_MASK | GHOST_APIC_UART_VECTOR);
        }
    }

    return GHOST_APIC_SUCCESS;
}

UINT32 ghost_apic_ioapic_configure_uart(
    const GhostAcpiMadtInfo_t *madt,
    UINT32 apic_id)
{
    UINT32 global_system_interrupt;
    UINT32 redirection_flags;
    UINT32 ioapic_index;
    UINT32 pin;
    UINT32 redirection_register;
    UINT16 source_flags;
    UINT16 polarity;
    UINT16 trigger;
    GhostMappedIoApic_t *ioapic;

    if (madt == (VOID *)0 || s_ioapic_count == 0U) {
        return GHOST_APIC_ERROR_INVALID;
    }

    global_system_interrupt = GHOST_APIC_ISA_UART_IRQ;
    source_flags = 0U;

    for (ioapic_index = 0; ioapic_index < madt->interrupt_override_count; ++ioapic_index) {
        const GhostAcpiInterruptOverride_t *override;

        override = &madt->interrupt_overrides[ioapic_index];

        if (override->bus == 0U && override->source_irq == GHOST_APIC_ISA_UART_IRQ) {
            global_system_interrupt = override->global_system_interrupt;
            source_flags = override->flags;
            break;
        }
    }

    if ((source_flags & 0xFFF0U) != 0U ||
        (source_flags & GHOST_APIC_ACPI_POLARITY_MASK) == 0x0002U ||
        (source_flags & GHOST_APIC_ACPI_TRIGGER_MASK) == 0x0008U) {
        return GHOST_APIC_ERROR_UNSUPPORTED;
    }

    redirection_flags = GHOST_APIC_UART_VECTOR | GHOST_APIC_IOAPIC_REDIR_MASK;
    polarity = source_flags & GHOST_APIC_ACPI_POLARITY_MASK;
    trigger = source_flags & GHOST_APIC_ACPI_TRIGGER_MASK;

    if (polarity == GHOST_APIC_ACPI_ACTIVE_LOW) {
        redirection_flags |= GHOST_APIC_IOAPIC_ACTIVE_LOW;
    }

    if (trigger == GHOST_APIC_ACPI_LEVEL_TRIGGERED) {
        redirection_flags |= GHOST_APIC_IOAPIC_LEVEL_TRIGGERED;
    }

    for (ioapic_index = 0; ioapic_index < s_ioapic_count; ++ioapic_index) {
        ioapic = &s_ioapics[ioapic_index];

        if (global_system_interrupt < ioapic->global_system_interrupt_base) {
            continue;
        }

        pin = global_system_interrupt - ioapic->global_system_interrupt_base;

        if (pin >= ioapic->redirection_count) {
            continue;
        }

        if (apic_id > 0xFFU) {
            return GHOST_APIC_ERROR_UNSUPPORTED;
        }

        redirection_register = GHOST_APIC_IOAPIC_REDIR_BASE + (pin * 2U);
        ioapic_write(
            ioapic,
            (UINT8)(redirection_register + 1U),
            apic_id << 24U);
        ioapic_write(ioapic, (UINT8)redirection_register, redirection_flags);
        s_uart_ioapic_index = ioapic_index;
        s_uart_redirection_register = (UINT8)redirection_register;
        s_uart_redirection_value = redirection_flags & ~GHOST_APIC_IOAPIC_REDIR_MASK;
        s_uart_route_configured = 1U;
        return GHOST_APIC_SUCCESS;
    }

    return GHOST_APIC_ERROR_UNSUPPORTED;
}

VOID ghost_apic_ioapic_unmask_uart(VOID)
{
    if (s_uart_route_configured == 0U) {
        return;
    }

    ioapic_write(
        &s_ioapics[s_uart_ioapic_index],
        s_uart_redirection_register,
        s_uart_redirection_value);
}

UINT8 ghost_apic_ioapic_uart_ready(VOID)
{
    return s_uart_route_configured;
}
