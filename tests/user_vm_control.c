#include "../user/abi.h"
#include "../user/desktop.h"
#include "../user/events.h"
#include "../user/file.h"
#include "../user/vm.h"
#define S1(x) #x
#define S(x) S1(x)
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            say("VM CONTROL FAIL " S(__LINE__) "\n");                                              \
            finish(99);                                                                            \
        }                                                                                          \
    } while (0)
static struct native_job_info info;
static struct nos_event_query events;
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
static uint64_t start(const char *args, bool files) {
    struct nos_scoped_launch q = {.files.count = 1};
    text(q.launch.name, "vm.nos");
    text(q.launch.arguments, args);
    text(q.files.grants[0].name, "weights.bin");
    q.files.grants[0].rights = NOS_FILE_READ;
    long id = files ? call3(20, NOS_JOB_START_SCOPED, (uintptr_t)&q, sizeof(q))
                    : call3(20, NOS_JOB_START, (uintptr_t)&q.launch, sizeof(q.launch));
    CHECK(id > 0);
    return (uint64_t)id;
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
    if (info.result.exit_code)
        say(info.result.output);
    CHECK(info.state == NOS_JOB_FINISHED && info.result.kind == kind && !info.cleanup_error);
    if (kind == NOS_LAUNCH_EXITED)
        CHECK(!info.result.exit_code && contains(info.result.output, "VM APP PASS"));
    if (kind == NOS_LAUNCH_FAULTED)
        CHECK(info.result.fault == 14);
    CHECK(call3(20, NOS_JOB_REAP, id, 0) == 0);
}
int user_main(void) {
    say("DESKTOP READY\n");
    char mode[1];
    CHECK(nos_file_read("sentinel.txt", 0, mode, 1) == 1);
    struct nos_vm_region parent;
    CHECK(nos_vm_alloc(9000, &parent) == 0);
    *(volatile uint64_t *)(uintptr_t)parent.address = UINT64_C(0x76543210);
    if (mode[0] == 'c')
        done(start("corrupt", true), NOS_LAUNCH_EXITED);
    else {
        uint64_t basic_id = start("basic", false);
        done(basic_id, NOS_LAUNCH_EXITED);
        events =
            (struct nos_event_query){.version = NOS_EVENT_VERSION, .capacity = NOS_EVENT_BATCH};
        CHECK(call3(21, (uintptr_t)&events, sizeof(events), 0) == 0);
        bool charged = false;
        for (unsigned i = 0; i < events.count; ++i)
            if (events.events[i].job == basic_id && events.events[i].kind == NOS_EVENT_EXITED)
                charged = events.events[i].pages >= NOS_VM_QUOTA / 4096;
        CHECK(charged);
        struct nos_vm_region pressure;
        CHECK(nos_vm_alloc(NOS_VM_QUOTA - parent.bytes, &pressure) == 0);
        done(start("oom", false), NOS_LAUNCH_EXITED);
        CHECK(nos_vm_free(pressure.handle) == 0);
        done(start("denied", false), NOS_LAUNCH_EXITED);
        done(start("map", true), NOS_LAUNCH_EXITED);
        char args[24] = "f ";
        uint64_t number = parent.handle;
        unsigned length = 2;
        do {
            args[length++] = (char)('0' + number % 10);
            number /= 10;
        } while (number);
        for (unsigned i = 2, end = length - 1; i < end; ++i, --end) {
            char saved = args[i];
            args[i] = args[end];
            args[end] = saved;
        }
        done(start(args, false), NOS_LAUNCH_EXITED);
        CHECK(*(volatile uint64_t *)(uintptr_t)parent.address == UINT64_C(0x76543210));
        done(start("write", false), NOS_LAUNCH_FAULTED);
        done(start("x", false), NOS_LAUNCH_FAULTED);
        done(start("unmapped", false), NOS_LAUNCH_FAULTED);
        uint64_t id = start("hold", false), deadline = (uint64_t)call3(5, 0, 0, 0) + 500;
        do {
            poll(id);
            if (contains(info.result.output, "VM REGION HELD"))
                break;
            (void)call3(12, 1, 0, 0);
        } while ((uint64_t)call3(5, 0, 0, 0) < deadline);
        CHECK(info.state == NOS_JOB_RUNNING && contains(info.result.output, "VM REGION HELD"));
        CHECK(call3(20, NOS_JOB_CANCEL, id, 0) == 0);
        done(id, NOS_LAUNCH_CANCELLED);
    }
    /* Deliberately leave this live: desktop exit must reclaim it, and the
     * kernel's complete-run PMM conservation check must still succeed. */
    CHECK(nos_vm_query(parent.handle, &parent) == 0);
    say("VM REGION GUEST PASS\n");
    return 0;
}
