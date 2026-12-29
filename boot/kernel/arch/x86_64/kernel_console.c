#include "ghost_kernel_console.h"
#include "ghost_kernel_xhci.h"

#define GHOST_DEBUGCON_PORT 0x402U
#define GHOST_UART_COM1_DATA 0x3F8U
#define GHOST_UART_COM1_INTERRUPT_ENABLE 0x3F9U
#define GHOST_UART_COM1_FIFO_CONTROL 0x3FAU
#define GHOST_UART_COM1_INTERRUPT_IDENTIFICATION 0x3FAU
#define GHOST_UART_COM1_LINE_CONTROL 0x3FBU
#define GHOST_UART_COM1_MODEM_CONTROL 0x3FCU
#define GHOST_UART_COM1_LINE_STATUS 0x3FDU
#define GHOST_UART_LINE_STATUS_DATA_READY 0x01U
#define GHOST_UART_LINE_STATUS_TRANSMITTER_EMPTY 0x20U
#define GHOST_UART_TRANSMIT_WAIT_LIMIT 100000U
#define GHOST_UART_RX_RING_SIZE 256U
#define GHOST_UART_RX_RING_MASK (GHOST_UART_RX_RING_SIZE - 1U)
#define GHOST_UART_IIR_NO_INTERRUPT 0x01U
#define GHOST_UART_IIR_INTERRUPT_MASK 0x0EU
#define GHOST_UART_IIR_LINE_STATUS 0x06U
#define GHOST_UART_IIR_RECEIVED_DATA 0x04U
#define GHOST_UART_IIR_CHARACTER_TIMEOUT 0x0CU
#define GHOST_UART_IIR_TRANSMIT_EMPTY 0x02U
#define GHOST_UART_IER_RECEIVED_DATA 0x01U
#define GHOST_UART_INTERRUPT_DRAIN_LIMIT 16U

static UINT8 s_uart_available;
static UINT8 s_uart_interrupt_mode;
static UINT8 s_ignore_next_line_feed;
static UINT8 s_uart_rx_ring[GHOST_UART_RX_RING_SIZE];
static volatile UINT32 s_uart_rx_read_index;
static volatile UINT32 s_uart_rx_write_index;
static volatile UINT64 s_uart_rx_overrun_count;

static VOID kernel_out8(UINT16 port, UINT8 value)
{
    __asm__ volatile("outb %0, %w1" : : "a"(value), "Nd"(port));
}

static UINT8 kernel_in8(UINT16 port)
{
    UINT8 value;

    __asm__ volatile("inb %w1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static VOID kernel_uart_write_byte(UINT8 value)
{
    UINT32 attempt;

    if (!s_uart_available) {
        return;
    }

    for (attempt = 0; attempt < GHOST_UART_TRANSMIT_WAIT_LIMIT; ++attempt) {
        if ((kernel_in8(GHOST_UART_COM1_LINE_STATUS) & GHOST_UART_LINE_STATUS_TRANSMITTER_EMPTY) != 0U) {
            kernel_out8(GHOST_UART_COM1_DATA, value);
            return;
        }
    }
}

static VOID kernel_console_write_byte(UINT8 value)
{
    ghost_kernel_framebuffer_console_write_byte(value);
    kernel_out8(GHOST_DEBUGCON_PORT, value);
    kernel_uart_write_byte(value);
}

VOID ghost_kernel_console_initialize(VOID)
{
    UINT8  loopback_value;
    UINT8  line_status;
    UINT32 attempt;

    s_uart_available = 0U;
    s_uart_interrupt_mode = 0U;
    s_ignore_next_line_feed = 0U;
    s_uart_rx_read_index = 0U;
    s_uart_rx_write_index = 0U;
    s_uart_rx_overrun_count = 0ULL;
    kernel_out8(GHOST_UART_COM1_INTERRUPT_ENABLE, 0x00U);
    kernel_out8(GHOST_UART_COM1_LINE_CONTROL, 0x80U);
    kernel_out8(GHOST_UART_COM1_DATA, 0x01U);
    kernel_out8(GHOST_UART_COM1_INTERRUPT_ENABLE, 0x00U);
    kernel_out8(GHOST_UART_COM1_LINE_CONTROL, 0x03U);
    kernel_out8(GHOST_UART_COM1_FIFO_CONTROL, 0xC7U);
    kernel_out8(GHOST_UART_COM1_MODEM_CONTROL, 0x1EU);
    kernel_out8(GHOST_UART_COM1_DATA, 0xAEU);
    loopback_value = 0U;

    for (attempt = 0; attempt < GHOST_UART_TRANSMIT_WAIT_LIMIT; ++attempt) {
        line_status = kernel_in8(GHOST_UART_COM1_LINE_STATUS);

        if (line_status == 0xFFU) {
            break;
        }

        if ((line_status & GHOST_UART_LINE_STATUS_DATA_READY) != 0U) {
            loopback_value = kernel_in8(GHOST_UART_COM1_DATA);
            break;
        }
    }

    kernel_out8(GHOST_UART_COM1_MODEM_CONTROL, 0x0BU);
    s_uart_available = (loopback_value == 0xAEU) ? 1U : 0U;
}

UINT8 ghost_kernel_console_uart_available(VOID)
{
    return s_uart_available;
}

UINT8 ghost_kernel_console_try_read_byte(UINT8 *value_out)
{
    if (!s_uart_available || value_out == (VOID *)0) {
        return 0U;
    }

    if (s_uart_interrupt_mode != 0U) {
        UINT32 read_index;
        UINT32 write_index;

        read_index = s_uart_rx_read_index;
        write_index = s_uart_rx_write_index;

        if (read_index == write_index) {
            return 0U;
        }

        *value_out = s_uart_rx_ring[read_index];
        __asm__ volatile("" : : : "memory");
        s_uart_rx_read_index = (read_index + 1U) & GHOST_UART_RX_RING_MASK;
        return 1U;
    }

    if ((kernel_in8(GHOST_UART_COM1_LINE_STATUS) & GHOST_UART_LINE_STATUS_DATA_READY) == 0U) {
        return 0U;
    }

    *value_out = kernel_in8(GHOST_UART_COM1_DATA);
    return 1U;
}

static UINT32 kernel_console_wait_input_byte(UINT8 *value_out)
{
    UINT32 keyboard_status;

    if (ghost_kernel_console_try_read_byte(value_out)) {
        return GHOST_KERNEL_CONSOLE_SUCCESS;
    }

    keyboard_status = ghost_xhci_keyboard_try_read_char(value_out);

    if (keyboard_status == GHOST_XHCI_KEYBOARD_SUCCESS ||
        keyboard_status == GHOST_XHCI_KEYBOARD_NO_DATA) {
        return keyboard_status;
    }

    return GHOST_KERNEL_CONSOLE_ERROR_USB_INPUT;
}

static VOID kernel_uart_enqueue_byte(UINT8 value)
{
    UINT32 next_write_index;
    UINT32 read_index;
    UINT32 write_index;

    write_index = s_uart_rx_write_index;
    next_write_index = (write_index + 1U) & GHOST_UART_RX_RING_MASK;
    read_index = s_uart_rx_read_index;

    if (next_write_index == read_index) {
        ++s_uart_rx_overrun_count;
        return;
    }

    s_uart_rx_ring[write_index] = value;
    __asm__ volatile("" : : : "memory");
    s_uart_rx_write_index = next_write_index;
}

UINT32 ghost_kernel_console_enable_uart_interrupts(VOID)
{
    UINT8 discard_byte;

    if (!s_uart_available) {
        return GHOST_KERNEL_CONSOLE_ERROR_UART_UNAVAILABLE;
    }

    while ((kernel_in8(GHOST_UART_COM1_LINE_STATUS) & GHOST_UART_LINE_STATUS_DATA_READY) != 0U) {
        discard_byte = kernel_in8(GHOST_UART_COM1_DATA);
        (VOID)discard_byte;
    }

    s_uart_rx_read_index = 0U;
    s_uart_rx_write_index = 0U;
    s_uart_rx_overrun_count = 0ULL;
    kernel_out8(GHOST_UART_COM1_INTERRUPT_ENABLE, GHOST_UART_IER_RECEIVED_DATA);
    s_uart_interrupt_mode = 1U;
    return GHOST_KERNEL_CONSOLE_SUCCESS;
}

UINT64 ghost_kernel_console_uart_overrun_count(VOID)
{
    return s_uart_rx_overrun_count;
}

VOID ghost_kernel_console_uart_interrupt(VOID)
{
    UINT8 interrupt_identification;
    UINT8 line_status;
    UINT32 attempt;

    for (attempt = 0; attempt < GHOST_UART_INTERRUPT_DRAIN_LIMIT; ++attempt) {
        interrupt_identification = kernel_in8(GHOST_UART_COM1_INTERRUPT_IDENTIFICATION);

        if ((interrupt_identification & GHOST_UART_IIR_NO_INTERRUPT) != 0U) {
            return;
        }

        switch (interrupt_identification & GHOST_UART_IIR_INTERRUPT_MASK) {
        case GHOST_UART_IIR_LINE_STATUS:
        case GHOST_UART_IIR_RECEIVED_DATA:
        case GHOST_UART_IIR_CHARACTER_TIMEOUT:
            line_status = kernel_in8(GHOST_UART_COM1_LINE_STATUS);

            while ((line_status & GHOST_UART_LINE_STATUS_DATA_READY) != 0U) {
                kernel_uart_enqueue_byte(kernel_in8(GHOST_UART_COM1_DATA));
                line_status = kernel_in8(GHOST_UART_COM1_LINE_STATUS);
            }

            break;
        case GHOST_UART_IIR_TRANSMIT_EMPTY:
            (VOID)kernel_in8(GHOST_UART_COM1_INTERRUPT_IDENTIFICATION);
            break;
        default:
            (VOID)kernel_in8(GHOST_UART_COM1_LINE_STATUS);
            break;
        }
    }
}

UINT32 ghost_kernel_console_read_line(char *buffer, UINTN capacity)
{
    UINT8  value;
    UINTN  length;
    UINT64 initial_overrun_count;
    UINT32 input_status;

    if (buffer == (VOID *)0 || capacity < 2U) {
        return GHOST_KERNEL_CONSOLE_ERROR_INVALID;
    }

    if (!s_uart_available) {
        return GHOST_KERNEL_CONSOLE_ERROR_UART_UNAVAILABLE;
    }

    length = 0U;
    buffer[0] = '\0';
    initial_overrun_count = s_uart_rx_overrun_count;

    for (;;) {
        for (;;) {
            input_status = kernel_console_wait_input_byte(&value);

            if (input_status == GHOST_KERNEL_CONSOLE_SUCCESS) {
                break;
            }

            if (input_status == GHOST_KERNEL_CONSOLE_ERROR_USB_INPUT) {
                return input_status;
            }

            __asm__ volatile("pause");
        }

        if (s_uart_rx_overrun_count != initial_overrun_count) {
            buffer[0] = '\0';
            ghost_kernel_console_write_ascii("\r\ninput overrun; line discarded\r\n");
            return GHOST_KERNEL_CONSOLE_ERROR_INPUT_OVERRUN;
        }

        if (s_ignore_next_line_feed) {
            s_ignore_next_line_feed = 0U;

            if (value == '\n') {
                continue;
            }
        }

        if (value == '\r' || value == '\n') {
            s_ignore_next_line_feed = (value == '\r') ? 1U : 0U;
            ghost_kernel_console_write_ascii("\r\n");
            buffer[length] = '\0';
            return GHOST_KERNEL_CONSOLE_SUCCESS;
        }

        if (value == 0x08U || value == 0x7FU) {
            if (length > 0U) {
                --length;
                buffer[length] = '\0';
                ghost_kernel_console_write_ascii("\b \b");
            }

            continue;
        }

        if (value < 0x20U || value > 0x7EU) {
            continue;
        }

        if (length + 1U >= capacity) {
            do {
                for (;;) {
                    input_status = kernel_console_wait_input_byte(&value);

                    if (input_status == GHOST_KERNEL_CONSOLE_SUCCESS) {
                        break;
                    }

                    if (input_status == GHOST_KERNEL_CONSOLE_ERROR_USB_INPUT) {
                        return input_status;
                    }

                    __asm__ volatile("pause");
                }
            } while (value != '\r' && value != '\n');

            s_ignore_next_line_feed = (value == '\r') ? 1U : 0U;
            buffer[0] = '\0';
            ghost_kernel_console_write_ascii("\r\ninput line too long\r\n");
            return GHOST_KERNEL_CONSOLE_ERROR_LINE_TOO_LONG;
        }

        buffer[length++] = (char)value;
        buffer[length] = '\0';
        ghost_kernel_console_write_char((char)value);
    }
}

VOID ghost_kernel_console_write_char(char value)
{
    kernel_console_write_byte((UINT8)value);
}

VOID ghost_kernel_console_write_ascii(const char *text)
{
    while (*text != '\0') {
        kernel_console_write_byte((UINT8)*text);
        ++text;
    }
}

VOID ghost_kernel_console_write_u64_decimal(UINT64 value)
{
    char   digits[20];
    UINT32 count;
    UINT32 index;

    if (value == 0ULL) {
        kernel_console_write_byte('0');
        return;
    }

    count = 0;

    while (value != 0ULL) {
        digits[count] = (char)('0' + (UINT8)(value % 10ULL));
        value /= 10ULL;
        ++count;
    }

    while (count > 0U) {
        index = --count;
        kernel_console_write_byte((UINT8)digits[index]);
    }
}

VOID ghost_kernel_console_write_u64_hex(UINT64 value)
{
    char   digits[16];
    UINT32 count;
    UINT8  nibble;

    ghost_kernel_console_write_ascii("0x");

    if (value == 0ULL) {
        kernel_console_write_byte('0');
        return;
    }

    count = 0;

    while (value != 0ULL) {
        nibble = (UINT8)(value & 0xFULL);
        digits[count] = (char)((nibble < 10U) ? ('0' + nibble) : ('A' + nibble - 10U));
        value >>= 4U;
        ++count;
    }

    while (count > 0U) {
        --count;
        kernel_console_write_byte((UINT8)digits[count]);
    }
}
