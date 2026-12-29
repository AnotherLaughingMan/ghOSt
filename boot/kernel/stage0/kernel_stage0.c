#include "ghost_boot_info.h"
#include "ghost_kernel_acpi.h"
#include "ghost_kernel_apic.h"
#include "ghost_kernel_console.h"
#include "ghost_kernel_heap.h"
#include "ghost_kernel_iommu.h"
#include "ghost_kernel_interrupts.h"
#include "ghost_kernel_pci.h"
#include "ghost_kernel_vmm.h"
#include "ghost_kernel_xhci.h"
#include "ghost_pmm.h"
#include "ghost_version.h"

#define GHOST_PAGE_SIZE 4096ULL
#define GHOST_KERNEL_MONITOR_LINE_CAPACITY 80U
#define GHOST_FRAMEBUFFER_CONSOLE_MAX_COLUMNS 120U
#define GHOST_FRAMEBUFFER_CONSOLE_MAX_ROWS 60U

static UINT8 is_page_aligned(UINT64 value)
{
    return (value & (GHOST_PAGE_SIZE - 1ULL)) == 0ULL;
}

static UINT8 boot_info_has_required_fields(const GhostBootInfo_t *boot_info)
{
    if (boot_info == (VOID *)0) {
        return 0;
    }

    if (boot_info->revision < GHOST_BOOT_INFO_REVISION ||
        boot_info->size < sizeof(GhostBootInfo_t)) {
        return 0;
    }

    if ((boot_info->flags & GHOST_BOOT_INFO_FLAG_KERNEL_PAYLOAD_VALID) == 0ULL ||
        (boot_info->flags & GHOST_BOOT_INFO_FLAG_MEMORY_MAP_VALID) == 0ULL ||
        (boot_info->flags & GHOST_BOOT_INFO_FLAG_KERNEL_STACK_VALID) == 0ULL) {
        return 0;
    }

    if (boot_info->kernel_payload.physical_address == 0 ||
        boot_info->kernel_payload.entry_point == 0 ||
        (boot_info->kernel_payload.flags & GHOST_KERNEL_PAYLOAD_FLAG_KERNEL_OWNED) == 0U ||
        (boot_info->kernel_payload.flags & GHOST_KERNEL_PAYLOAD_FLAG_PAGE_ALIGNED) == 0U ||
        !is_page_aligned(boot_info->kernel_payload.physical_address) ||
        boot_info->memory_map.physical_address == 0 ||
        boot_info->memory_map.descriptor_size == 0 ||
        (boot_info->memory_map.flags & GHOST_MEMORY_MAP_FLAG_KERNEL_OWNED) == 0U ||
        (boot_info->memory_map.flags & GHOST_MEMORY_MAP_FLAG_FINAL_FOR_EXIT) == 0U ||
        (boot_info->memory_map.flags & GHOST_MEMORY_MAP_FLAG_PAGE_ALIGNED) == 0U ||
        !is_page_aligned(boot_info->memory_map.physical_address) ||
        boot_info->kernel_stack.top_address == 0) {
        return 0;
    }

    if ((boot_info->kernel_stack.flags & GHOST_KERNEL_STACK_FLAG_KERNEL_OWNED) == 0U ||
        (boot_info->kernel_stack.flags & GHOST_KERNEL_STACK_FLAG_GROWS_DOWN) == 0U ||
        (boot_info->kernel_stack.flags & GHOST_KERNEL_STACK_FLAG_16_BYTE_ALIGNED) == 0U ||
        (boot_info->kernel_stack.flags & GHOST_KERNEL_STACK_FLAG_PAGE_ALIGNED) == 0U ||
        !is_page_aligned(boot_info->kernel_stack.physical_address)) {
        return 0;
    }

    if ((boot_info->flags & GHOST_BOOT_INFO_FLAG_FRAMEBUFFER_VALID) != 0ULL &&
        ((boot_info->framebuffer.flags & GHOST_FRAMEBUFFER_FLAG_MMIO_REGION) == 0U ||
         (boot_info->framebuffer.flags & GHOST_FRAMEBUFFER_FLAG_LOADER_BORROWED) == 0U)) {
        return 0;
    }

    return 1;
}

typedef struct {
    char character;
    UINT8 columns[5];
} GhostFramebufferGlyph_t;

extern const UINT8 ghost_kernel_logo_rgba[];

static const GhostFramebufferInfo_t *s_framebuffer_console_info;
static char s_framebuffer_console_cells[
    GHOST_FRAMEBUFFER_CONSOLE_MAX_COLUMNS * GHOST_FRAMEBUFFER_CONSOLE_MAX_ROWS];
static UINT32 s_framebuffer_console_columns;
static UINT32 s_framebuffer_console_rows;
static UINT32 s_framebuffer_console_scale;
static UINT32 s_framebuffer_console_left;
static UINT32 s_framebuffer_console_top;
static UINT32 s_framebuffer_console_cursor_column;
static UINT32 s_framebuffer_console_cursor_row;
static UINT32 s_framebuffer_console_background;
static UINT32 s_framebuffer_console_foreground;
static UINT8 s_framebuffer_console_ready;

static UINT32 framebuffer_color(
    const GhostFramebufferInfo_t *framebuffer,
    UINT8 red,
    UINT8 green,
    UINT8 blue)
{
    if (framebuffer->pixel_format == PixelBlueGreenRedReserved8BitPerColor) {
        return ((UINT32)red << 16U) | ((UINT32)green << 8U) | (UINT32)blue;
    }

    if (framebuffer->pixel_format == PixelRedGreenBlueReserved8BitPerColor) {
        return ((UINT32)blue << 16U) | ((UINT32)green << 8U) | (UINT32)red;
    }

    return 0U;
}

static VOID framebuffer_fill_rect(
    const GhostFramebufferInfo_t *framebuffer,
    UINT32 left,
    UINT32 top,
    UINT32 rect_width,
    UINT32 rect_height,
    UINT32 color)
{
    volatile UINT32 *row;
    UINT32 x;
    UINT32 y;

    if (left >= framebuffer->width || top >= framebuffer->height) {
        return;
    }

    if (rect_width > framebuffer->width - left) {
        rect_width = framebuffer->width - left;
    }

    if (rect_height > framebuffer->height - top) {
        rect_height = framebuffer->height - top;
    }

    row = (volatile UINT32 *)(UINTN)framebuffer->physical_address +
          (UINT64)top * framebuffer->pixels_per_scan_line + left;

    for (y = 0U; y < rect_height; ++y) {
        for (x = 0U; x < rect_width; ++x) {
            row[x] = color;
        }

        row += framebuffer->pixels_per_scan_line;
    }
}

static VOID framebuffer_draw_logo(
    const GhostFramebufferInfo_t *framebuffer,
    UINT32 left,
    UINT32 top,
    UINT32 width,
    UINT32 height)
{
    volatile UINT32 *framebuffer_pixel;
    const UINT8 *source_pixel;
    UINT32 source_x;
    UINT32 source_y;
    UINT32 destination_color;
    UINT32 red;
    UINT32 green;
    UINT32 blue;
    UINT32 alpha;
    UINT32 x;
    UINT32 y;

    if (width == 0U || height == 0U ||
        left >= framebuffer->width || top >= framebuffer->height ||
        width > framebuffer->width - left || height > framebuffer->height - top) {
        return;
    }

    for (y = 0U; y < height; ++y) {
        source_y = y * 64U / height;
        for (x = 0U; x < width; ++x) {
            source_x = x * 64U / width;
            source_pixel = &ghost_kernel_logo_rgba[
                (source_y * 64U + source_x) * 4U];
            alpha = source_pixel[3];
            if (alpha == 0U) {
                continue;
            }

            framebuffer_pixel =
                (volatile UINT32 *)(UINTN)framebuffer->physical_address +
                (UINT64)(top + y) * framebuffer->pixels_per_scan_line + left + x;
            destination_color = *framebuffer_pixel;
            if (framebuffer->pixel_format == PixelBlueGreenRedReserved8BitPerColor) {
                red = (destination_color >> 16U) & 0xFFU;
                green = (destination_color >> 8U) & 0xFFU;
                blue = destination_color & 0xFFU;
            }
            else {
                red = destination_color & 0xFFU;
                green = (destination_color >> 8U) & 0xFFU;
                blue = (destination_color >> 16U) & 0xFFU;
            }

            red = ((UINT32)source_pixel[0] * alpha + red * (255U - alpha) + 127U) / 255U;
            green = ((UINT32)source_pixel[1] * alpha + green * (255U - alpha) + 127U) / 255U;
            blue = ((UINT32)source_pixel[2] * alpha + blue * (255U - alpha) + 127U) / 255U;
            *framebuffer_pixel = framebuffer_color(
                framebuffer,
                (UINT8)red,
                (UINT8)green,
                (UINT8)blue);
        }
    }
}

static const GhostFramebufferGlyph_t *framebuffer_find_glyph(char character)
{
    static const GhostFramebufferGlyph_t glyphs[] = {
        {'A', {0x7EU, 0x11U, 0x11U, 0x11U, 0x7EU}},
        {'B', {0x7FU, 0x49U, 0x49U, 0x49U, 0x36U}},
        {'C', {0x3EU, 0x41U, 0x41U, 0x41U, 0x22U}},
        {'D', {0x7FU, 0x41U, 0x41U, 0x22U, 0x1CU}},
        {'E', {0x7FU, 0x49U, 0x49U, 0x49U, 0x41U}},
        {'F', {0x7FU, 0x09U, 0x09U, 0x09U, 0x01U}},
        {'G', {0x3EU, 0x41U, 0x49U, 0x49U, 0x7AU}},
        {'H', {0x7FU, 0x08U, 0x08U, 0x08U, 0x7FU}},
        {'I', {0x00U, 0x41U, 0x7FU, 0x41U, 0x00U}},
        {'J', {0x20U, 0x40U, 0x41U, 0x3FU, 0x01U}},
        {'K', {0x7FU, 0x08U, 0x14U, 0x22U, 0x41U}},
        {'L', {0x7FU, 0x40U, 0x40U, 0x40U, 0x40U}},
        {'M', {0x7FU, 0x02U, 0x0CU, 0x02U, 0x7FU}},
        {'N', {0x7FU, 0x04U, 0x08U, 0x10U, 0x7FU}},
        {'O', {0x3EU, 0x41U, 0x41U, 0x41U, 0x3EU}},
        {'P', {0x7FU, 0x09U, 0x09U, 0x09U, 0x06U}},
        {'Q', {0x3EU, 0x41U, 0x51U, 0x21U, 0x5EU}},
        {'R', {0x7FU, 0x09U, 0x19U, 0x29U, 0x46U}},
        {'S', {0x26U, 0x49U, 0x49U, 0x49U, 0x32U}},
        {'T', {0x01U, 0x01U, 0x7FU, 0x01U, 0x01U}},
        {'U', {0x3FU, 0x40U, 0x40U, 0x40U, 0x3FU}},
        {'V', {0x1FU, 0x20U, 0x40U, 0x20U, 0x1FU}},
        {'W', {0x3FU, 0x40U, 0x30U, 0x40U, 0x3FU}},
        {'X', {0x63U, 0x14U, 0x08U, 0x14U, 0x63U}},
        {'Y', {0x03U, 0x04U, 0x78U, 0x04U, 0x03U}},
        {'Z', {0x61U, 0x51U, 0x49U, 0x45U, 0x43U}},
        {'0', {0x3EU, 0x51U, 0x49U, 0x45U, 0x3EU}},
        {'1', {0x00U, 0x42U, 0x7FU, 0x40U, 0x00U}},
        {'2', {0x62U, 0x51U, 0x49U, 0x49U, 0x46U}},
        {'3', {0x22U, 0x41U, 0x49U, 0x49U, 0x36U}},
        {'4', {0x18U, 0x14U, 0x12U, 0x7FU, 0x10U}},
        {'5', {0x2FU, 0x49U, 0x49U, 0x49U, 0x31U}},
        {'6', {0x3EU, 0x49U, 0x49U, 0x49U, 0x32U}},
        {'7', {0x01U, 0x71U, 0x09U, 0x05U, 0x03U}},
        {'8', {0x36U, 0x49U, 0x49U, 0x49U, 0x36U}},
        {'9', {0x26U, 0x49U, 0x49U, 0x49U, 0x3EU}},
        {' ', {0x00U, 0x00U, 0x00U, 0x00U, 0x00U}},
        {':', {0x00U, 0x36U, 0x36U, 0x00U, 0x00U}},
        {'-', {0x08U, 0x08U, 0x08U, 0x08U, 0x08U}},
        {'>', {0x08U, 0x14U, 0x22U, 0x41U, 0x00U}},
        {'<', {0x00U, 0x41U, 0x22U, 0x14U, 0x08U}},
        {'=', {0x14U, 0x14U, 0x14U, 0x14U, 0x14U}},
        {'.', {0x00U, 0x60U, 0x60U, 0x00U, 0x00U}},
        {',', {0x00U, 0x40U, 0x20U, 0x00U, 0x00U}},
        {'/', {0x60U, 0x18U, 0x06U, 0x01U, 0x00U}},
        {'_', {0x40U, 0x40U, 0x40U, 0x40U, 0x40U}},
        {'+', {0x08U, 0x08U, 0x3EU, 0x08U, 0x08U}},
        {'(', {0x00U, 0x1CU, 0x22U, 0x41U, 0x00U}},
        {')', {0x00U, 0x41U, 0x22U, 0x1CU, 0x00U}},
        {'[', {0x00U, 0x7FU, 0x41U, 0x41U, 0x00U}},
        {']', {0x00U, 0x41U, 0x41U, 0x7FU, 0x00U}}
    };
    UINTN index;

    if (character >= 'a' && character <= 'z') {
        character = (char)(character - ('a' - 'A'));
    }

    for (index = 0U; index < sizeof(glyphs) / sizeof(glyphs[0]); ++index) {
        if (glyphs[index].character == character) {
            return &glyphs[index];
        }
    }

    return &glyphs[sizeof(glyphs) / sizeof(glyphs[0]) - 1U];
}

static VOID framebuffer_draw_text(
    const GhostFramebufferInfo_t *framebuffer,
    UINT32 left,
    UINT32 top,
    UINT32 scale,
    UINT32 color,
    const char *text)
{
    const GhostFramebufferGlyph_t *glyph;
    UINT32 character_index;
    UINT32 column;
    UINT32 row;
    UINT32 scale_x;
    UINT32 scale_y;

    if (scale == 0U) {
        return;
    }

    for (character_index = 0U; text[character_index] != '\0'; ++character_index) {
        glyph = framebuffer_find_glyph(text[character_index]);

        for (column = 0U; column < 5U; ++column) {
            for (row = 0U; row < 7U; ++row) {
                if ((glyph->columns[column] & (1U << row)) == 0U) {
                    continue;
                }

                for (scale_x = 0U; scale_x < scale; ++scale_x) {
                    for (scale_y = 0U; scale_y < scale; ++scale_y) {
                        framebuffer_fill_rect(
                            framebuffer,
                            left + column * scale + scale_x,
                            top + row * scale + scale_y,
                            1U,
                            1U,
                            color);
                    }
                }
            }
        }

        left += 6U * scale;
    }
}

static VOID framebuffer_console_render_cell(UINT32 column, UINT32 row)
{
    char text[2];
    char character;
    UINT32 cell_width;
    UINT32 cell_height;
    UINT32 left;
    UINT32 top;

    character = s_framebuffer_console_cells[
        row * GHOST_FRAMEBUFFER_CONSOLE_MAX_COLUMNS + column];
    cell_width = 6U * s_framebuffer_console_scale;
    cell_height = 8U * s_framebuffer_console_scale;
    left = s_framebuffer_console_left + column * cell_width;
    top = s_framebuffer_console_top + row * cell_height;
    framebuffer_fill_rect(
        s_framebuffer_console_info,
        left,
        top,
        cell_width,
        cell_height,
        s_framebuffer_console_background);

    if (character == ' ') {
        return;
    }

    text[0] = character;
    text[1] = '\0';
    framebuffer_draw_text(
        s_framebuffer_console_info,
        left,
        top,
        s_framebuffer_console_scale,
        s_framebuffer_console_foreground,
        text);
}

static VOID framebuffer_console_scroll(VOID)
{
    UINT32 column;
    UINT32 row;

    for (row = 1U; row < s_framebuffer_console_rows; ++row) {
        for (column = 0U; column < s_framebuffer_console_columns; ++column) {
            s_framebuffer_console_cells[
                (row - 1U) * GHOST_FRAMEBUFFER_CONSOLE_MAX_COLUMNS + column] =
                s_framebuffer_console_cells[
                    row * GHOST_FRAMEBUFFER_CONSOLE_MAX_COLUMNS + column];
        }
    }

    row = s_framebuffer_console_rows - 1U;

    for (column = 0U; column < s_framebuffer_console_columns; ++column) {
        s_framebuffer_console_cells[
            row * GHOST_FRAMEBUFFER_CONSOLE_MAX_COLUMNS + column] = ' ';
    }

    for (row = 0U; row < s_framebuffer_console_rows; ++row) {
        for (column = 0U; column < s_framebuffer_console_columns; ++column) {
            framebuffer_console_render_cell(column, row);
        }
    }

    s_framebuffer_console_cursor_row = s_framebuffer_console_rows - 1U;
}

static VOID framebuffer_console_advance_line(VOID)
{
    s_framebuffer_console_cursor_column = 0U;
    ++s_framebuffer_console_cursor_row;

    if (s_framebuffer_console_cursor_row >= s_framebuffer_console_rows) {
        framebuffer_console_scroll();
    }
}

static VOID framebuffer_console_put_printable(char character)
{
    UINT32 cell_index;

    if (s_framebuffer_console_cursor_column >= s_framebuffer_console_columns) {
        framebuffer_console_advance_line();
    }

    cell_index = s_framebuffer_console_cursor_row *
                 GHOST_FRAMEBUFFER_CONSOLE_MAX_COLUMNS +
                 s_framebuffer_console_cursor_column;
    s_framebuffer_console_cells[cell_index] = character;
    framebuffer_console_render_cell(
        s_framebuffer_console_cursor_column,
        s_framebuffer_console_cursor_row);
    ++s_framebuffer_console_cursor_column;
}

static VOID framebuffer_console_initialize(
    const GhostFramebufferInfo_t *framebuffer,
    UINT32 background,
    UINT32 foreground,
    UINT32 scale,
    UINT32 left,
    UINT32 top)
{
    UINT32 column;
    UINT32 row;
    UINT32 available_width;
    UINT32 available_height;
    UINT32 viewport_width;
    UINT32 viewport_height;

    s_framebuffer_console_ready = 0U;

    if (framebuffer->width <= left * 2U || framebuffer->height <= top) {
        return;
    }

    available_width = framebuffer->width - left * 2U;
    available_height = framebuffer->height - top;
    s_framebuffer_console_columns = available_width / (6U * scale);
    s_framebuffer_console_rows = available_height / (8U * scale);

    if (s_framebuffer_console_columns > GHOST_FRAMEBUFFER_CONSOLE_MAX_COLUMNS) {
        s_framebuffer_console_columns = GHOST_FRAMEBUFFER_CONSOLE_MAX_COLUMNS;
    }

    if (s_framebuffer_console_rows > GHOST_FRAMEBUFFER_CONSOLE_MAX_ROWS) {
        s_framebuffer_console_rows = GHOST_FRAMEBUFFER_CONSOLE_MAX_ROWS;
    }

    if (s_framebuffer_console_columns == 0U || s_framebuffer_console_rows == 0U) {
        return;
    }

    s_framebuffer_console_info = framebuffer;
    s_framebuffer_console_scale = scale;
    s_framebuffer_console_left = left;
    s_framebuffer_console_top = top;
    s_framebuffer_console_background = background;
    s_framebuffer_console_foreground = foreground;
    s_framebuffer_console_cursor_column = 0U;
    s_framebuffer_console_cursor_row = 0U;

    for (row = 0U; row < s_framebuffer_console_rows; ++row) {
        for (column = 0U; column < s_framebuffer_console_columns; ++column) {
            s_framebuffer_console_cells[
                row * GHOST_FRAMEBUFFER_CONSOLE_MAX_COLUMNS + column] = ' ';
        }
    }

    viewport_width = s_framebuffer_console_columns * 6U * scale;
    viewport_height = s_framebuffer_console_rows * 8U * scale;
    framebuffer_fill_rect(
        framebuffer,
        left,
        top,
        viewport_width,
        viewport_height,
        background);
    s_framebuffer_console_ready = 1U;
}

VOID ghost_kernel_framebuffer_console_write_byte(UINT8 value)
{
    UINT32 spaces;

    if (s_framebuffer_console_ready == 0U) {
        return;
    }

    if (value == '\r') {
        s_framebuffer_console_cursor_column = 0U;
    }
    else if (value == '\n') {
        framebuffer_console_advance_line();
    }
    else if (value == '\b') {
        if (s_framebuffer_console_cursor_column > 0U) {
            --s_framebuffer_console_cursor_column;
            s_framebuffer_console_cells[
                s_framebuffer_console_cursor_row *
                    GHOST_FRAMEBUFFER_CONSOLE_MAX_COLUMNS +
                s_framebuffer_console_cursor_column] = ' ';
            framebuffer_console_render_cell(
                s_framebuffer_console_cursor_column,
                s_framebuffer_console_cursor_row);
        }
    }
    else if (value == '\t') {
        spaces = 4U - (s_framebuffer_console_cursor_column & 3U);

        while (spaces > 0U) {
            framebuffer_console_put_printable(' ');
            --spaces;
        }
    }
    else if (value >= 0x20U && value <= 0x7EU) {
        framebuffer_console_put_printable((char)value);
    }
}

static UINT8 framebuffer_is_drawable(const GhostBootInfo_t *boot_info)
{
    return (boot_info != (VOID *)0 &&
            (boot_info->flags & GHOST_BOOT_INFO_FLAG_FRAMEBUFFER_VALID) != 0ULL &&
            boot_info->framebuffer.physical_address != 0ULL &&
            boot_info->framebuffer.pixels_per_scan_line != 0U &&
            boot_info->framebuffer.width != 0U &&
            boot_info->framebuffer.height != 0U &&
            (boot_info->framebuffer.pixel_format == PixelBlueGreenRedReserved8BitPerColor ||
             boot_info->framebuffer.pixel_format == PixelRedGreenBlueReserved8BitPerColor))
        ? 1U
        : 0U;
}

static VOID paint_framebuffer_splash(const GhostBootInfo_t *boot_info)
{
    const GhostFramebufferInfo_t *framebuffer;
    UINT32 background;
    UINT32 logo_size;
    UINT32 title_scale;
    UINT32 title_width;
    UINT32 title_left;
    UINT32 logo_top;

    if (!framebuffer_is_drawable(boot_info)) {
        return;
    }

    framebuffer = &boot_info->framebuffer;
    background = framebuffer_color(framebuffer, 8U, 14U, 24U);
    framebuffer_fill_rect(
        framebuffer,
        0U,
        0U,
        framebuffer->width,
        framebuffer->height,
        background);
    logo_size = (framebuffer->width < framebuffer->height
        ? framebuffer->width
        : framebuffer->height) / 3U;
    if (logo_size > 192U) {
        logo_size = 192U;
    }
    logo_top = (framebuffer->height - logo_size) / 2U;
    framebuffer_draw_logo(
        framebuffer,
        (framebuffer->width - logo_size) / 2U,
        logo_top,
        logo_size,
        logo_size);

    title_scale = framebuffer->width >= 800U ? 2U : 1U;
    title_width = 12U * 6U * title_scale;
    title_left = framebuffer->width > title_width
        ? (framebuffer->width - title_width) / 2U
        : 0U;
    if (logo_top + logo_size + 12U + 7U * title_scale <= framebuffer->height) {
        framebuffer_draw_text(
            framebuffer,
            title_left,
            logo_top + logo_size + 12U,
            title_scale,
            framebuffer_color(framebuffer, 235U, 243U, 250U),
            "GHOST KERNEL");
    }
}

static VOID paint_framebuffer(const GhostBootInfo_t *boot_info)
{
    const GhostFramebufferInfo_t *framebuffer;
    UINT32 background;
    UINT32 panel;
    UINT32 title;
    UINT32 accent;
    UINT32 scale;

    if (!framebuffer_is_drawable(boot_info)) {
        return;
    }

    framebuffer = &boot_info->framebuffer;
    background = framebuffer_color(framebuffer, 8U, 14U, 24U);
    panel = framebuffer_color(framebuffer, 18U, 30U, 45U);
    title = framebuffer_color(framebuffer, 235U, 243U, 250U);
    accent = framebuffer_color(framebuffer, 40U, 190U, 190U);

    framebuffer_fill_rect(
        framebuffer,
        0U,
        0U,
        framebuffer->width,
        framebuffer->height,
        background);
    scale = (framebuffer->width >= 800U) ? 2U : 1U;
    framebuffer_fill_rect(framebuffer, 0U, 0U, framebuffer->width, 40U, panel);
    framebuffer_fill_rect(framebuffer, 0U, 40U, framebuffer->width, 3U, accent);
    framebuffer_draw_logo(framebuffer, 8U, 4U, 32U, 32U);
    framebuffer_draw_text(framebuffer, 48U, 10U, scale, title, "GHOST KERNEL TERMINAL");
    framebuffer_console_initialize(framebuffer, background, title, scale, 16U, 48U);
}

static VOID halt_forever(VOID)
{
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}

static UINT8 kernel_monitor_command_equals(const char *command, const char *expected)
{
    UINTN index;

    index = 0U;

    while (command[index] != '\0' && expected[index] != '\0') {
        if (command[index] != expected[index]) {
            return 0U;
        }

        ++index;
    }

    return (command[index] == '\0' && expected[index] == '\0') ? 1U : 0U;
}

static VOID kernel_monitor_print_memory(VOID)
{
    GhostPmmStats_t stats;

    ghost_pmm_get_stats(&stats);
    ghost_kernel_console_write_ascii("pages_total=");
    ghost_kernel_console_write_u64_decimal(stats.total_pages);
    ghost_kernel_console_write_ascii(" pages_usable=");
    ghost_kernel_console_write_u64_decimal(stats.usable_pages);
    ghost_kernel_console_write_ascii(" pages_free=");
    ghost_kernel_console_write_u64_decimal(stats.free_pages);
    ghost_kernel_console_write_ascii(" bitmap_physical=");
    ghost_kernel_console_write_u64_hex(stats.bitmap_base_address);
    ghost_kernel_console_write_ascii("\r\n");
}

static VOID kernel_monitor_print_vmm(const GhostVmmContext_t *vmm_context)
{
    ghost_kernel_console_write_ascii("root_physical=");
    ghost_kernel_console_write_u64_hex(vmm_context->root_physical_address);
    ghost_kernel_console_write_ascii(" kernel_virtual=");
    ghost_kernel_console_write_u64_hex(vmm_context->kernel_virtual_base);
    ghost_kernel_console_write_ascii(" direct_map=");
    ghost_kernel_console_write_u64_hex(vmm_context->direct_map_base);
    ghost_kernel_console_write_ascii(" identity_map=off nx=on\r\n");
}

static VOID kernel_monitor_print_heap(VOID)
{
    GhostHeapStats_t stats;
    UINT32 status;

    status = ghost_heap_get_stats(&stats);

    if (status != GHOST_HEAP_SUCCESS) {
        ghost_kernel_console_write_ascii("heap unavailable status=");
        ghost_kernel_console_write_u64_decimal(status);
        ghost_kernel_console_write_ascii("\r\n");
        return;
    }

    ghost_kernel_console_write_ascii("arenas=");
    ghost_kernel_console_write_u64_decimal(stats.arena_count);
    ghost_kernel_console_write_ascii(" total_bytes=");
    ghost_kernel_console_write_u64_decimal(stats.total_bytes);
    ghost_kernel_console_write_ascii(" allocated_bytes=");
    ghost_kernel_console_write_u64_decimal(stats.allocated_bytes);
    ghost_kernel_console_write_ascii(" free_bytes=");
    ghost_kernel_console_write_u64_decimal(stats.free_bytes);
    ghost_kernel_console_write_ascii(" allocations=");
    ghost_kernel_console_write_u64_decimal(stats.allocation_count);
    ghost_kernel_console_write_ascii("\r\n");
}

static VOID kernel_monitor_print_usb(VOID)
{
    GhostXhciInfo_t info;
    UINT32 status;

    status = ghost_xhci_get_info(&info);

    if (status != GHOST_XHCI_SUCCESS) {
        ghost_kernel_console_write_ascii("xHCI unavailable status=");
        ghost_kernel_console_write_u64_decimal(status);
        ghost_kernel_console_write_ascii("\r\n");
        return;
    }

    ghost_kernel_console_write_ascii("xHCI bdf=");
    ghost_kernel_console_write_u64_decimal(info.bus);
    ghost_kernel_console_write_ascii(":");
    ghost_kernel_console_write_u64_decimal(info.device);
    ghost_kernel_console_write_ascii(".");
    ghost_kernel_console_write_u64_decimal(info.function);
    ghost_kernel_console_write_ascii(" vendor=");
    ghost_kernel_console_write_u64_hex(info.vendor_id);
    ghost_kernel_console_write_ascii(" device=");
    ghost_kernel_console_write_u64_hex(info.device_id);
    ghost_kernel_console_write_ascii(" hci_version=");
    ghost_kernel_console_write_u64_hex(info.hci_version);
    ghost_kernel_console_write_ascii(" cap_length=");
    ghost_kernel_console_write_u64_decimal(info.capability_length);
    ghost_kernel_console_write_ascii(" ports=");
    ghost_kernel_console_write_u64_decimal(info.max_ports);
    ghost_kernel_console_write_ascii(" connected_ports=");
    ghost_kernel_console_write_u64_decimal(info.connected_ports);
    ghost_kernel_console_write_ascii(" first_port=");
    ghost_kernel_console_write_u64_decimal(info.connected_port);
    ghost_kernel_console_write_ascii(" speed=");
    ghost_kernel_console_write_u64_decimal(info.port_speed);
    ghost_kernel_console_write_ascii(" slots=");
    ghost_kernel_console_write_u64_decimal(info.enabled_slots);
    ghost_kernel_console_write_ascii(" addressed=");
    ghost_kernel_console_write_u64_decimal(info.addressed_devices);
    ghost_kernel_console_write_ascii(" keyboard_ready=");
    ghost_kernel_console_write_u64_decimal(info.keyboard_ready);
    ghost_kernel_console_write_ascii(" bme=");
    ghost_kernel_console_write_ascii(info.bus_master_enabled ? "on" : "off");
    ghost_kernel_console_write_ascii(" usb_device=");
    ghost_kernel_console_write_u64_hex(info.usb_vendor_id);
    ghost_kernel_console_write_ascii(":");
    ghost_kernel_console_write_u64_hex(info.usb_product_id);
    ghost_kernel_console_write_ascii(" keyboard_endpoint=");
    ghost_kernel_console_write_u64_hex(info.keyboard_endpoint);
    ghost_kernel_console_write_ascii(" interval=");
    ghost_kernel_console_write_u64_decimal(info.keyboard_interval);
    ghost_kernel_console_write_ascii(" max_packet=");
    ghost_kernel_console_write_u64_decimal(info.keyboard_max_packet);
    ghost_kernel_console_write_ascii(" bar0=");
    ghost_kernel_console_write_u64_hex(info.bar_physical_address);
    ghost_kernel_console_write_ascii(" pci_command=");
    ghost_kernel_console_write_u64_hex(info.pci_command);
    ghost_kernel_console_write_ascii(" bus_master=");
    ghost_kernel_console_write_ascii(info.bus_master_enabled ? "on" : "off");
    ghost_kernel_console_write_ascii(" reset=ok\r\n");
}

static VOID kernel_stage0_report_xhci(UINT32 status)
{
    GhostXhciInfo_t info;

    if (status == GHOST_XHCI_SUCCESS) {
        status = ghost_xhci_get_info(&info);
    }

    if (status != GHOST_XHCI_SUCCESS) {
        ghost_kernel_console_write_ascii("kernel_stage0 usb_xhci_unavailable status=");
        ghost_kernel_console_write_u64_decimal(status);
        ghost_kernel_console_write_ascii("\r\n");
        return;
    }

    ghost_kernel_console_write_ascii("kernel_stage0 usb_xhci_ready bdf=");
    ghost_kernel_console_write_u64_decimal(info.bus);
    ghost_kernel_console_write_ascii(":");
    ghost_kernel_console_write_u64_decimal(info.device);
    ghost_kernel_console_write_ascii(".");
    ghost_kernel_console_write_u64_decimal(info.function);
    ghost_kernel_console_write_ascii(" vendor=");
    ghost_kernel_console_write_u64_hex(info.vendor_id);
    ghost_kernel_console_write_ascii(" device=");
    ghost_kernel_console_write_u64_hex(info.device_id);
    ghost_kernel_console_write_ascii(" hci_version=");
    ghost_kernel_console_write_u64_hex(info.hci_version);
    ghost_kernel_console_write_ascii(" cap_length=");
    ghost_kernel_console_write_u64_decimal(info.capability_length);
    ghost_kernel_console_write_ascii(" ports=");
    ghost_kernel_console_write_u64_decimal(info.max_ports);
    ghost_kernel_console_write_ascii(" connected_ports=");
    ghost_kernel_console_write_u64_decimal(info.connected_ports);
    ghost_kernel_console_write_ascii(" first_port=");
    ghost_kernel_console_write_u64_decimal(info.connected_port);
    ghost_kernel_console_write_ascii(" speed=");
    ghost_kernel_console_write_u64_decimal(info.port_speed);
    ghost_kernel_console_write_ascii(" bar0=");
    ghost_kernel_console_write_u64_hex(info.bar_physical_address);
    ghost_kernel_console_write_ascii(" pci_command=");
    ghost_kernel_console_write_u64_hex(info.pci_command);
    ghost_kernel_console_write_ascii(" bus_master=off reset=ok\r\n");
}

static VOID kernel_stage0_report_iommu_discovery(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context)
{
    static GhostAcpiDmarInfo_t dmar_info;
    static GhostAcpiIvrsInfo_t ivrs_info;
    UINT32 dmar_status;
    UINT32 ivrs_status;

    dmar_status = ghost_acpi_parse_dmar(boot_info, vmm_context, &dmar_info);
    ivrs_status = ghost_acpi_parse_ivrs(boot_info, vmm_context, &ivrs_info);
    ghost_kernel_console_write_ascii("kernel_stage0 iommu_discovery dmar=");

    if (dmar_status == GHOST_ACPI_SUCCESS) {
        ghost_kernel_console_write_u64_decimal(dmar_info.unit_count);
        ghost_kernel_console_write_ascii(" dmar_opt_out=");
        ghost_kernel_console_write_u64_decimal(
            (dmar_info.flags & GHOST_ACPI_DMAR_FLAG_DMA_REMAP_OPT_OUT) != 0U ? 1U : 0U);
    }
    else {
        ghost_kernel_console_write_ascii("status:");
        ghost_kernel_console_write_u64_decimal(dmar_status);
        ghost_kernel_console_write_ascii(" dmar_opt_out=unknown");
    }

    ghost_kernel_console_write_ascii(" ivrs=");

    if (ivrs_status == GHOST_ACPI_SUCCESS) {
        ghost_kernel_console_write_u64_decimal(ivrs_info.unit_count);
        ghost_kernel_console_write_ascii(" ivinfo=");
        ghost_kernel_console_write_u64_hex(ivrs_info.info);

        for (UINT32 unit_index = 0U; unit_index < ivrs_info.unit_count; ++unit_index) {
            const GhostAcpiIvrsUnit_t *unit;

            unit = &ivrs_info.units[unit_index];
            ghost_kernel_console_write_ascii(" [ivhd=");
            ghost_kernel_console_write_u64_hex(unit->type);
            ghost_kernel_console_write_ascii(" id=");
            ghost_kernel_console_write_u64_hex(unit->iommu_device_id);
            ghost_kernel_console_write_ascii(" segment=");
            ghost_kernel_console_write_u64_decimal(unit->segment_group);
            ghost_kernel_console_write_ascii(" base=");
            ghost_kernel_console_write_u64_hex(unit->register_base);
            ghost_kernel_console_write_ascii(" flags=");
            ghost_kernel_console_write_u64_hex(unit->flags);
            ghost_kernel_console_write_ascii(" cap=");
            ghost_kernel_console_write_u64_hex(unit->capability_offset);
            ghost_kernel_console_write_ascii(" info=");
            ghost_kernel_console_write_u64_hex(unit->info);
            ghost_kernel_console_write_ascii(" attrs=");
            ghost_kernel_console_write_u64_hex(unit->attributes);
            ghost_kernel_console_write_ascii(" entries=");
            ghost_kernel_console_write_u64_decimal(unit->device_entry_count);
            ghost_kernel_console_write_ascii(" all=");
            ghost_kernel_console_write_u64_decimal(unit->includes_all_devices);

            for (UINT32 entry_index = 0U; entry_index < unit->device_entry_count; ++entry_index) {
                ghost_kernel_console_write_ascii(" e=");
                ghost_kernel_console_write_u64_hex(unit->device_entries[entry_index].type);
                ghost_kernel_console_write_ascii(":");
                ghost_kernel_console_write_u64_hex(unit->device_entries[entry_index].device_id);
                ghost_kernel_console_write_ascii("/");
                ghost_kernel_console_write_u64_hex(unit->device_entries[entry_index].data_setting);
            }

            ghost_kernel_console_write_ascii("]");
        }
    }
    else {
        ghost_kernel_console_write_ascii("status:");
        ghost_kernel_console_write_u64_decimal(ivrs_status);
    }

    ghost_kernel_console_write_ascii(" dma_translation=not_initialized\r\n");
}

static UINT32 kernel_stage0_iommu_map_smoke_test(
    const GhostBootInfo_t *boot_info,
    const GhostVmmContext_t *vmm_context)
{
    GhostIommuDevice_t device;
    GhostXhciInfo_t xhci_info;
    UINT64 physical_page;
    UINT32 disable_status;
    UINT32 status;

    status = ghost_xhci_get_info(&xhci_info);

    if (status != GHOST_XHCI_SUCCESS) {
        return GHOST_IOMMU_ERROR_NOT_FOUND;
    }

    physical_page = ghost_pmm_alloc_page();

    if (physical_page == 0ULL) {
        return GHOST_IOMMU_ERROR_NO_MEMORY;
    }

    device.segment = 0U;
    device.bus = xhci_info.bus;
    device.device = xhci_info.device;
    device.function = xhci_info.function;

    status = ghost_pci_set_bus_master(boot_info, vmm_context, &device, 1U);

    if (status == GHOST_PCI_SUCCESS) {
        disable_status = ghost_pci_set_bus_master(boot_info, vmm_context, &device, 0U);
        return (disable_status == GHOST_PCI_SUCCESS)
            ? GHOST_IOMMU_ERROR_HARDWARE
            : disable_status;
    }

    if (status != GHOST_PCI_ERROR_DMA_ISOLATION) {
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    status = ghost_iommu_map_identity_pages(
        &device,
        physical_page,
        1ULL,
        GHOST_IOMMU_DMA_READ | GHOST_IOMMU_DMA_WRITE);

    if (status != GHOST_IOMMU_SUCCESS) {
        /* A failed backend update may be partial; keep the page reserved. */
        return status;
    }

    if (!ghost_iommu_device_translation_ready(&device)) {
        status = ghost_iommu_unmap_identity_pages(&device, physical_page, 1ULL);

        if (status == GHOST_IOMMU_SUCCESS) {
            ghost_pmm_free_page(physical_page);
            return GHOST_IOMMU_ERROR_UNSUPPORTED;
        }

        return status;
    }

    status = ghost_iommu_unmap_identity_pages(&device, physical_page, 1ULL);

    if (status != GHOST_IOMMU_SUCCESS) {
        /* Do not recycle memory while a stale hardware translation may remain. */
        return status;
    }

    ghost_pmm_free_page(physical_page);

    status = ghost_pci_set_bus_master(boot_info, vmm_context, &device, 1U);

    if (status == GHOST_PCI_SUCCESS) {
        disable_status = ghost_pci_set_bus_master(boot_info, vmm_context, &device, 0U);
        return (disable_status == GHOST_PCI_SUCCESS)
            ? GHOST_IOMMU_ERROR_HARDWARE
            : disable_status;
    }

    if (status != GHOST_PCI_ERROR_DMA_ISOLATION) {
        return GHOST_IOMMU_ERROR_HARDWARE;
    }

    return GHOST_IOMMU_SUCCESS;
}

static VOID kernel_monitor_run(const GhostVmmContext_t *vmm_context)
{
    char   command[GHOST_KERNEL_MONITOR_LINE_CAPACITY];
    UINT32 read_result;

    if (!ghost_kernel_console_uart_available()) {
        ghost_kernel_console_write_ascii("kernel_monitor unavailable: COM1 not detected\r\n");
        halt_forever();
    }

    ghost_kernel_console_write_ascii("ghOSt diagnostic monitor; type help\r\n");

    for (;;) {
        ghost_kernel_console_write_ascii("ghOSt> ");
        read_result = ghost_kernel_console_read_line(
            command,
            sizeof(command) / sizeof(command[0]));

        if (read_result == GHOST_KERNEL_CONSOLE_ERROR_LINE_TOO_LONG) {
            continue;
        }

        if (read_result != GHOST_KERNEL_CONSOLE_SUCCESS) {
            ghost_kernel_console_write_ascii("kernel_monitor input_failed status=");
            ghost_kernel_console_write_u64_decimal(read_result);
            ghost_kernel_console_write_ascii("\r\n");
            halt_forever();
        }

        if (command[0] == '\0') {
            continue;
        }

        if (kernel_monitor_command_equals(command, "help")) {
            ghost_kernel_console_write_ascii("help version meminfo vmm heap usb ticks halt\r\n");
        }
        else if (kernel_monitor_command_equals(command, "version")) {
            ghost_kernel_console_write_ascii("ghOSt kernel v" GHOST_VERSION_STRING "\r\n");
        }
        else if (kernel_monitor_command_equals(command, "meminfo")) {
            kernel_monitor_print_memory();
        }
        else if (kernel_monitor_command_equals(command, "vmm")) {
            kernel_monitor_print_vmm(vmm_context);
        }
        else if (kernel_monitor_command_equals(command, "heap")) {
            kernel_monitor_print_heap();
        }
        else if (kernel_monitor_command_equals(command, "usb")) {
            kernel_monitor_print_usb();
        }
        else if (kernel_monitor_command_equals(command, "ticks")) {
            if (ghost_apic_timer_ready()) {
                ghost_kernel_console_write_ascii("timer_hz=100 ticks=");
                ghost_kernel_console_write_u64_decimal(ghost_apic_timer_ticks());
                ghost_kernel_console_write_ascii("\r\n");
            }
            else {
                ghost_kernel_console_write_ascii("timer unavailable\r\n");
            }
        }
        else if (kernel_monitor_command_equals(command, "halt")) {
            ghost_kernel_console_write_ascii("kernel_monitor halting\r\n");
            halt_forever();
        }
        else {
            ghost_kernel_console_write_ascii("unknown command\r\n");
        }
    }
}

#if defined(GHOST_TEST_EXECUTE_PROTECT_HANDLER)
__attribute__((noinline, used)) VOID ghost_vmm_execute_protection_test_failed(VOID)
{
    ghost_kernel_console_write_ascii("kernel_stage0 nx_test_failed_executed\r\n");
    halt_forever();
}
#endif

VOID kernel_stage0_higher_half_main(const GhostBootInfo_t *boot_info)
{
    const GhostVmmContext_t *vmm_context;
    GhostPmmStats_t pmm_stats;
    GhostPciQuiesceStats_t pci_quiesce_stats;
    volatile UINT64 *direct_page;
    volatile UINT64 *virtual_page;
    UINT64 current_instruction_pointer;
    UINT64 physical_page;
    UINT64 unmapped_physical_page;
    UINT64 test_value;
#if defined(GHOST_TEST_WRITE_PROTECT_HANDLER)
    UINT64 write_protect_test_address;
#endif
#if defined(GHOST_TEST_EXECUTE_PROTECT_HANDLER)
    UINT64 nx_test_high_address;
    UINT64 nx_test_physical_address;
    UINT64 nx_test_direct_address;
#endif
    UINT32 vmm_result;
    UINT32 apic_result;
    UINT32 heap_result;
    UINT32 xhci_result;
    UINT32 pci_result;
    UINT32 iommu_result;
    UINT32 iommu_status_result;
    UINT32 iommu_dmar_status;
    UINT32 iommu_ivrs_status;
    UINT8 heap_ready;

    vmm_context = ghost_vmm_context();
    __asm__ volatile("lea 0(%%rip), %0" : "=r"(current_instruction_pointer));

    if (boot_info == (VOID *)0 ||
        vmm_context == (VOID *)0 ||
        current_instruction_pointer < vmm_context->kernel_virtual_base ||
        current_instruction_pointer - vmm_context->kernel_virtual_base >=
            boot_info->kernel_payload.size_bytes) {
        ghost_kernel_console_write_ascii("kernel_stage0 higher_half_invalid\r\n");
        halt_forever();
    }

    ghost_kernel_console_write_ascii("kernel_stage0 higher_half_ok rip=");
    ghost_kernel_console_write_u64_hex(current_instruction_pointer);
    ghost_kernel_console_write_ascii("\r\n");
    paint_framebuffer_splash(boot_info);

    vmm_result = ghost_pmm_rebase_direct_map(vmm_context->direct_map_base);

    if (vmm_result != GHOST_PMM_SUCCESS) {
        ghost_kernel_console_write_ascii("kernel_stage0 pmm_rebase_failed result=");
        ghost_kernel_console_write_u64_decimal(vmm_result);
        ghost_kernel_console_write_ascii("\r\n");
        halt_forever();
    }

    ghost_interrupts_relocate_to_high(
        GHOST_VMM_KERNEL_STACK_BASE + boot_info->kernel_stack.size_bytes);
    vmm_result = ghost_vmm_drop_identity_map(boot_info);

    if (vmm_result != GHOST_VMM_SUCCESS) {
        ghost_kernel_console_write_ascii("kernel_stage0 identity_map_removal_failed result=");
        ghost_kernel_console_write_u64_decimal(vmm_result);
        ghost_kernel_console_write_ascii("\r\n");
        halt_forever();
    }

    ghost_kernel_console_write_ascii("kernel_stage0 identity_map_removed\r\n");
    ghost_kernel_console_write_ascii("kernel_stage0 stack_guard_ready guard_page=");
    ghost_kernel_console_write_u64_hex(
        GHOST_VMM_KERNEL_STACK_BASE - GHOST_VMM_PAGE_SIZE);
    ghost_kernel_console_write_ascii(" stack_top=");
    ghost_kernel_console_write_u64_hex(
        GHOST_VMM_KERNEL_STACK_BASE + boot_info->kernel_stack.size_bytes);
    ghost_kernel_console_write_ascii("\r\n");

#if defined(GHOST_TEST_WRITE_PROTECT_HANDLER)
    __asm__ volatile("lea kernel_stage0_higher_half_main(%%rip), %0" : "=r"(write_protect_test_address));
    ghost_kernel_console_write_ascii("kernel_stage0 exception_test_trigger text_write\r\n");
    *(volatile UINT8 *)(UINTN)write_protect_test_address = 0x90U;
    ghost_kernel_console_write_ascii("kernel_stage0 write_protect_test_failed\r\n");
    halt_forever();
#elif defined(GHOST_TEST_EXECUTE_PROTECT_HANDLER)
    __asm__ volatile(
        "lea ghost_vmm_execute_protection_test_failed(%%rip), %0"
        : "=r"(nx_test_high_address));

    if (nx_test_high_address < vmm_context->kernel_virtual_base) {
        ghost_kernel_console_write_ascii("kernel_stage0 nx_test_address_invalid\r\n");
        halt_forever();
    }

    nx_test_physical_address = vmm_context->kernel_physical_base +
        (nx_test_high_address - vmm_context->kernel_virtual_base);
    nx_test_direct_address = ghost_vmm_physical_to_direct(
        vmm_context,
        nx_test_physical_address);

    if (nx_test_direct_address == 0ULL) {
        ghost_kernel_console_write_ascii("kernel_stage0 nx_test_direct_map_invalid\r\n");
        halt_forever();
    }

    ghost_kernel_console_write_ascii("kernel_stage0 exception_test_trigger execute_nx_alias\r\n");
    ((VOID (*)(VOID))(UINTN)nx_test_direct_address)();
    ghost_kernel_console_write_ascii("kernel_stage0 nx_test_returned\r\n");
    halt_forever();
#elif defined(GHOST_TEST_STACK_GUARD_HANDLER)
    ghost_kernel_console_write_ascii("kernel_stage0 stack_guard_test_trigger\r\n");
    *(volatile UINT8 *)(UINTN)(GHOST_VMM_KERNEL_STACK_BASE - GHOST_VMM_PAGE_SIZE) = 0xA5U;
    ghost_kernel_console_write_ascii("kernel_stage0 stack_guard_test_failed\r\n");
    halt_forever();
#elif defined(GHOST_TEST_PAGE_FAULT_HANDLER)
    ghost_kernel_console_write_ascii("kernel_stage0 exception_test_trigger vector=14\r\n");
    __asm__ volatile(
        "xor %%eax, %%eax\n\t"
        "movq (%%rax), %%rax"
        :
        :
        : "rax", "memory");
#elif defined(GHOST_TEST_GENERAL_PROTECTION_HANDLER)
    ghost_kernel_console_write_ascii("kernel_stage0 exception_test_trigger vector=13\r\n");
    __asm__ volatile(
        "movabsq $0x0000800000000000, %%rax\n\t"
        "movq $0, (%%rax)"
        :
        :
        : "rax", "memory");
#elif defined(GHOST_TEST_EXCEPTION_HANDLERS)
    ghost_kernel_console_write_ascii("kernel_stage0 exception_test_trigger vector=3\r\n");
    __asm__ volatile("int3");
#endif

    physical_page = ghost_pmm_alloc_page();

    if (physical_page == 0ULL) {
        ghost_kernel_console_write_ascii("kernel_stage0 vmm_test_alloc_failed\r\n");
        halt_forever();
    }

    vmm_result = ghost_vmm_map_page(
        vmm_context,
        0xFFFF900000100000ULL,
        physical_page,
        GHOST_VMM_FLAG_PRESENT |
            GHOST_VMM_FLAG_WRITABLE |
            GHOST_VMM_FLAG_NO_EXECUTE);

    if (vmm_result != GHOST_VMM_SUCCESS) {
        ghost_pmm_free_page(physical_page);
        ghost_kernel_console_write_ascii("kernel_stage0 vmm_map_failed result=");
        ghost_kernel_console_write_u64_decimal(vmm_result);
        ghost_kernel_console_write_ascii("\r\n");
        halt_forever();
    }

    virtual_page = (volatile UINT64 *)(UINTN)0xFFFF900000100000ULL;
    direct_page = (volatile UINT64 *)(UINTN)ghost_vmm_physical_to_direct(vmm_context, physical_page);
    test_value = 0x47484F5354564D4DULL;
    *virtual_page = test_value;

    if (direct_page == (VOID *)0 || *direct_page != test_value) {
        vmm_result = ghost_vmm_unmap_page(
            vmm_context,
            0xFFFF900000100000ULL,
            &unmapped_physical_page);

        if (vmm_result == GHOST_VMM_SUCCESS && unmapped_physical_page == physical_page) {
            ghost_pmm_free_page(physical_page);
        }

        ghost_kernel_console_write_ascii("kernel_stage0 vmm_direct_map_test_failed\r\n");
        halt_forever();
    }

    vmm_result = ghost_vmm_unmap_page(
        vmm_context,
        0xFFFF900000100000ULL,
        &unmapped_physical_page);

    if (vmm_result != GHOST_VMM_SUCCESS || unmapped_physical_page != physical_page) {
        ghost_kernel_console_write_ascii("kernel_stage0 vmm_unmap_failed result=");
        ghost_kernel_console_write_u64_decimal(vmm_result);
        ghost_kernel_console_write_ascii("\r\n");
        halt_forever();
    }

    ghost_pmm_free_page(physical_page);
    ghost_kernel_console_write_ascii("kernel_stage0 vmm_map_unmap_ok\r\n");

    pci_result = ghost_pci_quiesce_bus_masters(
        boot_info,
        vmm_context,
        &pci_quiesce_stats);

    if (pci_result != GHOST_PCI_SUCCESS) {
        ghost_kernel_console_write_ascii("kernel_stage0 pci_busmaster_quiesce_failed status=");
        ghost_kernel_console_write_u64_decimal(pci_result);
        ghost_kernel_console_write_ascii("; halting to prevent unisolated DMA\r\n");
        halt_forever();
    }

    ghost_kernel_console_write_ascii("kernel_stage0 pci_dma_quiesced buses=");
    ghost_kernel_console_write_u64_decimal(pci_quiesce_stats.buses_scanned);
    ghost_kernel_console_write_ascii(" functions=");
    ghost_kernel_console_write_u64_decimal(pci_quiesce_stats.functions_seen);
    ghost_kernel_console_write_ascii(" bus_masters_cleared=");
    ghost_kernel_console_write_u64_decimal(pci_quiesce_stats.bus_masters_cleared);
    ghost_kernel_console_write_ascii("\r\n");

    xhci_result = ghost_xhci_initialize(boot_info, vmm_context);
    kernel_stage0_report_xhci(xhci_result);
    kernel_stage0_report_iommu_discovery(boot_info, vmm_context);
    iommu_result = ghost_iommu_initialize(boot_info, vmm_context);

    if (iommu_result == GHOST_IOMMU_SUCCESS) {
        UINT32 map_test_result;

        ghost_kernel_console_write_ascii("kernel_stage0 iommu_dma_translation_ready backend=");

        if (ghost_iommu_backend_kind() == GHOST_IOMMU_BACKEND_VTD) {
            ghost_kernel_console_write_ascii("vtd");
        }
        else if (ghost_iommu_backend_kind() == GHOST_IOMMU_BACKEND_AMDVI) {
            ghost_kernel_console_write_ascii("amdvi");
        }
        else {
            ghost_kernel_console_write_ascii("unknown");
        }

        ghost_kernel_console_write_ascii(" bus_master=off\r\n");
        map_test_result = kernel_stage0_iommu_map_smoke_test(boot_info, vmm_context);

        if (map_test_result == GHOST_IOMMU_SUCCESS) {
            ghost_kernel_console_write_ascii("kernel_stage0 iommu_dma_map_test_ok bme=off\r\n");
        }
        else if (map_test_result == GHOST_IOMMU_ERROR_NOT_FOUND) {
            ghost_kernel_console_write_ascii("kernel_stage0 iommu_dma_map_test_skipped xhci_unavailable\r\n");
        }
        else {
            ghost_kernel_console_write_ascii("kernel_stage0 iommu_dma_map_test_failed status=");
            ghost_kernel_console_write_u64_decimal(map_test_result);
            ghost_kernel_console_write_ascii(" bme=off\r\n");
        }

        if (map_test_result == GHOST_IOMMU_SUCCESS) {
            UINT32 xhci_start_result;
            GhostXhciInfo_t xhci_info;

            xhci_start_result = ghost_xhci_start(boot_info, vmm_context);

            if (xhci_start_result == GHOST_XHCI_SUCCESS &&
                ghost_xhci_get_info(&xhci_info) == GHOST_XHCI_SUCCESS) {
                ghost_kernel_console_write_ascii("kernel_stage0 xhci_command_engine_ready slots=");
                ghost_kernel_console_write_u64_decimal(xhci_info.enabled_slots);
                ghost_kernel_console_write_ascii(" addressed=");
                ghost_kernel_console_write_u64_decimal(xhci_info.addressed_devices);
                ghost_kernel_console_write_ascii(" keyboard_ready=");
                ghost_kernel_console_write_u64_decimal(xhci_info.keyboard_ready);
                ghost_kernel_console_write_ascii(" bme=");
                ghost_kernel_console_write_ascii(xhci_info.bus_master_enabled ? "on" : "off");
                ghost_kernel_console_write_ascii(" usb_device=");
                ghost_kernel_console_write_u64_hex(xhci_info.usb_vendor_id);
                ghost_kernel_console_write_ascii(":");
                ghost_kernel_console_write_u64_hex(xhci_info.usb_product_id);
                ghost_kernel_console_write_ascii(" dma_mapped=restricted interrupts=off\r\n");
            }
            else {
                ghost_kernel_console_write_ascii("kernel_stage0 xhci_start_failed status=");
                ghost_kernel_console_write_u64_decimal(xhci_start_result);
                ghost_kernel_console_write_ascii("\r\n");
            }
        }
    }
    else {
        iommu_status_result = ghost_iommu_get_acpi_discovery_status(
            &iommu_dmar_status,
            &iommu_ivrs_status);
        ghost_kernel_console_write_ascii("kernel_stage0 iommu_translation_unavailable status=");
        ghost_kernel_console_write_u64_decimal(iommu_result);
        if (iommu_status_result == GHOST_IOMMU_SUCCESS) {
            ghost_kernel_console_write_ascii(" dmar_status=");
            ghost_kernel_console_write_u64_decimal(iommu_dmar_status);
            ghost_kernel_console_write_ascii(" ivrs_status=");
            ghost_kernel_console_write_u64_decimal(iommu_ivrs_status);
        }
        else {
            ghost_kernel_console_write_ascii(" discovery_status=");
            ghost_kernel_console_write_u64_decimal(iommu_status_result);
        }
        ghost_kernel_console_write_ascii(" bus_master=off\r\n");
    }

    ghost_pmm_get_stats(&pmm_stats);
    ghost_kernel_console_write_ascii("kernel_stage0 pmm_after_vmm pages_free=");
    ghost_kernel_console_write_u64_decimal(pmm_stats.free_pages);
    ghost_kernel_console_write_ascii("\r\n");

    heap_result = ghost_heap_initialize();
    heap_ready = 0U;

    if (heap_result == GHOST_HEAP_SUCCESS) {
        heap_result = ghost_heap_self_test();

        if (heap_result != GHOST_HEAP_SUCCESS) {
            ghost_kernel_console_write_ascii("kernel_stage0 heap_self_test_failed result=");
            ghost_kernel_console_write_u64_decimal(heap_result);
            ghost_kernel_console_write_ascii("\r\n");
            halt_forever();
        }

        heap_ready = 1U;
        ghost_kernel_console_write_ascii("kernel_stage0 heap_ready\r\n");
#if defined(GHOST_HEAP_TEST_EXHAUSTION)
        ghost_kernel_console_write_ascii("kernel_stage0 heap_capacity_test_ok\r\n");
#endif
    }
    else {
        ghost_kernel_console_write_ascii("kernel_stage0 heap_unavailable result=");
        ghost_kernel_console_write_u64_decimal(heap_result);
        ghost_kernel_console_write_ascii("\r\n");
    }

    if ((boot_info->flags & GHOST_BOOT_INFO_FLAG_FRAMEBUFFER_VALID) != 0ULL) {
        paint_framebuffer(boot_info);
        ghost_kernel_console_write_ascii("kernel_stage0 framebuffer_ok\r\n");
    }
    else {
        ghost_kernel_console_write_ascii("kernel_stage0 headless_ok\r\n");
    }

    apic_result = ghost_apic_initialize(boot_info, vmm_context);

    if (apic_result == GHOST_APIC_SUCCESS) {
        ghost_kernel_console_write_ascii("kernel_stage0 apic_ready mode=");
        ghost_kernel_console_write_ascii(ghost_apic_x2apic_enabled() ? "x2apic" : "xapic");
        ghost_kernel_console_write_ascii(" timer_hz=100 uart_irq=");
        ghost_kernel_console_write_ascii(ghost_apic_uart_irq_ready() ? "on\r\n" : "off\r\n");
    }
    else {
        ghost_kernel_console_write_ascii("kernel_stage0 apic_unavailable status=");
        ghost_kernel_console_write_u64_decimal(apic_result);
        ghost_kernel_console_write_ascii(" interrupts_disabled\r\n");
    }

    if (!heap_ready) {
        ghost_kernel_console_write_ascii("kernel_stage0 monitor_heap_unavailable\r\n");
    }

    ghost_kernel_console_write_ascii("kernel_stage0 monitor_ready\r\n");
    kernel_monitor_run(vmm_context);
}

VOID kernel_stage0_main(const GhostBootInfo_t *boot_info)
{
    GhostPmmStats_t pmm_stats;
    const GhostVmmContext_t *vmm_context;
    UINT64 boot_info_virtual_address;
    UINT64 high_entry_physical_address;
    UINT64 high_entry_virtual_address;
    UINT64 high_stack_top;
    UINT32          pmm_result;
    UINT32          vmm_result;

    ghost_kernel_console_initialize();
    ghost_kernel_console_write_ascii("ghOSt kernel v" GHOST_VERSION_STRING "\r\n");
    ghost_kernel_console_write_ascii("kernel_stage0 entered\r\n");

    if (!boot_info_has_required_fields(boot_info)) {
        ghost_kernel_console_write_ascii("kernel_stage0 invalid_boot_info\r\n");
        halt_forever();
    }

    ghost_interrupts_initialize(boot_info->kernel_stack.top_address);
    ghost_kernel_console_write_ascii("kernel_stage0 interrupts_ready\r\n");

    ghost_kernel_console_write_ascii("kernel_stage0 boot_info_ok\r\n");

    /* --------------------------------------------------------------------- *
     * Physical memory manager bring-up.
     * --------------------------------------------------------------------- */
    ghost_kernel_console_write_ascii("kernel_stage0 pmm_init\r\n");
    pmm_result = ghost_pmm_init(&boot_info->memory_map);

    if (pmm_result != GHOST_PMM_SUCCESS) {
        ghost_kernel_console_write_ascii("kernel_stage0 pmm_failed result=");
        ghost_kernel_console_write_u64_decimal((UINT64)pmm_result);
        ghost_kernel_console_write_ascii("\r\n");
        halt_forever();
    }

    ghost_pmm_get_stats(&pmm_stats);
    ghost_kernel_console_write_ascii("kernel_stage0 pmm_ok pages_total=");
    ghost_kernel_console_write_u64_decimal(pmm_stats.total_pages);
    ghost_kernel_console_write_ascii(" pages_usable=");
    ghost_kernel_console_write_u64_decimal(pmm_stats.usable_pages);
    ghost_kernel_console_write_ascii(" pages_free=");
    ghost_kernel_console_write_u64_decimal(pmm_stats.free_pages);
    ghost_kernel_console_write_ascii(" bitmap_base=");
    ghost_kernel_console_write_u64_hex(pmm_stats.bitmap_base_address);
    ghost_kernel_console_write_ascii("\r\n");

    ghost_kernel_console_write_ascii("kernel_stage0 vmm_init\r\n");
    vmm_result = ghost_vmm_initialize(boot_info);

    if (vmm_result != GHOST_VMM_SUCCESS) {
        if (vmm_result == GHOST_VMM_ERROR_UNSUPPORTED) {
            ghost_kernel_console_write_ascii(
                "kernel_stage0 vmm_unsupported_cpu_feature requires_4level_pse_nx\r\n");
        }

        ghost_kernel_console_write_ascii("kernel_stage0 vmm_failed result=");
        ghost_kernel_console_write_u64_decimal(vmm_result);
        ghost_kernel_console_write_ascii("\r\n");
        halt_forever();
    }

    vmm_context = ghost_vmm_context();
    __asm__ volatile("lea kernel_stage0_higher_half_main(%%rip), %0" : "=r"(high_entry_physical_address));

    if (high_entry_physical_address < boot_info->kernel_payload.physical_address ||
        high_entry_physical_address - boot_info->kernel_payload.physical_address >=
            boot_info->kernel_payload.size_bytes) {
        ghost_kernel_console_write_ascii("kernel_stage0 vmm_entry_invalid\r\n");
        halt_forever();
    }

    high_entry_virtual_address = vmm_context->kernel_virtual_base +
        high_entry_physical_address - boot_info->kernel_payload.physical_address;
    boot_info_virtual_address = ghost_vmm_physical_to_direct(
        vmm_context,
        (UINT64)(UINTN)boot_info);
    high_stack_top = GHOST_VMM_KERNEL_STACK_BASE + boot_info->kernel_stack.size_bytes;

    if (boot_info_virtual_address == 0ULL || high_stack_top == 0ULL) {
        ghost_kernel_console_write_ascii("kernel_stage0 vmm_handoff_mapping_invalid\r\n");
        halt_forever();
    }

    ghost_kernel_console_write_ascii("kernel_stage0 vmm_ready root=");
    ghost_kernel_console_write_u64_hex(vmm_context->root_physical_address);
    ghost_kernel_console_write_ascii(" kernel_virtual=");
    ghost_kernel_console_write_u64_hex(vmm_context->kernel_virtual_base);
    ghost_kernel_console_write_ascii(" direct_map=");
    ghost_kernel_console_write_u64_hex(vmm_context->direct_map_base);
    ghost_kernel_console_write_ascii("\r\nkernel_stage0 higher_half_switch\r\n");

    ghost_vmm_switch_to_higher_half(
        vmm_context->root_physical_address,
        high_entry_virtual_address,
        (const GhostBootInfo_t *)(UINTN)boot_info_virtual_address,
        high_stack_top);
}