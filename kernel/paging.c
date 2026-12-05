#include "paging.h"
#include "alloc.h"
#include "elf.h"
#define ADDRESS_MASK 0x000ffffffffff000ull
static uint64_t direct, root;
static bool nx_ready;
static uint64_t next_region_handle = 1;
/* Private boot self-test injection, never controlled by user requests. */
static unsigned region_table_failure;
static unsigned region_data_failure;
static uint64_t *table(uint64_t phys) { return (uint64_t *)(direct + phys); }
static void release_tree(uint64_t phys, unsigned level) {
    uint64_t *t = table(phys);
    if (level > 1)
        for (unsigned i = 0; i < 512; ++i)
            if ((t[i] & 1) && !(t[i] & 128))
                release_tree(t[i] & ADDRESS_MASK, level - 1);
    (void)pmm_free(phys, 1);
}
static uint64_t clone_tree(uint64_t phys, unsigned level) {
    uint64_t copy = pmm_alloc(1);
    if (!copy)
        return 0;
    uint64_t *src = table(phys), *dst = table(copy);
    for (unsigned i = 0; i < 512; ++i)
        dst[i] = 0;
    for (unsigned i = 0; i < 512; ++i) {
        uint64_t entry = src[i];
        if ((entry & 1) && level > 1 && !(entry & 128)) {
            uint64_t child = clone_tree(entry & ADDRESS_MASK, level - 1);
            if (!child) {
                release_tree(copy, level);
                return 0;
            }
            entry = (entry & ~ADDRESS_MASK) | child;
        }
        dst[i] = entry;
    }
    return copy;
}
bool paging_init(uint64_t hhdm) {
    uint64_t cr3, cr4;
    __asm__ volatile("mov %%cr3,%0; mov %%cr4,%1" : "=r"(cr3), "=r"(cr4));
    if (cr4 & (1ull << 12))
        return false; /* Four-level only. */
    direct = hhdm;
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000001u), "c"(0));
    if (!(d & (1u << 20)))
        return false; /* Require NX for user data/stack. */
    __asm__ volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(0xc0000080u));
    a |= 1u << 11;
    __asm__ volatile("wrmsr" : : "a"(a), "d"(d), "c"(0xc0000080u) : "memory");
    nx_ready = true;
    /* This dedicated scratch region must not shadow an existing mapping. */
    if (table(cr3 & ADDRESS_MASK)[(VM_TEST_ADDRESS >> 39) & 511] & 1)
        return false;
    root = clone_tree(cr3 & ADDRESS_MASK, 4);
    if (!root)
        return false;
    __asm__ volatile("mov %0,%%cr3" : : "r"(root | (cr3 & 0xfff)) : "memory");
    return true;
}

void paging_switch(uint64_t address_space) {
    __asm__ volatile("mov %0,%%cr3" : : "r"(address_space) : "memory");
}
uint64_t paging_kernel_root(void) { return root; }
static uint64_t user_page(struct user_space *s) {
    if (s->count == 192)
        return 0;
    uint64_t phys = pmm_alloc(1);
    if (!phys)
        return 0;
    s->owned[s->count++] = phys;
    for (unsigned i = 0; i < 512; ++i)
        table(phys)[i] = 0;
    return phys;
}
static bool user_map(struct user_space *s, uint64_t va, uint64_t phys, uint64_t flags) {
    uint64_t *t = table(s->root);
    for (unsigned shift = 39; shift > 12; shift -= 9) {
        unsigned index = (va >> shift) & 511;
        if (!(t[index] & 1)) {
            uint64_t child = user_page(s);
            if (!child)
                return false;
            t[index] = child | 7;
        }
        t = table(t[index] & ADDRESS_MASK);
    }
    t[(va >> 12) & 511] = phys | flags;
    return true;
}
static uint64_t *heap_table(const struct user_space *s) {
    if (!s->root)
        return 0;
    uint64_t *t = table(s->root);
    for (unsigned shift = 39; shift > 12; shift -= 9) {
        uint64_t e = t[(USER_HEAP >> shift) & 511];
        if ((e & 7) != 7 || (e & 128))
            return 0;
        t = table(e & ADDRESS_MASK);
    }
    return t;
}
static void heap_remove(uint64_t *t, unsigned first, unsigned end) {
    for (unsigned i = first; i < end; ++i) {
        uint64_t phys = t[i] & ADDRESS_MASK;
        t[i] = 0;
        __asm__ volatile("invlpg (%0)" ::"r"(USER_HEAP + (uint64_t)i * 4096) : "memory");
        (void)pmm_free(phys, 1);
    }
}
bool user_heap_resize(struct user_space *s, unsigned pages) {
    if (pages > USER_HEAP_PAGES)
        return false;
    uint64_t *t = heap_table(s);
    if (!t)
        return false;
    if (pages < s->heap_pages)
        heap_remove(t, pages, s->heap_pages);
    else {
        unsigned i = s->heap_pages;
        for (; i < pages; ++i) {
            uint64_t phys = pmm_alloc(1);
            if (!phys) {
                /* Failed growth leaves the previous break and contents intact. */
                heap_remove(t, s->heap_pages, i);
                return false;
            }
            for (unsigned j = 0; j < 512; ++j)
                table(phys)[j] = 0;
            t[i] = phys | 7 | (1ull << 63);
            __asm__ volatile("invlpg (%0)" ::"r"(USER_HEAP + (uint64_t)i * 4096) : "memory");
        }
    }
    s->heap_pages = pages;
    return true;
}
static void reset_regions(struct user_space *s) {
    s->region_root = 0;
    s->region_pages = s->region_tables = 0;
    for (unsigned i = 0; i < NOS_VM_SLOTS; ++i) {
        s->regions[i].handle = 0;
        s->regions[i].directory = 0;
        s->regions[i].pages = 0;
        s->regions[i].sealed = false;
    }
}
static void flush_user(const struct user_space *s) {
    uint64_t current;
    __asm__ volatile("mov %%cr3,%0" : "=r"(current));
    if ((current & ADDRESS_MASK) == s->root)
        paging_switch(s->root);
}
static uint64_t region_table(void) {
    if (region_table_failure && !--region_table_failure)
        return 0;
    uint64_t physical = pmm_alloc(1);
    if (physical)
        for (unsigned i = 0; i < 512; ++i)
            table(physical)[i] = 0;
    return physical;
}
static unsigned region_index(const struct user_space *s, uint64_t handle) {
    for (unsigned i = 0; i < NOS_VM_SLOTS; ++i)
        if (handle && s->regions[i].handle == handle)
            return i;
    return NOS_VM_SLOTS;
}
/* Unlike release_tree(), these private tables own their leaf data frames too.
 * Walk only populated entries, including partially staged allocations. */
static void release_region(uint64_t directory) {
    for (unsigned i = 0; i < 512; ++i) {
        uint64_t leaf = table(directory)[i] & ADDRESS_MASK;
        if (!leaf)
            continue;
        for (unsigned j = 0; j < 512; ++j)
            if (table(leaf)[j] & 1)
                (void)pmm_free(table(leaf)[j] & ADDRESS_MASK, 1);
        (void)pmm_free(leaf, 1);
    }
    (void)pmm_free(directory, 1);
}
static bool populate_region_leaf(uint64_t leaf, unsigned count) {
    for (unsigned done = 0; done < count;) {
        if (region_data_failure && !--region_data_failure)
            return false;
        /* Prefer batches up to 2 MiB, falling back through smaller runs.
         * Contiguous virtual memory does not require contiguous RAM. */
        unsigned batch = count - done;
        uint64_t physical;
        while (!(physical = pmm_alloc(batch))) {
            if (batch == 1)
                return false;
            batch /= 2;
        }
        for (unsigned i = 0; i < batch * 512; ++i)
            table(physical)[i] = 0;
        for (unsigned i = 0; i < batch; ++i)
            table(leaf)[done + i] = (physical + (uint64_t)i * 4096) | 7 | (1ull << 63);
        done += batch;
    }
    return true;
}
int user_region_query(const struct user_space *s, uint64_t handle, struct nos_vm_region *out) {
    unsigned i = region_index(s, handle);
    if (i == NOS_VM_SLOTS)
        return -2;
    *out = (struct nos_vm_region){.handle = handle,
                                  .address = NOS_VM_BASE + i * NOS_VM_STRIDE,
                                  .bytes = (uint64_t)s->regions[i].pages * 4096,
                                  .flags = s->regions[i].sealed ? 0 : NOS_VM_WRITABLE};
    return 0;
}
int user_region_alloc(struct user_space *s, uint64_t bytes, struct nos_vm_region *out) {
    if (!s->root || !bytes)
        return -22;
    if (bytes > NOS_VM_QUOTA)
        return -12;
    unsigned pages = (unsigned)((bytes + 4095) / 4096), slot = 0;
    if (pages > NOS_VM_QUOTA / 4096 - s->region_pages)
        return -12;
    while (slot < NOS_VM_SLOTS && s->regions[slot].handle)
        ++slot;
    if (slot == NOS_VM_SLOTS)
        return -28;
    if (next_region_handle == UINT64_MAX)
        return -75;
    /* Stage an entire region before publishing it. These tables belong to a
     * dedicated user PML4 slot and are independent of the legacy ELF list. */
    uint64_t directory = region_table(), root_page = s->region_root;
    if (!directory)
        goto failed;
    unsigned tables = (pages + 511) / 512;
    for (unsigned i = 0; i < tables; ++i) {
        uint64_t leaf = region_table();
        if (!leaf)
            goto failed;
        table(directory)[i] = leaf | 7;
        unsigned count = pages - i * 512;
        if (count > 512)
            count = 512;
        if (!populate_region_leaf(leaf, count))
            goto failed;
    }
    if (!root_page) {
        root_page = region_table();
        if (!root_page)
            goto failed;
    }
    table(root_page)[slot] = directory | 7;
    if (!s->region_root) {
        s->region_root = root_page;
        table(s->root)[(NOS_VM_BASE >> 39) & 511] = root_page | 7;
        ++s->region_tables;
    }
    s->regions[slot].handle = next_region_handle++;
    s->regions[slot].directory = directory;
    s->regions[slot].pages = pages;
    s->regions[slot].sealed = false;
    s->region_pages += pages;
    s->region_tables += tables + 1;
    flush_user(s);
    return user_region_query(s, s->regions[slot].handle, out);
failed:
    if (directory)
        release_region(directory);
    return -12;
}
int user_region_seal(struct user_space *s, uint64_t handle) {
    unsigned slot = region_index(s, handle);
    if (slot == NOS_VM_SLOTS)
        return -2;
    unsigned pages = s->regions[slot].pages;
    for (unsigned i = 0; i < pages; ++i) {
        uint64_t leaf = table(s->regions[slot].directory)[i / 512] & ADDRESS_MASK;
        table(leaf)[i % 512] &= ~2ull;
    }
    s->regions[slot].sealed = true;
    flush_user(s);
    return 0;
}
int user_region_free(struct user_space *s, uint64_t handle) {
    unsigned slot = region_index(s, handle);
    if (slot == NOS_VM_SLOTS)
        return -2;
    table(s->region_root)[slot] = 0;
    flush_user(s);
    unsigned pages = s->regions[slot].pages;
    release_region(s->regions[slot].directory);
    s->region_pages -= pages;
    s->region_tables -= 1 + (pages + 511) / 512;
    s->regions[slot].handle = 0;
    s->regions[slot].pages = 0;
    s->regions[slot].directory = 0;
    s->regions[slot].sealed = false;
    if (!s->region_pages) {
        table(s->root)[(NOS_VM_BASE >> 39) & 511] = 0;
        flush_user(s);
        (void)pmm_free(s->region_root, 1);
        s->region_root = 0;
        --s->region_tables;
    }
    return 0;
}
void user_space_destroy(struct user_space *s) {
    /* Caller must switch away first. Shared supervisor mappings are not owned. */
    for (unsigned i = 0; i < NOS_VM_SLOTS; ++i)
        if (s->regions[i].handle)
            (void)user_region_free(s, s->regions[i].handle);
    if (s->heap_pages)
        heap_remove(heap_table(s), 0, s->heap_pages);
    s->heap_pages = 0;
    for (unsigned i = 0; i < s->count; ++i)
        (void)pmm_free(s->owned[i], 1);
    s->count = 0;
    s->root = 0;
    reset_regions(s);
}
bool user_space_create(struct user_space *s, const void *code, size_t bytes, uint64_t seed) {
    s->count = 0;
    s->heap_pages = 0;
    s->root = 0;
    reset_regions(s);
    if (!nx_ready || !code || !bytes || bytes > 4096)
        return false;
    s->root = user_page(s);
    if (!s->root)
        return false;
    /* All user roots share only the supervisor-only higher half. */
    for (unsigned i = 256; i < 512; ++i)
        table(s->root)[i] = table(root)[i] & ~4ull;
    uint64_t text = user_page(s), data = user_page(s), stack = user_page(s);
    if (!text || !data || !stack || !user_map(s, USER_CODE, text, 5) ||
        !user_map(s, USER_DATA, data, 7 | (1ull << 63)) ||
        !user_map(s, USER_STACK, stack, 7 | (1ull << 63)) || !user_map(s, USER_HEAP, 0, 0)) {
        user_space_destroy(s);
        return false;
    }
    const uint8_t *src = code;
    uint8_t *dst = (uint8_t *)table(text);
    for (size_t i = 0; i < bytes; ++i)
        dst[i] = src[i];
    table(data)[0] = seed;
    return true;
}
bool user_copy_from(const struct user_space *s, void *dst, uint64_t src, size_t bytes) {
    if (src >= (1ull << 47) || bytes > (1ull << 47) - src)
        return false;
    uint8_t *out = dst;
    while (bytes) {
        uint64_t *t = table(s->root), entry = 0;
        for (unsigned shift = 39;; shift -= 9) {
            entry = t[(src >> shift) & 511];
            if ((entry & 5) != 5)
                return false;
            if (shift == 12)
                break;
            if (entry & 128)
                return false;
            t = table(entry & ADDRESS_MASK);
        }
        size_t offset = src & 4095, chunk = 4096 - offset;
        if (chunk > bytes)
            chunk = bytes;
        uint8_t *physical = (uint8_t *)table(entry & ADDRESS_MASK) + offset;
        for (size_t i = 0; i < chunk; ++i)
            *out++ = physical[i];
        src += chunk;
        bytes -= chunk;
    }
    return true;
}
static uint64_t user_writable(const struct user_space *s, uint64_t va) {
    if (va >= (1ull << 47))
        return 0;
    uint64_t *t = table(s->root);
    for (unsigned shift = 39;; shift -= 9) {
        uint64_t e = t[(va >> shift) & 511];
        if ((e & 7) != 7)
            return 0;
        if (shift == 12)
            return (e & ADDRESS_MASK) + (va & 4095);
        if (e & 128)
            return 0;
        t = table(e & ADDRESS_MASK);
    }
}
bool user_check_write(const struct user_space *s, uint64_t dst, size_t bytes) {
    if (dst >= (1ull << 47) || bytes > (1ull << 47) - dst)
        return false;
    /* Validate the entire destination before any write: errors are atomic. */
    for (size_t done = 0; done < bytes;) {
        if (!user_writable(s, dst + done))
            return false;
        size_t n = 4096 - ((dst + done) & 4095);
        if (n > bytes - done)
            n = bytes - done;
        done += n;
    }
    return true;
}
bool user_copy_to(const struct user_space *s, uint64_t dst, const void *src, size_t bytes) {
    if (!user_check_write(s, dst, bytes))
        return false;
    const uint8_t *in = src;
    while (bytes) {
        uint64_t phys = user_writable(s, dst);
        size_t n = 4096 - (dst & 4095);
        if (n > bytes)
            n = bytes;
        uint8_t *out = (uint8_t *)(direct + phys);
        for (size_t i = 0; i < n; ++i)
            *out++ = *in++;
        dst += n;
        bytes -= n;
    }
    return true;
}
bool user_space_elf(struct user_space *s, const void *file, size_t bytes, uint64_t *entry) {
    struct elf_image image;
    s->count = 0;
    s->heap_pages = 0;
    s->root = 0;
    reset_regions(s);
    if (!nx_ready || !entry || !elf_validate(file, bytes, &image))
        return false;
    s->root = user_page(s);
    if (!s->root)
        return false;
    for (unsigned i = 256; i < 512; ++i)
        table(s->root)[i] = table(root)[i] & ~4ull;
    for (uint64_t i = 0; i < image.count; ++i) {
        const struct elf_segment *segment = &image.segments[i];
        uint64_t flags =
            5 | ((segment->flags & 2) ? 2 : 0) | ((segment->flags & 1) ? 0 : (1ull << 63));
        for (uint64_t offset = 0; offset < segment->memsz; offset += 4096) {
            uint64_t phys = user_page(s);
            if (!phys || !user_map(s, segment->address + offset, phys, flags))
                goto fail;
            size_t n = offset < segment->filesz ? (size_t)(segment->filesz - offset) : 0;
            if (n > 4096)
                n = 4096;
            const uint8_t *in = n ? (const uint8_t *)file + segment->offset + offset : 0;
            uint8_t *out = (uint8_t *)table(phys);
            for (size_t j = 0; j < n; ++j)
                out[j] = in[j];
        }
    }
    for (unsigned i = 0; i < USER_ELF_STACK_PAGES; ++i) {
        uint64_t stack = user_page(s);
        if (!stack || !user_map(s, USER_STACK + (uint64_t)i * 4096, stack, 7 | (1ull << 63)))
            goto fail;
    }
    if (!user_map(s, USER_HEAP, 0, 0))
        goto fail;
    *entry = image.entry;
    return true;
fail:
    user_space_destroy(s);
    return false;
}
static bool region_selftest(void) {
    uint64_t before = pmm_available();
    struct user_space space = {0};
    struct nos_vm_region first, second, query;
    const uint8_t code[] = {0xc3};
    uint8_t input[32], output[32];
    bool ok = false;
    if (!user_space_create(&space, code, sizeof(code), 0))
        goto done;
    uint64_t baseline = pmm_available();
    for (unsigned fail = 1; fail <= 3; ++fail) {
        region_table_failure = fail;
        if (user_region_alloc(&space, 9000, &first) != -12 || pmm_available() != baseline ||
            space.region_root || space.region_pages || space.region_tables)
            goto done;
    }
    region_table_failure = 0;
    for (unsigned fail = 1; fail <= 3; ++fail) {
        region_data_failure = fail;
        if (user_region_alloc(&space, 5 * 1024 * 1024, &first) != -12 ||
            pmm_available() != baseline || space.region_root || space.region_pages ||
            space.region_tables)
            goto done;
    }
    region_data_failure = 0;
    if (user_region_alloc(&space, 9000, &first) || first.address < (1ull << 32) ||
        first.bytes != 12288 || first.flags != NOS_VM_WRITABLE)
        goto done;
    baseline = pmm_available();
    for (unsigned fail = 1; fail <= 2; ++fail) {
        region_table_failure = fail;
        if (user_region_alloc(&space, 9000, &second) != -12 || pmm_available() != baseline ||
            user_region_query(&space, first.handle, &query) || query.address != first.address)
            goto done;
    }
    region_table_failure = 0;
    for (unsigned i = 0; i < sizeof(input); ++i)
        input[i] = (uint8_t)(i + 17);
    if (!user_copy_to(&space, first.address + 4090, input, sizeof(input)) ||
        !user_copy_from(&space, output, first.address + 4090, sizeof(output)))
        goto done;
    for (unsigned i = 0; i < sizeof(input); ++i)
        if (input[i] != output[i])
            goto done;
    if (user_region_seal(&space, first.handle) || user_region_query(&space, first.handle, &query) ||
        query.flags || user_check_write(&space, first.address, 1) ||
        user_copy_to(&space, first.address, input, sizeof(input)) ||
        user_region_free(&space, first.handle) ||
        user_region_query(&space, first.handle, &query) != -2 ||
        user_region_alloc(&space, 9000, &second) || second.handle <= first.handle ||
        second.address != first.address ||
        !user_copy_from(&space, output, second.address + 4090, sizeof(output)))
        goto done;
    for (unsigned i = 0; i < sizeof(output); ++i)
        if (output[i])
            goto done;
    ok = true;
done:
    region_table_failure = 0;
    region_data_failure = 0;
    user_space_destroy(&space);
    return ok && pmm_available() == before;
}
bool paging_selftest(void) {
    if (!root)
        return false;
    uint64_t pages[4] = {0, 0, 0, 0};
    for (unsigned i = 0; i < 4; ++i) {
        pages[i] = pmm_alloc(1);
        if (!pages[i]) {
            for (unsigned j = 0; j < i; ++j)
                (void)pmm_free(pages[j], 1);
            return false;
        }
        uint64_t *t = table(pages[i]);
        for (unsigned j = 0; j < 512; ++j)
            t[j] = 0;
    }
    const unsigned slot = (VM_TEST_ADDRESS >> 39) & 511;
    if (table(root)[slot] & 1) {
        for (unsigned i = 0; i < 4; ++i)
            (void)pmm_free(pages[i], 1);
        return false;
    }
    table(pages[0])[0] = pages[1] | 3;
    table(pages[1])[0] = pages[2] | 3;
    table(pages[2])[0] = pages[3] | 3;
    table(root)[slot] = pages[0] | 3;
    __asm__ volatile("invlpg (%0)" : : "r"(VM_TEST_ADDRESS) : "memory");
    volatile uint64_t *alias = (volatile uint64_t *)VM_TEST_ADDRESS;
    alias[0] = 0x4e4555524f4f5303ull;
    alias[511] = ~alias[0];
    bool ok = table(pages[3])[0] == 0x4e4555524f4f5303ull &&
              table(pages[3])[511] == ~0x4e4555524f4f5303ull;
    table(root)[slot] = 0;
    __asm__ volatile("invlpg (%0)" : : "r"(VM_TEST_ADDRESS) : "memory");
    for (unsigned i = 0; i < 4; ++i)
        ok = pmm_free(pages[i], 1) && ok;
    return ok && region_selftest();
}
