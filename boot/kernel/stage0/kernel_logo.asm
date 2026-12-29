BITS 64
DEFAULT REL

section .rodata

align 16
global ghost_kernel_logo_rgba
ghost_kernel_logo_rgba:
    incbin "ghost_logo_64x64.rgba"
