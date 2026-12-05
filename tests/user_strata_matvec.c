#include "../ports/strata/matvec.h"
#include "../user/abi.h"
#include "../user/desktop.h"
#include "../user/file.h"
#include "../user/vm.h"
#define S1(x) #x
#define S(x) S1(x)
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            say("MATVEC FAIL " S(__LINE__) "\n");                                                  \
            finish(99);                                                                            \
        }                                                                                          \
    } while (0)
struct record {
    uint32_t code, columns, rows, bytes;
    uint64_t raw, x, expected, reserved;
};
struct header {
    uint8_t magic[8];
    uint32_t matrices, cases;
    uint64_t case_offset, bytes;
};
struct fma_case {
    uint32_t a, b, c, expected;
};
_Static_assert(sizeof(struct record) == 48 && sizeof(struct header) == 32, "numeric fixture");
static void copy(char *out, const char *in) {
    while ((*out++ = *in++)) {
    }
}
static bool contains(const char *text, const char *part) {
    for (; *text; ++text) {
        unsigned i = 0;
        while (part[i] && text[i] == part[i])
            ++i;
        if (!part[i])
            return true;
    }
    return false;
}
static void compute(void) {
    uint64_t size;
    struct nos_file_view view;
    CHECK(nos_large_size("skm-rows.bin", &size) == 0 && size >= 272 && size <= 131072);
    CHECK(nos_large_map("skm-rows.bin", 0, size, &view) == 0 && !view.memory.flags);
    const uint8_t *base = (const void *)(uintptr_t)view.memory.address;
    const struct header *h = (const void *)base;
    CHECK(h->magic[0] == 'S' && h->magic[1] == 'K' && h->magic[2] == 'M' && h->magic[3] == '1');
    CHECK(h->matrices == 5 && h->bytes == size && h->cases <= 1024);
    CHECK(h->case_offset <= size && (uint64_t)h->cases * 16 <= size - h->case_offset);
    const struct fma_case *cases = (const void *)(base + h->case_offset);
    for (unsigned i = 0; i < h->cases; ++i) {
        union {
            uint32_t bits;
            float value;
        } a = {.bits = cases[i].a}, b = {.bits = cases[i].b}, c = {.bits = cases[i].c}, result;
        result.value = strata_fmaf(a.value, b.value, c.value);
        CHECK(result.bits == cases[i].expected);
        if (i % 8 == 0)
            yield();
    }
    struct nos_vm_region out;
    CHECK(nos_vm_alloc(4096, &out) == 0);
    const struct record *records = (const void *)(base + 32);
    for (unsigned i = 0; i < h->matrices; ++i) {
        const struct record *r = records + i;
        CHECK(!r->reserved && r->rows && r->rows <= STRATA_SK_MAX_ROWS);
        CHECK(r->columns && r->columns <= 2048 && r->raw <= size && r->bytes <= size - r->raw);
        CHECK(r->x <= size && (uint64_t)r->columns * 4 <= size - r->x);
        CHECK(r->expected <= size && (uint64_t)r->rows * 4 <= size - r->expected);
        uint32_t *output = (void *)(uintptr_t)out.address;
        for (unsigned j = 0; j < 1024; ++j)
            output[j] = 0xa5a5a5a5u;
        CHECK(strata_sk_matvec(r->code, base + r->raw, r->bytes, r->rows, r->columns,
                               (const float *)(base + r->x), (float *)output) == 0);
        for (unsigned j = 0; j < r->rows; ++j)
            CHECK(output[j] == ((const uint32_t *)(base + r->expected))[j]);
        CHECK(output[r->rows] == 0xa5a5a5a5u);
        yield();
        size_t row_bytes;
        CHECK(strata_sk_row_bytes(r->code, r->columns, &row_bytes) == 0);
        union {
            float value;
            uint32_t bits;
        } dot;
        CHECK(strata_sk_dot(r->code, base + r->raw, row_bytes, r->columns,
                            (const float *)(base + r->x), &dot.value) == 0);
        CHECK(dot.bits == output[0]);
    }
    CHECK(nos_vm_free(out.handle) == 0 && nos_large_unmap(&view) == 0);
    say("MATVEC ROWS PASS\n");
}
static void run(bool allowed) {
    struct nos_scoped_launch q = {.files.count = 1};
    copy(q.launch.name, "skm.nos");
    copy(q.launch.arguments, allowed ? "compute" : "denied");
    copy(q.files.grants[0].name, "skm-rows.bin");
    q.files.grants[0].rights = NOS_FILE_READ;
    long id = allowed ? call3(20, NOS_JOB_START_SCOPED, (uintptr_t)&q, sizeof(q))
                      : call3(20, NOS_JOB_START, (uintptr_t)&q.launch, sizeof(q.launch));
    CHECK(id > 0);
    struct native_job_info info = {.id = (uint64_t)id};
    uint64_t deadline = (uint64_t)call3(5, 0, 0, 0) + 2000;
    do {
        CHECK(call3(20, NOS_JOB_POLL, (uintptr_t)&info, sizeof(info)) == 0);
        if (info.state == NOS_JOB_FINISHED)
            break;
        (void)call3(12, 1, 0, 0);
    } while ((uint64_t)call3(5, 0, 0, 0) < deadline);
    if (info.result.exit_code)
        say(info.result.output);
    CHECK(info.state == NOS_JOB_FINISHED && info.result.kind == NOS_LAUNCH_EXITED);
    CHECK(!info.result.exit_code && !info.cleanup_error);
    CHECK(contains(info.result.output, allowed ? "MATVEC ROWS PASS" : "MATVEC DENIED PASS"));
    CHECK(call3(20, NOS_JOB_REAP, (uint64_t)id, 0) == 0);
}
int user_main(const char *args) {
    if (args[0] == 'c')
        compute();
    else if (args[0] == 'd') {
        struct nos_file_view view = {.bytes = 123};
        CHECK(nos_large_map("skm-rows.bin", 0, 32, &view) == -1 && view.bytes == 123);
        say("MATVEC DENIED PASS\n");
    } else {
        say("DESKTOP READY\n");
        run(true);
        run(false);
        say("MATVEC GUEST PASS\n");
    }
    return 0;
}
