ENTRY(_start)

SECTIONS
{
    . = 0;

    __ghost_header_start = .;
    .ghost_header : ALIGN(16)
    {
        KEEP(*(.ghost_header))
    }

    __ghost_header_end = .;

    .text : ALIGN(4096)
    {
        __ghost_text_start = .;
        *(.text*)
        __ghost_text_end = .;
    }

    .rodata : ALIGN(4096)
    {
        __ghost_rodata_start = .;
        *(.rodata*)
        __ghost_rodata_end = .;
    }

    .data : ALIGN(4096)
    {
        __ghost_data_start = .;
        *(.data*)
        __ghost_data_end = .;
    }

    .bss : ALIGN(4096)
    {
        __ghost_bss_start = .;
        *(.bss*)
        *(COMMON)
        __ghost_bss_end = .;
    }

    ghost_kernel_image_end = .;

    /DISCARD/ :
    {
        *(.comment)
        *(.eh_frame*)
        *(.note*)
    }
}