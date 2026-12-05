#include "../user/abi.h"
#include "../user/file.h"
#include "../user/large_file.h"
static void check(bool ok) {
    if (!ok) {
        say("LARGE APP FAIL\n");
        finish(99);
    }
}
static unsigned char expected(unsigned index, unsigned position) {
    return (unsigned char)(position * 13 + index * 29 + 7);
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
    }
    say("LARGE APP PASS\n");
    return 0;
}
