BITS 64
DEFAULT REL

section .text

extern ghost_exception_dispatch

global ghost_load_gdt
ghost_load_gdt:
    lgdt [rdi]
    push qword 0x08
    lea rax, [rel .reload_code_segment]
    push rax
    retfq

.reload_code_segment:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov ax, 0x18
    ltr ax
    ret

%macro GHOST_ISR_NO_ERROR 1
global ghost_exception_stub_%1
ghost_exception_stub_%1:
    push qword 0
    push qword %1
    jmp ghost_exception_common
%endmacro

%macro GHOST_ISR_ERROR 1
global ghost_exception_stub_%1
ghost_exception_stub_%1:
    push qword %1
    jmp ghost_exception_common
%endmacro

GHOST_ISR_NO_ERROR 0
GHOST_ISR_NO_ERROR 1
GHOST_ISR_NO_ERROR 2
GHOST_ISR_NO_ERROR 3
GHOST_ISR_NO_ERROR 4
GHOST_ISR_NO_ERROR 5
GHOST_ISR_NO_ERROR 6
GHOST_ISR_NO_ERROR 7
GHOST_ISR_ERROR    8
GHOST_ISR_NO_ERROR 9
GHOST_ISR_ERROR    10
GHOST_ISR_ERROR    11
GHOST_ISR_ERROR    12
GHOST_ISR_ERROR    13
GHOST_ISR_ERROR    14
GHOST_ISR_NO_ERROR 15
GHOST_ISR_NO_ERROR 16
GHOST_ISR_ERROR    17
GHOST_ISR_NO_ERROR 18
GHOST_ISR_NO_ERROR 19
GHOST_ISR_NO_ERROR 20
GHOST_ISR_ERROR    21
GHOST_ISR_NO_ERROR 22
GHOST_ISR_NO_ERROR 23
GHOST_ISR_NO_ERROR 24
GHOST_ISR_NO_ERROR 25
GHOST_ISR_NO_ERROR 26
GHOST_ISR_NO_ERROR 27
GHOST_ISR_NO_ERROR 28
GHOST_ISR_ERROR    29
GHOST_ISR_ERROR    30
GHOST_ISR_NO_ERROR 31
GHOST_ISR_NO_ERROR 32
GHOST_ISR_NO_ERROR 36
GHOST_ISR_NO_ERROR 255

ghost_exception_common:
    cld
    push rax
    push rbx
    push rcx
    push rdx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15

    mov rdi, rsp
    mov rbx, rsp
    and rsp, -16
    call ghost_exception_dispatch
    mov rsp, rbx

    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp, 16
    iretq

section .text
align 8
global ghost_exception_stub_offsets
ghost_exception_stub_offsets:
    dq ghost_exception_stub_0 - ghost_exception_stub_offsets
    dq ghost_exception_stub_1 - ghost_exception_stub_offsets
    dq ghost_exception_stub_2 - ghost_exception_stub_offsets
    dq ghost_exception_stub_3 - ghost_exception_stub_offsets
    dq ghost_exception_stub_4 - ghost_exception_stub_offsets
    dq ghost_exception_stub_5 - ghost_exception_stub_offsets
    dq ghost_exception_stub_6 - ghost_exception_stub_offsets
    dq ghost_exception_stub_7 - ghost_exception_stub_offsets
    dq ghost_exception_stub_8 - ghost_exception_stub_offsets
    dq ghost_exception_stub_9 - ghost_exception_stub_offsets
    dq ghost_exception_stub_10 - ghost_exception_stub_offsets
    dq ghost_exception_stub_11 - ghost_exception_stub_offsets
    dq ghost_exception_stub_12 - ghost_exception_stub_offsets
    dq ghost_exception_stub_13 - ghost_exception_stub_offsets
    dq ghost_exception_stub_14 - ghost_exception_stub_offsets
    dq ghost_exception_stub_15 - ghost_exception_stub_offsets
    dq ghost_exception_stub_16 - ghost_exception_stub_offsets
    dq ghost_exception_stub_17 - ghost_exception_stub_offsets
    dq ghost_exception_stub_18 - ghost_exception_stub_offsets
    dq ghost_exception_stub_19 - ghost_exception_stub_offsets
    dq ghost_exception_stub_20 - ghost_exception_stub_offsets
    dq ghost_exception_stub_21 - ghost_exception_stub_offsets
    dq ghost_exception_stub_22 - ghost_exception_stub_offsets
    dq ghost_exception_stub_23 - ghost_exception_stub_offsets
    dq ghost_exception_stub_24 - ghost_exception_stub_offsets
    dq ghost_exception_stub_25 - ghost_exception_stub_offsets
    dq ghost_exception_stub_26 - ghost_exception_stub_offsets
    dq ghost_exception_stub_27 - ghost_exception_stub_offsets
    dq ghost_exception_stub_28 - ghost_exception_stub_offsets
    dq ghost_exception_stub_29 - ghost_exception_stub_offsets
    dq ghost_exception_stub_30 - ghost_exception_stub_offsets
    dq ghost_exception_stub_31 - ghost_exception_stub_offsets
