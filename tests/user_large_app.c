#include "../user/abi.h"
#include "../user/file.h"
#include "../user/large_file.h"
#define S1(x) #x
#define S(x) S1(x)
#define check(ok)                                                                                  \
    do {                                                                                           \
        if (!(ok)) {                                                                               \
            say("LARGE APP FAIL " S(__LINE__) "\n");                                               \
            finish(99);                                                                            \
        }                                                                                          \
    } while (0)
static unsigned char expected(unsigned index, unsigned position) {
    return (unsigned char)(position * 13 + index * 29 + 7);
}
static void bulk_wire(void) {
    struct fs_message q = {.op = FS_LARGE_READ_BLOCK, .name = "weights.bin", .size = 4096};
    uint64_t position = UINT64_C(16) << 30;
    for (unsigned i = 0; i < 8; ++i)
        q.data[i] = (char)(position >> (i * 8));
    struct large_file_reply r;
    check(ipc_bulk_limit() == NOS_IPC_BULK_LIMIT);
    check(send_message(1, &q, 65) == -22);
    check(send_bulk(1, &q, 65) == -1);
    check(send_bulk(1, &q, NOS_IPC_BULK_LIMIT + 1) == -22);
    check(send_bulk(4, &q, sizeof(q)) == -1);
    long n;
    while ((n = send_bulk(1, &q, sizeof(q))) == -11)
        yield();
    check(n == 0);
    while ((n = receive_message(2, &r, 64)) == -11)
        yield();
    check(n == -90);
    check(receive_bulk(2, (void *)UINT64_C(0x400000), sizeof(r)) == -14);
    check(receive_bulk(2, &r, 64) == -90);
    check(receive_bulk(2, &r, sizeof(r)) == sizeof(r));
    check(r.header.op == FS_LARGE_READ_BLOCK && !r.header.status && r.header.size == 4096);
    for (unsigned i = 0; i < 4096; ++i)
        check(r.data[i] == expected(3, i));
}
int user_main(const char *args) {
    const uint64_t size = UINT64_C(23) * 1024 * 1024 * 1024 + 73;
    unsigned char data[4098];
    uint64_t length = 123;
    check(call3(9, 3, 0x1f7, 0) == -1);
    if (args[0] == 'd') {
        check(nos_large_size("weights.bin", &length) == -1 && length == 123);
        check(nos_large_read("weights.bin", 0, data, 32) == -1);
    } else if (args[0] == 'e') {
        check(nos_large_size("weights.bin", &length) == -1);
        check(nos_large_size("empty.bin", &length) == 0 && !length);
        check(nos_large_read("empty.bin", UINT64_MAX - 32, data, 32) == 0);
    } else if (args[0] == 'c') {
        check(nos_large_size("weights.bin", &length) == 0 && length == size);
        check(nos_large_read("weights.bin", 0, data, 32) == -5);
        check(nos_large_size("weights.bin", &length) == -5);
    } else if (args[0] == 'm') {
        static uint8_t payload[NOS_IPC_BULK_LIMIT + 2];
        struct fs_message q = {.op = FS_LARGE_READ_BLOCK, .name = "weights.bin", .size = 4096};
        long n;
        while ((n = send_message(1, &q, sizeof(q))) == -11)
            yield();
        check(n == 0);
        while ((n = receive_message(2, payload + 1, 64)) == -11)
            yield();
        check(n == -90);
        payload[0] = 0xa5;
        payload[sizeof(payload) - 1] = 0x5a;
        check(receive_bulk(2, payload + 1, NOS_IPC_BULK_LIMIT - 1) == -90);
        check(receive_bulk(2, payload + 1, NOS_IPC_BULK_LIMIT + 1) == -22);
        check(receive_bulk(2, (void *)UINT64_C(0x400000), NOS_IPC_BULK_LIMIT) == -14);
        check(receive_bulk(2, payload + 1, NOS_IPC_BULK_LIMIT) == NOS_IPC_BULK_LIMIT);
        check(payload[0] == 0xa5 && payload[sizeof(payload) - 1] == 0x5a);
        for (unsigned i = 0; i < NOS_IPC_BULK_LIMIT; ++i)
            check(payload[i + 1] == (uint8_t)(i * 17 + 3));
    } else if (args[0] == 'p') {
        struct fs_message q = {.op = FS_BEGIN}, r;
        check(nos_fs_request(&q, &r) == 0);
        q = (struct fs_message){.op = FS_LARGE_READ_BLOCK, .name = "weights.bin", .size = 4096};
        long n;
        while ((n = send_message(1, &q, sizeof(q))) == -11)
            yield();
        check(n == 0);
        check(receive_wait(2, &r, sizeof(r)) == sizeof(r));
        check(r.op == FS_LARGE_READ_BLOCK && r.status == -11 && !r.size);
        say("BULK REPLY PENDING\n");
        for (;;)
            (void)call3(19, 1000, 0, 0);
    } else {
        check(nos_large_size("weights.bin", &length) == 0 && length == size);
        check(nos_large_size("empty.bin", &length) == -1);
        check(nos_file_write("weights.bin", "bad", 3) == -1);
        check(nos_large_size("weights.bin", 0) == -22);
        check(nos_large_read("weights.bin", 0, 0, 32) == -22);
        check(nos_large_read("weights.bin", UINT64_MAX - 4, data, 32) == -75);
        check(nos_large_read("weights.bin", 0, data, 4097) == -22);
        struct fs_message q = {.op = FS_BEGIN}, r;
        check(nos_fs_request(&q, &r) == 0);
        if (args[0] == 'h') {
            say("LARGE READ SNAPSHOT HELD\n");
            for (;;)
                (void)call3(19, 1000, 0, 0);
        }
        const uint64_t positions[] = {0, (UINT64_C(4) << 30) - 4096, UINT64_C(4) << 30,
                                      UINT64_C(16) << 30};
        for (unsigned index = 0; index < 4; ++index) {
            check(nos_large_read("weights.bin", positions[index] + 31, data, 32) == 32);
            for (unsigned i = 0; i < 32; ++i)
                check(data[i] == expected(index, i + 31));
        }
        check(nos_large_read("weights.bin", (UINT64_C(4) << 30) - 7, data, 32) == 32);
        for (unsigned i = 0; i < 32; ++i)
            check(data[i] == (i < 7 ? expected(1, 4089 + i) : expected(2, i - 7)));
        data[0] = 0xa5;
        data[4097] = 0x5a;
        check(nos_large_read("weights.bin", UINT64_C(16) << 30, data + 1, 4096) == 4096);
        check(data[0] == 0xa5 && data[4097] == 0x5a);
        for (unsigned i = 0; i < 4096; ++i)
            check(data[i + 1] == expected(3, i));
        check(nos_large_read("weights.bin", size - 5, data, 32) == 5);
        for (unsigned i = 0; i < 5; ++i)
            check(data[i] == expected(4, i + 68));
        check(nos_large_read("weights.bin", size, data, 32) == 0);
        check(nos_large_read("weights.bin", UINT64_MAX - 32, data, 32) == 0);
        q.op = FS_LARGE_READ;
        q.name[0] = 'w'; /* Malformed existing name would be denied by scope. */
        check(nos_fs_request(&q, &r) == -1);
        q = (struct fs_message){.op = FS_LARGE_READ, .name = "weights.bin", .size = 33};
        check(nos_fs_request(&q, &r) == -22);
        q.size = 32;
        q.offset = 1;
        check(nos_fs_request(&q, &r) == -22);
        q = (struct fs_message){.op = FS_ABORT};
        check(nos_fs_request(&q, &r) == 0);
        bulk_wire();
    }
    say("LARGE APP PASS\n");
    return 0;
}
