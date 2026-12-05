/* Test-only notice and pause before a real production bulk reply. */
#include "../user/abi.h"
#include "../user/large_file.h"
static long delayed_send_bulk(unsigned cap, const void *message, size_t bytes) {
#ifdef BULK_MAX_REPLY
    (void)message;
    (void)bytes;
    static uint8_t payload[NOS_IPC_BULK_LIMIT];
    for (unsigned i = 0; i < sizeof(payload); ++i)
        payload[i] = (uint8_t)(i * 17 + 3);
    return send_bulk(cap, payload, sizeof(payload));
#else
    static bool delayed;
    if (!delayed) {
        delayed = true;
        say("FS BULK REPLY HELD\n");
        struct fs_message notice = {.op = FS_LARGE_READ_BLOCK, .status = -11};
        long n;
        while ((n = send_message(cap, &notice, sizeof(notice))) == -11)
            yield();
        if (n)
            return n;
        (void)call3(19, 100, 0, 0);
    }
    long result = send_bulk(cap, message, bytes);
    if (!result)
        say("FS BULK REPLY RESUMED\n");
    return result;
#endif
}
#define send_bulk delayed_send_bulk
#include "../user/ramfs3.c"
