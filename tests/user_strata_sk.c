/* Test-only controller and ordinary .nos, no privileged model runtime. */
#include "../ports/strata/sk.c"
#include "../user/abi.h"
#include "../user/desktop.h"
#include "../user/file.h"
#include "../user/vm.h"
#define S1(x) #x
#define S(x) S1(x)
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            say("STRATA CPU FAIL " S(__LINE__) "\n");                                              \
            finish(99);                                                                            \
        }                                                                                          \
    } while (0)
struct record {
    uint32_t code, columns, bytes, reserved;
    uint64_t raw, expected;
};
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
static void child(void) {
    struct nos_file_view view;
    uint64_t size;
    CHECK(nos_large_size("sk-rows.bin", &size) == 0 && size >= 176 && size <= 65536);
    CHECK(nos_large_map("sk-rows.bin", 0, size, &view) == 0 && !view.memory.flags);
    const uint8_t *bytes = (const void *)(uintptr_t)view.memory.address;
    CHECK(bytes[0] == 'S' && bytes[1] == 'K' && bytes[2] == 'R' && bytes[3] == '1');
    CHECK(*(const uint32_t *)(bytes + 8) == 5 && !*(const uint32_t *)(bytes + 12));
    const struct record *records = (const void *)(bytes + 16);
    struct nos_vm_region output;
    CHECK(nos_vm_alloc(8192, &output) == 0);
    for (unsigned i = 0; i < 5; ++i) {
        const struct record *r = records + i;
        size_t expected;
        CHECK(!r->reserved && r->columns && r->columns <= 2048);
        CHECK(strata_sk_row_bytes(r->code, r->columns, &expected) == 0 && expected == r->bytes);
        CHECK(r->raw <= size && r->bytes <= size - r->raw);
        CHECK(r->expected <= size && (uint64_t)r->columns * 4 <= size - r->expected);
        CHECK(strata_sk_decode(r->code, bytes + r->raw, r->bytes,
                               (float *)(uintptr_t)output.address, r->columns) == 0);
        const uint8_t *actual = (const void *)(uintptr_t)output.address;
        for (unsigned j = 0; j < r->columns * 4; ++j)
            CHECK(actual[j] == bytes[r->expected + j]);
    }
    CHECK(nos_vm_free(output.handle) == 0 && nos_large_unmap(&view) == 0);
    say("STRATA CPU ROWS PASS\n");
}
static void run(bool allowed) {
    struct nos_scoped_launch q = {.files.count = 1};
    copy(q.launch.name, "sk.nos");
    copy(q.launch.arguments, allowed ? "compute" : "denied");
    copy(q.files.grants[0].name, "sk-rows.bin");
    q.files.grants[0].rights = NOS_FILE_READ;
    long id = allowed ? call3(20, NOS_JOB_START_SCOPED, (uintptr_t)&q, sizeof(q))
                      : call3(20, NOS_JOB_START, (uintptr_t)&q.launch, sizeof(q.launch));
    CHECK(id > 0);
    struct native_job_info info = {.id = (uint64_t)id};
    uint64_t deadline = (uint64_t)call3(5, 0, 0, 0) + 1500;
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
    CHECK(
        contains(info.result.output, allowed ? "STRATA CPU ROWS PASS" : "STRATA CPU DENIED PASS"));
    CHECK(call3(20, NOS_JOB_REAP, (uint64_t)id, 0) == 0);
}
int user_main(const char *args) {
    if (args[0] == 'c')
        child();
    else if (args[0] == 'd') {
        struct nos_file_view view = {.bytes = 123};
        CHECK(nos_large_map("sk-rows.bin", 0, 32, &view) == -1 && view.bytes == 123);
        say("STRATA CPU DENIED PASS\n");
    } else {
        say("DESKTOP READY\n");
        run(true);
        run(false);
        say("STRATA CPU GUEST PASS\n");
    }
    return 0;
}
