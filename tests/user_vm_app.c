#include "../user/abi.h"
#include "../user/file.h"
#include "../user/vm.h"
#define S1(x) #x
#define S(x) S1(x)
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            say("VM APP FAIL " S(__LINE__) "\n");                                                  \
            finish(99);                                                                            \
        }                                                                                          \
    } while (0)
static uint64_t number(const char *text) {
    uint64_t value = 0;
    while (*text >= '0' && *text <= '9')
        value = value * 10 + (unsigned)(*text++ - '0');
    return value;
}
static void basic(void) {
    struct nos_vm_region r, next, q = {.bytes = 1, .flags = 7};
    CHECK(call3(25, NOS_VM_ALLOC, (uintptr_t)&q, sizeof(q)) == -22 && q.flags == 7);
    CHECK(call3(25, NOS_VM_ALLOC, (uintptr_t)&q, sizeof(q) - 1) == -22);
    CHECK(call3(25, NOS_VM_ALLOC, 0x400000, sizeof(q)) == -14);
    CHECK(call3(25, 99, 0, 0) == -22);
    CHECK(nos_vm_alloc(1, 0) == -22 && nos_vm_alloc(0, &r) == -22);
    CHECK(nos_vm_alloc(UINT64_MAX, &r) == -12);
    CHECK(nos_vm_free(0) == -2 && nos_vm_query(0, &r) == -2);
    CHECK(nos_vm_alloc(4 * 1024 * 1024 + 17, &r) == 0);
    CHECK(r.handle && r.address > UINT32_MAX && r.bytes == 4 * 1024 * 1024 + 4096);
    CHECK(r.flags == NOS_VM_WRITABLE && !r.reserved);
    volatile uint8_t *data = (void *)(uintptr_t)r.address;
    CHECK(!data[0] && !data[r.bytes - 1] && !data[2 * 1024 * 1024 + 3]);
    data[2 * 1024 * 1024 + 3] = 77;
    data[r.bytes - 1] = 91;
    q = (struct nos_vm_region){.handle = r.handle};
    *(struct nos_vm_region *)(uintptr_t)r.address = q;
    CHECK(nos_vm_seal(r.handle) == 0 && nos_vm_seal(r.handle) == 0);
    CHECK(nos_vm_query(r.handle, &q) == 0 && !q.flags && q.address == r.address);
    CHECK(call3(25, NOS_VM_QUERY, r.address, sizeof(q)) == -14);
    CHECK(data[2 * 1024 * 1024 + 3] == 77 && data[r.bytes - 1] == 91);
    CHECK(nos_vm_free(r.handle) == 0 && nos_vm_free(r.handle) == -2);
    CHECK(nos_vm_query(r.handle, &q) == -2);
    CHECK(nos_vm_alloc(8192, &next) == 0 && next.handle > r.handle && next.address == r.address);
    data = (void *)(uintptr_t)next.address;
    for (unsigned i = 0; i < 8192; ++i)
        CHECK(!data[i]);
    CHECK(nos_vm_free(next.handle) == 0);
    struct nos_vm_region slots[NOS_VM_SLOTS];
    for (unsigned i = 0; i < NOS_VM_SLOTS; ++i)
        CHECK(nos_vm_alloc(1, &slots[i]) == 0);
    CHECK(nos_vm_alloc(1, &q) == -28);
    for (unsigned i = 0; i < NOS_VM_SLOTS; ++i)
        CHECK(nos_vm_free(slots[i].handle) == 0);
    CHECK(nos_vm_alloc(NOS_VM_QUOTA, &r) == 0);
    CHECK(nos_vm_alloc(1, &q) == -12);
    CHECK(nos_vm_free(r.handle) == 0);
}
int user_main(const char *args) {
    if (args[0] == 'b')
        basic();
    else if (args[0] == 'o') {
        /* Controller holds its full 64 MiB quota in a 128 MiB guest. Partial physical
         * exhaustion must roll back, leaving room for a smaller request. */
        struct nos_vm_region r = {.handle = 123};
        CHECK(nos_vm_alloc(NOS_VM_QUOTA, &r) == -12 && r.handle == 123);
        CHECK(nos_vm_alloc(4 * 1024 * 1024, &r) == 0);
        CHECK(!*(volatile uint64_t *)(uintptr_t)r.address);
        CHECK(nos_vm_free(r.handle) == 0);
    } else if (args[0] == 'm') {
        struct nos_file_view view = {.bytes = 123};
        const uint64_t offset = (UINT64_C(16) << 30) + 4090;
        CHECK(nos_large_map("weights.bin", offset, 8199, &view) == 0);
        CHECK(view.offset == offset && view.bytes == 8199 && view.memory.bytes == 12288);
        CHECK(view.memory.address > UINT32_MAX && !view.memory.flags);
        const uint8_t *data = (void *)(uintptr_t)view.memory.address;
        for (unsigned i = 0; i < 6; ++i)
            CHECK(data[i] == (uint8_t)((4090 + i) * 13 + 3 * 29 + 7));
        for (unsigned i = 6; i < view.memory.bytes; ++i)
            CHECK(!data[i]);
        CHECK(nos_large_unmap(&view) == 0 && !view.memory.handle && !view.bytes);
        CHECK(nos_large_unmap(&view) == -2);
        view.bytes = 123;
        CHECK(nos_large_map("weights.bin", offset, 0, &view) == -22 && view.bytes == 123);
        CHECK(nos_large_map("weights.bin", UINT64_MAX, 32, &view) == -75 && view.bytes == 123);
        CHECK(nos_large_map("weights.bin", (UINT64_C(23) << 30) + 72, 2, &view) == -22);
        CHECK(nos_large_map("other.bin", 0, 32, &view) == -1);
        CHECK(nos_large_map("weights.bin", 0, NOS_VM_QUOTA + 1, &view) == -12 && view.bytes == 123);
    } else if (args[0] == 'c') {
        struct nos_file_view view = {.bytes = 123};
        CHECK(nos_large_map("weights.bin", 0, 8192, &view) == -5 && view.bytes == 123);
        struct nos_vm_region slots[NOS_VM_SLOTS];
        for (unsigned i = 0; i < NOS_VM_SLOTS; ++i)
            CHECK(nos_vm_alloc(1, &slots[i]) == 0);
        for (unsigned i = 0; i < NOS_VM_SLOTS; ++i)
            CHECK(nos_vm_free(slots[i].handle) == 0);
    } else if (args[0] == 'd') {
        struct nos_file_view view = {.bytes = 123};
        CHECK(nos_large_map("weights.bin", 0, 32, &view) == -1 && view.bytes == 123);
    } else if (args[0] == 'f') {
        uint64_t foreign = number(args + 2);
        struct nos_vm_region r;
        CHECK(nos_vm_query(foreign, &r) == -2 && nos_vm_free(foreign) == -2);
        CHECK(nos_vm_seal(foreign) == -2);
        CHECK(nos_vm_alloc(4096, &r) == 0 && r.handle != foreign);
        CHECK(!*(volatile uint64_t *)(uintptr_t)r.address);
        *(volatile uint64_t *)(uintptr_t)r.address = 77;
        CHECK(nos_vm_free(r.handle) == 0);
    } else {
        struct nos_vm_region r;
        CHECK(nos_vm_alloc(4 * 1024 * 1024, &r) == 0);
        volatile uint8_t *data = (void *)(uintptr_t)r.address;
        if (args[0] == 'w') {
            data[0] = 17;
            CHECK(nos_vm_seal(r.handle) == 0);
            data[0] = 99;
        } else if (args[0] == 'x') {
            data[0] = 0xc3;
            ((void (*)(void))(uintptr_t)r.address)();
        } else if (args[0] == 'u') {
            CHECK(nos_vm_free(r.handle) == 0);
            (void)*data;
        } else if (args[0] == 'h') {
            data[0] = 81;
            say("VM REGION HELD\n");
            for (;;)
                (void)call3(19, 1000, 0, 0);
        }
        CHECK(0);
    }
    say("VM APP PASS\n");
    return 0;
}
