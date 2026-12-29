#pragma once

#include "ghost_uefi.h"

typedef struct {
    UINT64 r15;
    UINT64 r14;
    UINT64 r13;
    UINT64 r12;
    UINT64 r11;
    UINT64 r10;
    UINT64 r9;
    UINT64 r8;
    UINT64 rdi;
    UINT64 rsi;
    UINT64 rbp;
    UINT64 rdx;
    UINT64 rcx;
    UINT64 rbx;
    UINT64 rax;
    UINT64 vector;
    UINT64 error_code;
    UINT64 instruction_pointer;
    UINT64 code_segment;
    UINT64 flags;
} GhostInterruptFrame_t;

VOID ghost_interrupts_initialize(UINT64 kernel_stack_top);
VOID ghost_interrupts_relocate_to_high(UINT64 kernel_stack_top);
UINT32 ghost_interrupts_install_apic_handlers(VOID);
VOID ghost_exception_dispatch(const GhostInterruptFrame_t *frame);
