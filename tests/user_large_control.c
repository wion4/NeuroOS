#include "../user/abi.h"
#include "../user/desktop.h"
#include "../user/file.h"
#include "../user/large_file.h"
#define S1(x) #x
#define S(x) S1(x)
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            say("LARGE CONTROL FAIL " S(__LINE__) "\n");                                           \
            finish(99);                                                                            \
        }                                                                                          \
    } while (0)
static struct native_job_info info;
static void text(char *out, const char *in) {
    while ((*out++ = *in++)) {
    }
}
static bool contains(const char *s, const char *part) {
    for (; *s; ++s) {
        unsigned i = 0;
        while (part[i] && s[i] == part[i])
            ++i;
        if (!part[i])
            return true;
    }
    return false;
}
static long start(const char *args, const char *name, unsigned rights) {
    struct nos_scoped_launch q = {.files.count = 1};
    text(q.launch.name, "large.nos");
    text(q.launch.arguments, args);
    text(q.files.grants[0].name, name);
    q.files.grants[0].rights = rights;
    return call3(20, NOS_JOB_START_SCOPED, (uintptr_t)&q, sizeof(q));
}
static void poll(uint64_t id) {
    info.id = id;
    CHECK(call3(20, NOS_JOB_POLL, (uintptr_t)&info, sizeof(info)) == 0);
}
static void done(uint64_t id, unsigned kind) {
    uint64_t deadline = (uint64_t)call3(5, 0, 0, 0) + 1500;
    do {
        poll(id);
        if (info.state == NOS_JOB_FINISHED)
            break;
        (void)call3(12, 1, 0, 0);
    } while ((uint64_t)call3(5, 0, 0, 0) < deadline);
    CHECK(info.state == NOS_JOB_FINISHED && info.result.kind == kind && !info.cleanup_error);
    if (kind == NOS_LAUNCH_EXITED) {
        if (info.result.exit_code)
            say(info.result.output);
        CHECK(info.result.exit_code == 0 && contains(info.result.output, "LARGE APP PASS"));
    }
    CHECK(call3(20, NOS_JOB_REAP, id, 0) == 0);
}
int user_main(void) {
    say("DESKTOP READY\n");
    char mode[2] = {0};
    /* A mutable sentinel selects the test case in this disposable image. */
    CHECK(nos_file_read("sentinel.txt", 0, mode, 1) == 1);
    long id;
    if (mode[0] == 'c') {
        id = start("corrupt", "weights.bin", NOS_FILE_READ);
        CHECK(id > 0);
        done((uint64_t)id, NOS_LAUNCH_EXITED);
    } else if (mode[0] == 'm') {
        id = start("max", "weights.bin", NOS_FILE_READ);
        CHECK(id > 0);
        done((uint64_t)id, NOS_LAUNCH_EXITED);
    } else if (mode[0] == 'p') {
        id = start("pending", "weights.bin", NOS_FILE_READ);
        CHECK(id > 0);
        uint64_t deadline = (uint64_t)call3(5, 0, 0, 0) + 500;
        do {
            poll((uint64_t)id);
            if (contains(info.result.output, "BULK REPLY PENDING"))
                break;
            (void)call3(12, 1, 0, 0);
        } while ((uint64_t)call3(5, 0, 0, 0) < deadline);
        CHECK(info.state == NOS_JOB_RUNNING && contains(info.result.output, "BULK REPLY PENDING"));
        CHECK(call3(20, NOS_JOB_CANCEL, (uint64_t)id, 0) == 0);
        done((uint64_t)id, NOS_LAUNCH_CANCELLED);
    } else {
        struct desktop_launch_request plain = {0};
        text(plain.name, "large.nos");
        text(plain.arguments, "denied");
        id = call3(20, NOS_JOB_START, (uintptr_t)&plain, sizeof(plain));
        CHECK(id > 0);
        done((uint64_t)id, NOS_LAUNCH_EXITED);
        id = start("denied", "weights.bin", NOS_FILE_WRITE);
        CHECK(id > 0);
        done((uint64_t)id, NOS_LAUNCH_EXITED);
        id = start("empty", "empty.bin", NOS_FILE_READ);
        CHECK(id > 0);
        done((uint64_t)id, NOS_LAUNCH_EXITED);
        id = start("good", "weights.bin", NOS_FILE_READ);
        CHECK(id > 0);
        done((uint64_t)id, NOS_LAUNCH_EXITED);
        id = start("hold", "weights.bin", NOS_FILE_READ);
        CHECK(id > 0);
        uint64_t deadline = (uint64_t)call3(5, 0, 0, 0) + 500;
        do {
            poll((uint64_t)id);
            if (contains(info.result.output, "LARGE READ SNAPSHOT HELD"))
                break;
            (void)call3(12, 1, 0, 0);
        } while ((uint64_t)call3(5, 0, 0, 0) < deadline);
        CHECK(info.state == NOS_JOB_RUNNING &&
              contains(info.result.output, "LARGE READ SNAPSHOT HELD"));
        uint64_t size = 123;
        CHECK(nos_large_size("weights.bin", &size) == -16 && size == 123);
        CHECK(nos_file_size("sentinel.txt") == -16);
        CHECK(call3(20, NOS_JOB_CANCEL, (uint64_t)id, 0) == 0);
        done((uint64_t)id, NOS_LAUNCH_CANCELLED);
        CHECK(nos_large_size("weights.bin", &size) == 0 && size > UINT32_MAX);
    }
    CHECK(nos_file_size("sentinel.txt") == 4);
    say("LARGE FILE GUEST PASS\n");
    return 0;
}
