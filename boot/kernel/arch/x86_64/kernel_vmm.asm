BITS 64
DEFAULT REL

section .text

global ghost_vmm_switch_to_higher_half
global ghost_vmm_activate_root

ghost_vmm_activate_root:
    mov cr3, rdi
    ret

ghost_vmm_switch_to_higher_half:
    cli
    mov r8, rdi
    mov r9, rsi
    mov r10, rdx
    mov r11, rcx
    mov ecx, 0xC0000080
    rdmsr
    or eax, 0x800
    wrmsr
    mov rax, cr4
    or rax, 0x10
    mov cr4, rax
    mov cr3, r8
    mov rax, cr0
    or rax, 0x10000
    mov cr0, rax
    mov rsp, r11
    and rsp, -16
    mov rdi, r10
    jmp r9
