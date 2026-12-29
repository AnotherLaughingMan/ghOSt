#include "ghost_kernel_console.h"
#include "ghost_kernel_apic.h"
#include "ghost_kernel_interrupts.h"

#define GHOST_EXCEPTION_COUNT 32U
#define GHOST_IDT_ENTRY_COUNT 256U
#define GHOST_KERNEL_CODE_SELECTOR 0x08U
#define GHOST_IDT_INTERRUPT_GATE 0x8EU
#define GHOST_DOUBLE_FAULT_STACK_SIZE 4096U

typedef struct {
    UINT16 limit;
    UINT64 base;
} __attribute__((packed)) GhostDescriptorTablePointer_t;

typedef struct {
    UINT16 offset_low;
    UINT16 selector;
    UINT8  ist;
    UINT8  attributes;
    UINT16 offset_middle;
    UINT32 offset_high;
    UINT32 reserved;
} __attribute__((packed)) GhostIdtEntry_t;

typedef struct {
    UINT32 reserved0;
    UINT64 rsp0;
    UINT64 rsp1;
    UINT64 rsp2;
    UINT64 reserved1;
    UINT64 ist1;
    UINT64 ist2;
    UINT64 ist3;
    UINT64 ist4;
    UINT64 ist5;
    UINT64 ist6;
    UINT64 ist7;
    UINT64 reserved2;
    UINT16 reserved3;
    UINT16 iomap_base;
} __attribute__((packed)) GhostTaskStateSegment_t;

_Static_assert(sizeof(GhostDescriptorTablePointer_t) == 10U, "GDT/IDT pointer layout mismatch");
_Static_assert(sizeof(GhostIdtEntry_t) == 16U, "IDT gate layout mismatch");
_Static_assert(sizeof(GhostTaskStateSegment_t) == 104U, "TSS layout mismatch");
_Static_assert(sizeof(GhostInterruptFrame_t) == 160U, "interrupt frame layout mismatch");

extern const INT64 ghost_exception_stub_offsets[GHOST_EXCEPTION_COUNT];
extern VOID ghost_load_gdt(const GhostDescriptorTablePointer_t *table_pointer);
extern VOID ghost_exception_stub_32(VOID);
extern VOID ghost_exception_stub_255(VOID);

static UINT64 s_gdt[5] __attribute__((used));
static GhostIdtEntry_t s_idt[GHOST_IDT_ENTRY_COUNT] __attribute__((used));
static GhostTaskStateSegment_t s_task_state_segment __attribute__((used));
static GhostDescriptorTablePointer_t s_gdt_pointer;
static GhostDescriptorTablePointer_t s_idt_pointer;
static UINT8 s_double_fault_stack[GHOST_DOUBLE_FAULT_STACK_SIZE]
    __attribute__((aligned(16), used));

static UINT64 create_tss_descriptor(UINT64 base, UINT32 limit)
{
    return ((UINT64)(limit & 0xFFFFU)) |
           ((base & 0xFFFFFFULL) << 16U) |
           (0x89ULL << 40U) |
           ((UINT64)((limit >> 16U) & 0x0FU) << 48U) |
           ((base & 0xFF000000ULL) << 32U);
}

static VOID set_idt_entry(UINT32 vector, VOID (*handler)(VOID), UINT8 ist)
{
    UINT64 address;
    GhostIdtEntry_t *entry;

    address = (UINT64)(UINTN)handler;
    entry = &s_idt[vector];

    entry->offset_low = (UINT16)(address & 0xFFFFULL);
    entry->selector = GHOST_KERNEL_CODE_SELECTOR;
    entry->ist = ist;
    entry->attributes = GHOST_IDT_INTERRUPT_GATE;
    entry->offset_middle = (UINT16)((address >> 16U) & 0xFFFFULL);
    entry->offset_high = (UINT32)(address >> 32U);
    entry->reserved = 0U;
}

static VOID load_idt(const GhostDescriptorTablePointer_t *table_pointer)
{
    __asm__ volatile("lidt %0" : : "m"(*table_pointer) : "memory");
}

static VOID load_kernel_descriptor_tables(UINT64 kernel_stack_top)
{
    UINT64 table_address;
    UINT64 gdt_address;
    UINT64 idt_address;
    UINT64 task_state_segment_address;
    UINT64 double_fault_stack_address;
    INT64  handler_offset;
    UINT32 vector;

    s_task_state_segment.rsp0 = kernel_stack_top;
    __asm__ volatile("lea s_double_fault_stack(%%rip), %0" : "=r"(double_fault_stack_address));
    __asm__ volatile("lea s_task_state_segment(%%rip), %0" : "=r"(task_state_segment_address));
    __asm__ volatile("lea s_gdt(%%rip), %0" : "=r"(gdt_address));
    __asm__ volatile("lea s_idt(%%rip), %0" : "=r"(idt_address));
    __asm__ volatile("lea ghost_exception_stub_offsets(%%rip), %0" : "=r"(table_address));

    s_task_state_segment.ist1 = double_fault_stack_address + sizeof(s_double_fault_stack);
    s_task_state_segment.iomap_base = (UINT16)sizeof(s_task_state_segment);

    s_gdt[0] = 0ULL;
    s_gdt[1] = 0x00AF9A000000FFFFULL;
    s_gdt[2] = 0x00CF92000000FFFFULL;
    s_gdt[3] = create_tss_descriptor(
        task_state_segment_address,
        (UINT32)(sizeof(s_task_state_segment) - 1U));
    s_gdt[4] = task_state_segment_address >> 32U;

    s_gdt_pointer.limit = (UINT16)(sizeof(s_gdt) - 1U);
    s_gdt_pointer.base = gdt_address;
    ghost_load_gdt(&s_gdt_pointer);

    for (vector = 0; vector < GHOST_EXCEPTION_COUNT; ++vector) {
        handler_offset = ((const INT64 *)(UINTN)table_address)[vector];
        set_idt_entry(
            vector,
            (VOID (*)(VOID))(UINTN)(table_address + (INT64)handler_offset),
            (vector == 8U) ? 1U : 0U);
    }

    s_idt_pointer.limit = (UINT16)(sizeof(s_idt) - 1U);
    s_idt_pointer.base = idt_address;
    load_idt(&s_idt_pointer);
}

VOID ghost_interrupts_initialize(UINT64 kernel_stack_top)
{
    load_kernel_descriptor_tables(kernel_stack_top);
}

VOID ghost_interrupts_relocate_to_high(UINT64 kernel_stack_top)
{
    load_kernel_descriptor_tables(kernel_stack_top);
}

UINT32 ghost_interrupts_install_apic_handlers(VOID)
{
    UINT64 timer_handler_address;
    UINT64 uart_handler_address;
    UINT64 spurious_handler_address;

    __asm__ volatile("lea ghost_exception_stub_32(%%rip), %0" : "=r"(timer_handler_address));
    __asm__ volatile("lea ghost_exception_stub_36(%%rip), %0" : "=r"(uart_handler_address));
    __asm__ volatile("lea ghost_exception_stub_255(%%rip), %0" : "=r"(spurious_handler_address));

    set_idt_entry(32U, (VOID (*)(VOID))(UINTN)timer_handler_address, 0U);
    set_idt_entry(36U, (VOID (*)(VOID))(UINTN)uart_handler_address, 0U);
    set_idt_entry(255U, (VOID (*)(VOID))(UINTN)spurious_handler_address, 0U);
    load_idt(&s_idt_pointer);
    return 0U;
}

static const char *exception_name(UINT64 vector)
{
    static const char *const names[GHOST_EXCEPTION_COUNT] = {
        "divide_error", "debug", "non_maskable_interrupt", "breakpoint",
        "overflow", "bound_range", "invalid_opcode", "device_not_available",
        "double_fault", "coprocessor_segment_overrun", "invalid_tss", "segment_not_present",
        "stack_segment_fault", "general_protection_fault", "page_fault", "reserved",
        "x87_floating_point", "alignment_check", "machine_check", "simd_floating_point",
        "virtualization", "control_protection", "reserved", "reserved",
        "reserved", "reserved", "reserved", "reserved",
        "hypervisor_injection", "vmm_communication", "security_exception", "reserved"
    };

    if (vector >= GHOST_EXCEPTION_COUNT) {
        return "unknown";
    }

    return names[vector];
}

VOID ghost_exception_dispatch(const GhostInterruptFrame_t *frame)
{
    UINT64 fault_address;

    if (frame->vector == 32ULL) {
        ghost_apic_timer_interrupt();
        return;
    }

    if (frame->vector == 36ULL) {
        ghost_apic_uart_interrupt();
        return;
    }

    if (frame->vector == 255ULL) {
        ghost_apic_spurious_interrupt();
        return;
    }

    __asm__ volatile("cli");

    ghost_kernel_console_write_ascii("kernel_exception vector=");
    ghost_kernel_console_write_u64_decimal(frame->vector);
    ghost_kernel_console_write_ascii(" name=");
    ghost_kernel_console_write_ascii(exception_name(frame->vector));

    if (frame->vector == 14ULL) {
        __asm__ volatile("mov %%cr2, %0" : "=r"(fault_address));
        ghost_kernel_console_write_ascii(" cr2=");
        ghost_kernel_console_write_u64_hex(fault_address);
    }

    ghost_kernel_console_write_ascii(" error=");
    ghost_kernel_console_write_u64_hex(frame->error_code);
    ghost_kernel_console_write_ascii(" rip=");
    ghost_kernel_console_write_u64_hex(frame->instruction_pointer);
    ghost_kernel_console_write_ascii("\r\nkernel_exception halted\r\n");

    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}
