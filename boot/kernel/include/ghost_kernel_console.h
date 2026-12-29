#pragma once

#include "ghost_uefi.h"

#define GHOST_KERNEL_CONSOLE_SUCCESS 0U
#define GHOST_KERNEL_CONSOLE_ERROR_INVALID 1U
#define GHOST_KERNEL_CONSOLE_ERROR_UART_UNAVAILABLE 2U
#define GHOST_KERNEL_CONSOLE_ERROR_LINE_TOO_LONG 3U
#define GHOST_KERNEL_CONSOLE_ERROR_INPUT_OVERRUN 4U
#define GHOST_KERNEL_CONSOLE_ERROR_USB_INPUT 5U

VOID ghost_kernel_console_initialize(VOID);
UINT8 ghost_kernel_console_uart_available(VOID);
UINT8 ghost_kernel_console_try_read_byte(UINT8 *value_out);
UINT32 ghost_kernel_console_read_line(char *buffer, UINTN capacity);
UINT32 ghost_kernel_console_enable_uart_interrupts(VOID);
UINT64 ghost_kernel_console_uart_overrun_count(VOID);
VOID ghost_kernel_console_uart_interrupt(VOID);
VOID ghost_kernel_console_write_char(char value);
VOID ghost_kernel_console_write_ascii(const char *text);
VOID ghost_kernel_console_write_u64_decimal(UINT64 value);
VOID ghost_kernel_console_write_u64_hex(UINT64 value);
VOID ghost_kernel_framebuffer_console_write_byte(UINT8 value);
