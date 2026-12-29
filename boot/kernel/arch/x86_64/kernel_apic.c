#include "ghost_kernel_apic.h"
#include "ghost_kernel_apic_internal.h"
#include "ghost_kernel_console.h"
#include "ghost_kernel_interrupts.h"

#define GHOST_APIC_IA32_BASE_MSR 0x1BU
#define GHOST_APIC_IA32_BASE_ADDRESS_MASK 0x0000000FFFFFF000ULL
#define GHOST_APIC_IA32_BASE_X2APIC 0x0000000000000400ULL
#define GHOST_APIC_IA32_BASE_ENABLE 0x0000000000000800ULL
#define GHOST_APIC_CPUID_APIC 0x00000200U
#define GHOST_APIC_CPUID_X2APIC 0x00200000U
#define GHOST_APIC_MMIO_BASE 0xFFFF900000000000ULL
#define GHOST_APIC_TIMER_VECTOR 32U
#define GHOST_APIC_SPURIOUS_VECTOR 255U
#define GHOST_APIC_LVT_MASK 0x00010000U
#define GHOST_APIC_LVT_PERIODIC 0x00020000U
#define GHOST_APIC_SVR_ENABLE 0x00000100U
#define GHOST_APIC_REG_TPR 0x080U
#define GHOST_APIC_REG_EOI 0x0B0U
#define GHOST_APIC_REG_SVR 0x0F0U
#define GHOST_APIC_REG_LVT_THERMAL 0x330U
#define GHOST_APIC_REG_LVT_PERFORMANCE 0x340U
#define GHOST_APIC_REG_LVT_LINT0 0x350U
#define GHOST_APIC_REG_LVT_LINT1 0x360U
#define GHOST_APIC_REG_LVT_ERROR 0x370U
#define GHOST_APIC_REG_LVT_TIMER 0x320U
#define GHOST_APIC_REG_TIMER_INITIAL 0x380U
#define GHOST_APIC_REG_TIMER_CURRENT 0x390U
#define GHOST_APIC_REG_TIMER_DIVIDE 0x3E0U
#define GHOST_APIC_X2APIC_MSR_BASE 0x800U
#define GHOST_APIC_TIMER_DIVIDE_BY_16 0x3U
#define GHOST_APIC_PIT_CHANNEL2 0x42U
#define GHOST_APIC_PIT_COMMAND 0x43U
#define GHOST_APIC_PIT_CONTROL 0x61U
#define GHOST_APIC_PIT_MODE0_CHANNEL2 0xB0U
#define GHOST_APIC_PIT_OUTPUT 0x20U
#define GHOST_APIC_PIT_GATE 0x01U
#define GHOST_APIC_PIT_SPEAKER 0x02U
#define GHOST_APIC_PIT_CALIBRATION_COUNT 11932U
#define GHOST_APIC_PIT_WAIT_LIMIT 100000000U

static UINT8 s_x2apic_enabled;
static UINT8 s_timer_is_ready;
static volatile UINT64 s_timer_ticks;
static volatile UINT64 s_spurious_interrupts;
static UINT64 s_local_apic_virtual_address;

static VOID apic_out8(UINT16 port, UINT8 value)
{
    __asm__ volatile("outb %0, %w1" : : "a"(value), "Nd"(port));
}

static UINT8 apic_in8(UINT16 port)
{
    UINT8 value;

    __asm__ volatile("inb %w1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static UINT64 apic_read_msr(UINT32 msr_index)
{
    UINT32 low;
    UINT32 high;

    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr_index));
    return ((UINT64)high << 32U) | (UINT64)low;
}

static VOID apic_write_msr(UINT32 msr_index, UINT64 value)
{
    UINT32 low;
    UINT32 high;

    low = (UINT32)value;
    high = (UINT32)(value >> 32U);
    __asm__ volatile("wrmsr" : : "a"(low), "d"(high), "c"(msr_index) : "memory");
}

static UINT32 apic_read_local(UINT32 register_offset)
{
    if (s_x2apic_enabled != 0U) {
        return (UINT32)apic_read_msr(
            GHOST_APIC_X2APIC_MSR_BASE + (register_offset >> 4U));
    }

    return *(volatile UINT32 *)(UINTN)(s_local_apic_virtual_address + register_offset);
}

static VOID apic_write_local(UINT32 register_offset, UINT32 value)
{
    if (s_x2apic_enabled != 0U) {
        apic_write_msr(
            GHOST_APIC_X2APIC_MSR_BASE + (register_offset >> 4U),
            (UINT64)value);
        return;
    }

    *(volatile UINT32 *)(UINTN)(s_local_apic_virtual_address + register_offset) = value;
    __asm__ volatile("mfence" : : : "memory");
}

static UINT32 get_apic_features(UINT8 *x2apic_available_out)
{
    UINT32 eax;
    UINT32 ebx;
    UINT32 ecx;
    UINT32 edx;

    eax = 1U;
    ecx = 0U;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));

    if ((edx & GHOST_APIC_CPUID_APIC) == 0U) {
        return GHOST_APIC_ERROR_UNSUPPORTED;
    }

    *x2apic_available_out = ((ecx & GHOST_APIC_CPUID_X2APIC) != 0U) ? 1U : 0U;
    return GHOST_APIC_SUCCESS;
}

static UINT32 get_local_apic_id(UINT32 *apic_id_out)
{
    if (s_x2apic_enabled != 0U) {
        *apic_id_out = (UINT32)apic_read_msr(
            GHOST_APIC_X2APIC_MSR_BASE + (0x020U >> 4U));
    }
    else {
        *apic_id_out = apic_read_local(0x020U) >> 24U;
    }

    return GHOST_APIC_SUCCESS;
}

static VOID mask_legacy_pic(VOID)
{
    apic_out8(0x21U, 0xFFU);
    apic_out8(0xA1U, 0xFFU);
    apic_out8(0x80U, 0U);
}

UINT32 ghost_apic_map_mmio_page(
    const GhostVmmContext_t *vmm_context,
    UINT64 virtual_address,
    UINT64 physical_address)
{
    return ghost_vmm_map_page(
        vmm_context,
        virtual_address,
        physical_address,
        GHOST_VMM_FLAG_PRESENT |
            GHOST_VMM_FLAG_WRITABLE |
            GHOST_VMM_FLAG_WRITE_THROUGH |
            GHOST_VMM_FLAG_CACHE_DISABLE |
            GHOST_VMM_FLAG_NO_EXECUTE);
}

static UINT32 initialize_local_apic(
    const GhostVmmContext_t *vmm_context,
    const GhostAcpiMadtInfo_t *madt,
    UINT8 x2apic_available)
{
    UINT64 apic_base_msr;
    UINT64 apic_base_physical_address;
    UINT32 status;

    apic_base_physical_address = madt->local_apic_physical_address;

    if (apic_base_physical_address == 0ULL ||
        (apic_base_physical_address & 0xFFFULL) != 0ULL ||
        (apic_base_physical_address & ~GHOST_APIC_IA32_BASE_ADDRESS_MASK) != 0ULL) {
        return GHOST_APIC_ERROR_UNSUPPORTED;
    }

    apic_base_msr = apic_read_msr(GHOST_APIC_IA32_BASE_MSR);
    apic_base_msr &= ~(GHOST_APIC_IA32_BASE_ADDRESS_MASK |
                       GHOST_APIC_IA32_BASE_X2APIC |
                       GHOST_APIC_IA32_BASE_ENABLE);
    apic_base_msr |= apic_base_physical_address |
                     GHOST_APIC_IA32_BASE_ENABLE;
    s_x2apic_enabled = x2apic_available;

    if (s_x2apic_enabled != 0U) {
        apic_base_msr |= GHOST_APIC_IA32_BASE_X2APIC;
    }

    apic_write_msr(GHOST_APIC_IA32_BASE_MSR, apic_base_msr);
    s_local_apic_virtual_address = 0ULL;

    if (s_x2apic_enabled == 0U) {
        s_local_apic_virtual_address = GHOST_APIC_MMIO_BASE;
        status = ghost_apic_map_mmio_page(
            vmm_context,
            s_local_apic_virtual_address,
            apic_base_physical_address);

        if (status != GHOST_VMM_SUCCESS) {
            return GHOST_APIC_ERROR_UNSUPPORTED;
        }
    }

    apic_write_local(GHOST_APIC_REG_TPR, 0U);
    apic_write_local(GHOST_APIC_REG_LVT_TIMER, GHOST_APIC_LVT_MASK | GHOST_APIC_TIMER_VECTOR);
    apic_write_local(GHOST_APIC_REG_LVT_THERMAL, GHOST_APIC_LVT_MASK | 0x33U);
    apic_write_local(GHOST_APIC_REG_LVT_PERFORMANCE, GHOST_APIC_LVT_MASK | 0x34U);
    apic_write_local(GHOST_APIC_REG_LVT_LINT0, GHOST_APIC_LVT_MASK | 0x35U);
    apic_write_local(GHOST_APIC_REG_LVT_LINT1, GHOST_APIC_LVT_MASK | 0x36U);
    apic_write_local(GHOST_APIC_REG_LVT_ERROR, GHOST_APIC_LVT_MASK | 0x37U);
    apic_write_local(
        GHOST_APIC_REG_SVR,
        GHOST_APIC_SVR_ENABLE | GHOST_APIC_SPURIOUS_VECTOR);
    apic_write_local(GHOST_APIC_REG_EOI, 0U);
    return GHOST_APIC_SUCCESS;
}

static UINT32 calibrate_local_apic_timer(UINT32 *initial_count_out)
{
    UINT8 original_port61;
    UINT8 port61_value;
    UINT32 apic_count_start;
    UINT32 apic_count_end;
    UINT32 calibration_count;
    UINT32 attempt;
    UINT8 pit_elapsed;

    apic_write_local(GHOST_APIC_REG_TIMER_DIVIDE, GHOST_APIC_TIMER_DIVIDE_BY_16);
    apic_write_local(GHOST_APIC_REG_LVT_TIMER, GHOST_APIC_LVT_MASK | GHOST_APIC_TIMER_VECTOR);
    apic_write_local(GHOST_APIC_REG_TIMER_INITIAL, 0xFFFFFFFFU);

    original_port61 = apic_in8(GHOST_APIC_PIT_CONTROL);
    apic_out8(
        GHOST_APIC_PIT_CONTROL,
        (UINT8)(original_port61 & (UINT8)~(GHOST_APIC_PIT_GATE | GHOST_APIC_PIT_SPEAKER)));
    apic_out8(GHOST_APIC_PIT_COMMAND, GHOST_APIC_PIT_MODE0_CHANNEL2);
    calibration_count = GHOST_APIC_PIT_CALIBRATION_COUNT;
    apic_out8(GHOST_APIC_PIT_CHANNEL2, (UINT8)(calibration_count & 0xFFU));
    apic_out8(GHOST_APIC_PIT_CHANNEL2, (UINT8)(calibration_count >> 8U));
    apic_out8(
        GHOST_APIC_PIT_CONTROL,
        (UINT8)((original_port61 & (UINT8)~GHOST_APIC_PIT_SPEAKER) | GHOST_APIC_PIT_GATE));
    port61_value = apic_in8(GHOST_APIC_PIT_CONTROL);

    if (port61_value == 0xFFU || (port61_value & GHOST_APIC_PIT_OUTPUT) != 0U) {
        apic_out8(GHOST_APIC_PIT_CONTROL, original_port61);
        return GHOST_APIC_ERROR_TIMER_CALIBRATION;
    }

    apic_count_start = apic_read_local(GHOST_APIC_REG_TIMER_CURRENT);
    pit_elapsed = 0U;

    for (attempt = 0; attempt < GHOST_APIC_PIT_WAIT_LIMIT; ++attempt) {
        port61_value = apic_in8(GHOST_APIC_PIT_CONTROL);

        if ((port61_value & GHOST_APIC_PIT_OUTPUT) != 0U) {
            pit_elapsed = 1U;
            break;
        }

        __asm__ volatile("pause");
    }

    apic_count_end = apic_read_local(GHOST_APIC_REG_TIMER_CURRENT);
    apic_out8(GHOST_APIC_PIT_CONTROL, original_port61);

    if (pit_elapsed == 0U || apic_count_start <= apic_count_end) {
        return GHOST_APIC_ERROR_TIMER_CALIBRATION;
    }

    *initial_count_out = apic_count_start - apic_count_end;

    if (*initial_count_out == 0U) {
        return GHOST_APIC_ERROR_TIMER_CALIBRATION;
    }

    return GHOST_APIC_SUCCESS;
}

UINT32 ghost_apic_initialize(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context)
{
    GhostAcpiMadtInfo_t madt;
    UINT8 x2apic_available;
    UINT32 local_apic_id;
    UINT32 timer_initial_count;
    UINT32 status;

    __asm__ volatile("cli");
    s_timer_is_ready = 0U;
    s_timer_ticks = 0ULL;
    s_spurious_interrupts = 0ULL;

    if (boot_info == (VOID *)0 || vmm_context == (VOID *)0) {
        return GHOST_APIC_ERROR_INVALID;
    }

    status = ghost_acpi_parse_madt(boot_info, vmm_context, &madt);

    if (status != GHOST_ACPI_SUCCESS) {
        return GHOST_APIC_ERROR_UNSUPPORTED;
    }

    status = get_apic_features(&x2apic_available);

    if (status != GHOST_APIC_SUCCESS) {
        return status;
    }

    mask_legacy_pic();
    status = ghost_apic_ioapic_initialize(vmm_context, &madt);

    if (status != GHOST_APIC_SUCCESS) {
        return status;
    }

    status = initialize_local_apic(vmm_context, &madt, x2apic_available);

    if (status != GHOST_APIC_SUCCESS) {
        return status;
    }

    status = ghost_interrupts_install_apic_handlers();

    if (status != 0U) {
        return GHOST_APIC_ERROR_UNSUPPORTED;
    }

    if (ghost_kernel_console_uart_available()) {
        status = get_local_apic_id(&local_apic_id);

        if (status != GHOST_APIC_SUCCESS) {
            return status;
        }

        status = ghost_apic_ioapic_configure_uart(&madt, local_apic_id);

        if (status != GHOST_APIC_SUCCESS) {
            return status;
        }
    }

    status = calibrate_local_apic_timer(&timer_initial_count);

    if (status != GHOST_APIC_SUCCESS) {
        return status;
    }

    apic_write_local(
        GHOST_APIC_REG_LVT_TIMER,
        GHOST_APIC_TIMER_VECTOR | GHOST_APIC_LVT_PERIODIC);
    apic_write_local(GHOST_APIC_REG_TIMER_INITIAL, timer_initial_count);
    s_timer_is_ready = 1U;

    if (ghost_apic_ioapic_uart_ready() != 0U) {
        status = ghost_kernel_console_enable_uart_interrupts();

        if (status != GHOST_KERNEL_CONSOLE_SUCCESS) {
            apic_write_local(
                GHOST_APIC_REG_LVT_TIMER,
                GHOST_APIC_LVT_MASK | GHOST_APIC_TIMER_VECTOR);
            s_timer_is_ready = 0U;
            return GHOST_APIC_ERROR_UNSUPPORTED;
        }

        ghost_apic_ioapic_unmask_uart();
    }

    __asm__ volatile("sti");
    return GHOST_APIC_SUCCESS;
}

UINT8 ghost_apic_timer_ready(VOID)
{
    return s_timer_is_ready;
}

UINT8 ghost_apic_uart_irq_ready(VOID)
{
    return ghost_apic_ioapic_uart_ready();
}

UINT8 ghost_apic_x2apic_enabled(VOID)
{
    return s_x2apic_enabled;
}

UINT64 ghost_apic_timer_ticks(VOID)
{
    return s_timer_ticks;
}

VOID ghost_apic_timer_interrupt(VOID)
{
    ++s_timer_ticks;
    apic_write_local(GHOST_APIC_REG_EOI, 0U);
}

VOID ghost_apic_spurious_interrupt(VOID)
{
    ++s_spurious_interrupts;
}

VOID ghost_apic_uart_interrupt(VOID)
{
    ghost_kernel_console_uart_interrupt();
    apic_write_local(GHOST_APIC_REG_EOI, 0U);
}
