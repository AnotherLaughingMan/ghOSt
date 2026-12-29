#include "ghost_kernel_vmm_internal.h"

#define GHOST_VMM_IDENTITY_MAP_GUARD 0x1000ULL
#define GHOST_VMM_PHYSICAL_MAP_SIZE 0x0000800000000000ULL
#define GHOST_VMM_CPUID_PSE_FLAG 0x008U
#define GHOST_VMM_CPUID_NX_FLAG 0x00100000U
#define GHOST_VMM_CR4_LA57_FLAG 0x1000ULL
#define GHOST_VMM_PAGE_OFFSET_MASK (GHOST_VMM_PAGE_SIZE - 1ULL)
#define GHOST_VMM_LARGE_OFFSET_MASK (GHOST_VMM_LARGE_PAGE_SIZE - 1ULL)

extern UINT8 __ghost_text_start[];
extern UINT8 __ghost_text_end[];
extern UINT8 __ghost_data_start[];

static const UINT64 s_ram_memory_types[] = {
    EfiConventionalMemory,
    EfiLoaderCode,
    EfiLoaderData,
    EfiBootServicesCode,
    EfiBootServicesData,
    EfiRuntimeServicesCode,
    EfiRuntimeServicesData,
    EfiACPIReclaimMemory,
    EfiACPIMemoryNVS,
    EfiPersistentMemory
};

static UINT8 is_ram_memory_type(UINT32 memory_type)
{
    UINTN index;

    for (index = 0; index < sizeof(s_ram_memory_types) / sizeof(s_ram_memory_types[0]); ++index) {
        if (memory_type == (UINT32)s_ram_memory_types[index]) {
            return 1U;
        }
    }

    return 0U;
}

static UINT32 get_physical_address_limit(UINT64 *limit_out)
{
    UINT32 eax;
    UINT32 ebx;
    UINT32 ecx;
    UINT32 edx;
    UINT32 physical_address_bits;
    UINT64 maximum_extended_leaf;

    eax = 1U;
    ecx = 0U;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));

    if ((edx & GHOST_VMM_CPUID_PSE_FLAG) == 0U) {
        return GHOST_VMM_ERROR_UNSUPPORTED;
    }

    eax = 0x80000000U;
    ecx = 0U;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
    maximum_extended_leaf = (UINT64)eax;

    if (maximum_extended_leaf < 0x80000008ULL) {
        return GHOST_VMM_ERROR_UNSUPPORTED;
    }

    eax = 0x80000001U;
    ecx = 0U;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));

    if ((edx & GHOST_VMM_CPUID_NX_FLAG) == 0U) {
        return GHOST_VMM_ERROR_UNSUPPORTED;
    }

    eax = 0x80000008U;
    ecx = 0U;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
    physical_address_bits = eax & 0xFFU;

    if (physical_address_bits < 32U || physical_address_bits > 52U) {
        return GHOST_VMM_ERROR_UNSUPPORTED;
    }

    *limit_out = 1ULL << physical_address_bits;
    return GHOST_VMM_SUCCESS;
}

static UINT64 ram_page_flags(UINT64 physical_address, UINT8 identity_mapping)
{
    UINT64 kernel_offset;

    if (physical_address < g_ghost_vmm_kernel_sections.physical_base ||
        physical_address >= g_ghost_vmm_kernel_sections.physical_base +
                                g_ghost_vmm_kernel_sections.mapped_size) {
        return GHOST_VMM_FLAG_PRESENT |
               GHOST_VMM_FLAG_WRITABLE |
               GHOST_VMM_FLAG_NO_EXECUTE;
    }

    kernel_offset = physical_address - g_ghost_vmm_kernel_sections.physical_base;

    if (kernel_offset >= g_ghost_vmm_kernel_sections.text_start_offset &&
        kernel_offset < g_ghost_vmm_kernel_sections.text_end_offset) {
        return (identity_mapping != 0U)
            ? GHOST_VMM_FLAG_PRESENT
            : (GHOST_VMM_FLAG_PRESENT | GHOST_VMM_FLAG_NO_EXECUTE);
    }

    if (kernel_offset >= g_ghost_vmm_kernel_sections.data_start_offset) {
        return GHOST_VMM_FLAG_PRESENT |
               GHOST_VMM_FLAG_WRITABLE |
               GHOST_VMM_FLAG_NO_EXECUTE;
    }

    return GHOST_VMM_FLAG_PRESENT | GHOST_VMM_FLAG_NO_EXECUTE;
}

static UINT64 kernel_alias_page_flags(UINT64 kernel_offset)
{
    if (kernel_offset >= g_ghost_vmm_kernel_sections.text_start_offset &&
        kernel_offset < g_ghost_vmm_kernel_sections.text_end_offset) {
        return GHOST_VMM_FLAG_PRESENT;
    }

    if (kernel_offset >= g_ghost_vmm_kernel_sections.data_start_offset) {
        return GHOST_VMM_FLAG_PRESENT |
               GHOST_VMM_FLAG_WRITABLE |
               GHOST_VMM_FLAG_NO_EXECUTE;
    }

    return GHOST_VMM_FLAG_PRESENT | GHOST_VMM_FLAG_NO_EXECUTE;
}

static UINT32 map_region(
    UINT64 root_physical_address,
    UINT64 physical_start,
    UINT64 physical_end,
    UINT64 virtual_base,
    UINT8 identity_mapping)
{
    UINT64 virtual_address;
    UINT64 kernel_end;
    UINT64 large_page_end;
    UINT64 flags;
    UINT32 status;

    if (identity_mapping != 0U && physical_start == 0ULL) {
        physical_start = GHOST_VMM_IDENTITY_MAP_GUARD;
    }

    while (physical_start < physical_end) {
        virtual_address = virtual_base + physical_start;

        if ((physical_start & GHOST_VMM_LARGE_OFFSET_MASK) == 0ULL &&
            physical_end - physical_start >= GHOST_VMM_LARGE_PAGE_SIZE) {
            large_page_end = physical_start + GHOST_VMM_LARGE_PAGE_SIZE;
            kernel_end = g_ghost_vmm_kernel_sections.physical_base +
                         g_ghost_vmm_kernel_sections.mapped_size;

            if (large_page_end <= g_ghost_vmm_kernel_sections.physical_base ||
                physical_start >= kernel_end) {
                status = ghost_vmm_map_large_page_in_root(
                    root_physical_address,
                    virtual_address,
                    physical_start,
                    GHOST_VMM_FLAG_PRESENT |
                        GHOST_VMM_FLAG_WRITABLE |
                        GHOST_VMM_FLAG_NO_EXECUTE);

                if (status != GHOST_VMM_SUCCESS) {
                    return status;
                }

                physical_start = large_page_end;
                continue;
            }
        }

        flags = ram_page_flags(physical_start, identity_mapping);

        status = ghost_vmm_map_page_in_root(
            root_physical_address,
            virtual_address,
            physical_start,
            flags);

        if (status != GHOST_VMM_SUCCESS) {
            return status;
        }

        physical_start += GHOST_VMM_PAGE_SIZE;
    }

    return GHOST_VMM_SUCCESS;
}

static UINT32 map_framebuffer_identity(
    UINT64 root_physical_address,
    const GhostFramebufferInfo_t *framebuffer)
{
    UINT64 physical_start;
    UINT64 physical_end;
    UINT64 aligned_end;
    UINT32 status;

    if (framebuffer->physical_address == 0ULL || framebuffer->size_bytes == 0ULL) {
        return GHOST_VMM_SUCCESS;
    }

    if (framebuffer->physical_address >= g_ghost_vmm_context.physical_address_limit ||
        framebuffer->size_bytes >
            g_ghost_vmm_context.physical_address_limit - framebuffer->physical_address) {
        return GHOST_VMM_ERROR_UNSUPPORTED;
    }

    if (framebuffer->size_bytes > (~0ULL - framebuffer->physical_address)) {
        return GHOST_VMM_ERROR_INVALID;
    }

    physical_start = framebuffer->physical_address & ~GHOST_VMM_PAGE_OFFSET_MASK;
    physical_end = framebuffer->physical_address + framebuffer->size_bytes;

    if (physical_end > (~0ULL - GHOST_VMM_PAGE_OFFSET_MASK)) {
        return GHOST_VMM_ERROR_INVALID;
    }

    aligned_end = (physical_end + GHOST_VMM_PAGE_OFFSET_MASK) & ~GHOST_VMM_PAGE_OFFSET_MASK;

    while (physical_start < aligned_end) {
        status = ghost_vmm_map_page_in_root(
            root_physical_address,
            physical_start,
            physical_start,
            GHOST_VMM_FLAG_PRESENT |
                GHOST_VMM_FLAG_WRITABLE |
                GHOST_VMM_FLAG_WRITE_THROUGH |
                GHOST_VMM_FLAG_CACHE_DISABLE |
                GHOST_VMM_FLAG_NO_EXECUTE);

        if (status != GHOST_VMM_SUCCESS) {
            return status;
        }

        physical_start += GHOST_VMM_PAGE_SIZE;
    }

    return GHOST_VMM_SUCCESS;
}

static UINT32 get_ram_address_limit(
    const GhostMemoryMapInfo_t *memory_map,
    UINT64 physical_address_limit,
    UINT64 *ram_address_limit_out)
{
    const UINT8 *descriptor_base;
    const EFI_MEMORY_DESCRIPTOR *descriptor;
    UINT64 region_size;
    UINT64 region_end;
    UINT64 ram_address_limit;
    UINT32 index;

    if (memory_map == (VOID *)0 ||
        memory_map->physical_address == 0ULL ||
        memory_map->descriptor_size < sizeof(EFI_MEMORY_DESCRIPTOR) ||
        memory_map->descriptor_count == 0U ||
        (UINT64)memory_map->descriptor_count >
            memory_map->size_bytes / memory_map->descriptor_size) {
        return GHOST_VMM_ERROR_INVALID;
    }

    descriptor_base = (const UINT8 *)(UINTN)memory_map->physical_address;
    ram_address_limit = 0ULL;

    for (index = 0; index < memory_map->descriptor_count; ++index) {
        descriptor = (const EFI_MEMORY_DESCRIPTOR *)(
            descriptor_base + (UINT64)index * memory_map->descriptor_size);

        if (!is_ram_memory_type(descriptor->type)) {
            continue;
        }

        if (descriptor->number_of_pages >
            ((~0ULL - descriptor->physical_start) / GHOST_VMM_PAGE_SIZE)) {
            return GHOST_VMM_ERROR_INVALID;
        }

        region_size = descriptor->number_of_pages * GHOST_VMM_PAGE_SIZE;
        region_end = descriptor->physical_start + region_size;

        if (region_end > physical_address_limit || region_end > GHOST_VMM_PHYSICAL_MAP_SIZE) {
            return GHOST_VMM_ERROR_UNSUPPORTED;
        }

        if (region_end > ram_address_limit) {
            ram_address_limit = region_end;
        }
    }

    if (ram_address_limit == 0ULL) {
        return GHOST_VMM_ERROR_INVALID;
    }

    *ram_address_limit_out = ram_address_limit;
    return GHOST_VMM_SUCCESS;
}

static UINT32 map_ram_regions(
    UINT64 root_physical_address,
    const GhostMemoryMapInfo_t *memory_map,
    UINT8 map_identity)
{
    const UINT8 *descriptor_base;
    const EFI_MEMORY_DESCRIPTOR *descriptor;
    UINT64 region_size;
    UINT64 region_end;
    UINT32 status;
    UINT32 index;

    descriptor_base = (const UINT8 *)(UINTN)(
        g_ghost_vmm_context.page_table_virtual_base + memory_map->physical_address);

    for (index = 0; index < memory_map->descriptor_count; ++index) {
        descriptor = (const EFI_MEMORY_DESCRIPTOR *)(
            descriptor_base + (UINT64)index * memory_map->descriptor_size);

        if (!is_ram_memory_type(descriptor->type) || descriptor->number_of_pages == 0ULL) {
            continue;
        }

        if (descriptor->number_of_pages >
            ((~0ULL - descriptor->physical_start) / GHOST_VMM_PAGE_SIZE)) {
            return GHOST_VMM_ERROR_INVALID;
        }

        region_size = descriptor->number_of_pages * GHOST_VMM_PAGE_SIZE;
        region_end = descriptor->physical_start + region_size;

        if (map_identity != 0U) {
            status = map_region(
                root_physical_address,
                descriptor->physical_start,
                region_end,
                0ULL,
                1U);

            if (status != GHOST_VMM_SUCCESS) {
                return status;
            }
        }

        status = map_region(
            root_physical_address,
            descriptor->physical_start,
            region_end,
            GHOST_VMM_DIRECT_MAP_BASE,
            0U);

        if (status != GHOST_VMM_SUCCESS) {
            return status;
        }
    }

    return GHOST_VMM_SUCCESS;
}

static UINT32 collect_kernel_section_layout(const GhostBootInfo_t *boot_info)
{
    UINT64 text_start;
    UINT64 text_end;
    UINT64 data_start;
    UINT64 image_base;
    UINT64 image_size;

    image_base = boot_info->kernel_payload.physical_address;
    image_size = boot_info->kernel_payload.size_bytes;
    __asm__ volatile("lea __ghost_text_start(%%rip), %0" : "=r"(text_start));
    __asm__ volatile("lea __ghost_text_end(%%rip), %0" : "=r"(text_end));
    __asm__ volatile("lea __ghost_data_start(%%rip), %0" : "=r"(data_start));

    if (text_start < image_base ||
        text_end < text_start ||
        data_start < text_end ||
        data_start - image_base > image_size ||
        text_start - image_base > image_size ||
        text_end - image_base > image_size ||
        ((text_start - image_base) & GHOST_VMM_PAGE_OFFSET_MASK) != 0ULL ||
        ((data_start - image_base) & GHOST_VMM_PAGE_OFFSET_MASK) != 0ULL ||
        image_size > (~0ULL - GHOST_VMM_PAGE_OFFSET_MASK)) {
        return GHOST_VMM_ERROR_INVALID;
    }

    g_ghost_vmm_kernel_sections.physical_base = image_base;
    g_ghost_vmm_kernel_sections.image_size = image_size;
    g_ghost_vmm_kernel_sections.mapped_size =
        (image_size + GHOST_VMM_PAGE_OFFSET_MASK) & ~GHOST_VMM_PAGE_OFFSET_MASK;
    g_ghost_vmm_kernel_sections.text_start_offset = text_start - image_base;
    g_ghost_vmm_kernel_sections.text_end_offset = text_end - image_base;
    g_ghost_vmm_kernel_sections.data_start_offset = data_start - image_base;
    return GHOST_VMM_SUCCESS;
}

static UINT32 map_kernel_alias(UINT64 root_physical_address)
{
    UINT64 kernel_offset;
    UINT64 physical_address;
    UINT64 flags;
    UINT32 status;

    for (kernel_offset = 0ULL;
         kernel_offset < g_ghost_vmm_kernel_sections.mapped_size;
         kernel_offset += GHOST_VMM_PAGE_SIZE) {
        physical_address = g_ghost_vmm_kernel_sections.physical_base + kernel_offset;

        flags = kernel_alias_page_flags(kernel_offset);

        status = ghost_vmm_map_page_in_root(
            root_physical_address,
            GHOST_VMM_KERNEL_BASE + kernel_offset,
            physical_address,
            flags);

        if (status != GHOST_VMM_SUCCESS) {
            return status;
        }
    }

    return GHOST_VMM_SUCCESS;
}

static UINT32 map_kernel_stack(
    UINT64 root_physical_address,
    const GhostBootInfo_t *boot_info)
{
    UINT64 physical_base;
    UINT64 stack_size;
    UINT64 offset;
    UINT32 status;

    if (root_physical_address == 0ULL || boot_info == (VOID *)0) {
        return GHOST_VMM_ERROR_INVALID;
    }

    physical_base = boot_info->kernel_stack.physical_address;
    stack_size = boot_info->kernel_stack.size_bytes;

    if (physical_base == 0ULL ||
        (physical_base & GHOST_VMM_PAGE_OFFSET_MASK) != 0ULL ||
        stack_size == 0ULL ||
        (stack_size & GHOST_VMM_PAGE_OFFSET_MASK) != 0ULL ||
        physical_base > ~0ULL - stack_size ||
        boot_info->kernel_stack.top_address != physical_base + stack_size ||
        GHOST_VMM_KERNEL_STACK_BASE < GHOST_VMM_PAGE_SIZE ||
        (GHOST_VMM_KERNEL_STACK_BASE & GHOST_VMM_PAGE_OFFSET_MASK) != 0ULL ||
        GHOST_VMM_KERNEL_STACK_BASE > ~0ULL - stack_size) {
        return GHOST_VMM_ERROR_INVALID;
    }

    for (offset = 0ULL; offset < stack_size; offset += GHOST_VMM_PAGE_SIZE) {
        status = ghost_vmm_map_page_in_root(
            root_physical_address,
            GHOST_VMM_KERNEL_STACK_BASE + offset,
            physical_base + offset,
            GHOST_VMM_FLAG_PRESENT |
                GHOST_VMM_FLAG_WRITABLE |
                GHOST_VMM_FLAG_NO_EXECUTE);

        if (status != GHOST_VMM_SUCCESS) {
            return status;
        }
    }

    return GHOST_VMM_SUCCESS;
}

UINT32 ghost_vmm_initialize(const GhostBootInfo_t *boot_info)
{
    UINT64 cr4;
    UINT64 physical_address_limit;
    UINT64 root_physical_address;
    UINT32 status;

    if (boot_info == (VOID *)0 ||
        boot_info->memory_map.physical_address == 0ULL ||
        boot_info->kernel_payload.physical_address == 0ULL ||
        boot_info->kernel_payload.size_bytes == 0ULL) {
        return GHOST_VMM_ERROR_INVALID;
    }

    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));

    if ((cr4 & GHOST_VMM_CR4_LA57_FLAG) != 0ULL) {
        return GHOST_VMM_ERROR_UNSUPPORTED;
    }

    status = get_physical_address_limit(&physical_address_limit);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    status = get_ram_address_limit(
        &boot_info->memory_map,
        physical_address_limit,
        &g_ghost_vmm_context.ram_address_limit);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    g_ghost_vmm_context.physical_address_limit = physical_address_limit;
    g_ghost_vmm_context.page_table_virtual_base = 0ULL;
    g_ghost_vmm_context.kernel_virtual_base = GHOST_VMM_KERNEL_BASE;
    g_ghost_vmm_context.kernel_physical_base = boot_info->kernel_payload.physical_address;
    g_ghost_vmm_context.kernel_image_size = boot_info->kernel_payload.size_bytes;
    g_ghost_vmm_context.direct_map_base = GHOST_VMM_DIRECT_MAP_BASE;

    if (boot_info->kernel_payload.size_bytes > 0x80000000ULL ||
        boot_info->kernel_payload.physical_address >= physical_address_limit ||
        boot_info->kernel_payload.size_bytes >
            (physical_address_limit - boot_info->kernel_payload.physical_address)) {
        return GHOST_VMM_ERROR_UNSUPPORTED;
    }

    status = ghost_vmm_allocate_table(&root_physical_address);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    status = collect_kernel_section_layout(boot_info);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    status = map_ram_regions(root_physical_address, &boot_info->memory_map, 1U);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    if ((boot_info->flags & GHOST_BOOT_INFO_FLAG_FRAMEBUFFER_VALID) != 0ULL) {
        status = map_framebuffer_identity(root_physical_address, &boot_info->framebuffer);

        if (status != GHOST_VMM_SUCCESS) {
            return status;
        }
    }

    status = map_kernel_alias(root_physical_address);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    status = map_kernel_stack(root_physical_address, boot_info);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    g_ghost_vmm_context.root_physical_address = root_physical_address;
    g_ghost_vmm_context.page_table_virtual_base = GHOST_VMM_DIRECT_MAP_BASE;
    return GHOST_VMM_SUCCESS;
}

UINT32 ghost_vmm_drop_identity_map(const GhostBootInfo_t *boot_info)
{
    UINT64 new_root_physical_address;
    UINT32 status;

    if (boot_info == (VOID *)0 ||
        g_ghost_vmm_context.root_physical_address == 0ULL ||
        g_ghost_vmm_context.page_table_virtual_base != g_ghost_vmm_context.direct_map_base) {
        return GHOST_VMM_ERROR_INVALID;
    }

    status = ghost_vmm_allocate_table(&new_root_physical_address);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    status = map_ram_regions(new_root_physical_address, &boot_info->memory_map, 0U);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    if ((boot_info->flags & GHOST_BOOT_INFO_FLAG_FRAMEBUFFER_VALID) != 0ULL) {
        status = map_framebuffer_identity(new_root_physical_address, &boot_info->framebuffer);

        if (status != GHOST_VMM_SUCCESS) {
            return status;
        }
    }

    status = map_kernel_alias(new_root_physical_address);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    status = map_kernel_stack(new_root_physical_address, boot_info);

    if (status != GHOST_VMM_SUCCESS) {
        return status;
    }

    g_ghost_vmm_context.root_physical_address = new_root_physical_address;
    ghost_vmm_activate_root(new_root_physical_address);
    return GHOST_VMM_SUCCESS;
}

const GhostVmmContext_t *ghost_vmm_context(VOID)
{
    return &g_ghost_vmm_context;
}

UINT64 ghost_vmm_physical_to_direct(const GhostVmmContext_t *context, UINT64 physical_address)
{
    if (context == (VOID *)0 ||
        physical_address > context->ram_address_limit ||
        physical_address >= GHOST_VMM_PHYSICAL_MAP_SIZE) {
        return 0ULL;
    }

    return context->direct_map_base + physical_address;
}
